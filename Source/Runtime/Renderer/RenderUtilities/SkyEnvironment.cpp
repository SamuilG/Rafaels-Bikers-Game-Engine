#include "SkyEnvironment.hpp"
#include "SkyboxSource.hpp"
#include "Ibl.hpp"
#include "../../Project/SkyboxAsset.hpp"
#include "../../UserState/RenderSettings.hpp"
#include "../../Rhi/commands.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/synch.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <deque>
#include <future>
#include <optional>
#include <utility>

namespace engine {
namespace {
namespace vk = labut2;
namespace fs = std::filesystem;

void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw vk::Error("Sky {} failed (VkResult {})", operation, int(result));
}

// A single pending capture owns the descriptor until its upload fence signals.
// Retain the compute pipeline between lighting updates.
struct CapturePipeline {
    vk::DescriptorSetLayout setLayout;
    vk::PipelineLayout layout;
    vk::Pipeline pipeline;
    vk::DescriptorPool pool;
    VkDescriptorSet set{};

    explicit CapturePipeline(const vk::VulkanContext& context) {
        const auto device = context.device;
        const VkDescriptorSetLayoutBinding image{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT};
        VkDescriptorSetLayoutCreateInfo descriptor{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        descriptor.bindingCount = 1;
        descriptor.pBindings = &image;
        VkDescriptorSetLayout raw{};
        Check(vkCreateDescriptorSetLayout(device, &descriptor, nullptr, &raw), "capture layout");
        setLayout = vk::DescriptorSetLayout(device, raw);
        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SkyCapture)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = info.pushConstantRangeCount = 1;
        info.pSetLayouts = &raw;
        info.pPushConstantRanges = &range;
        VkPipelineLayout handle{};
        Check(vkCreatePipelineLayout(device, &info, nullptr, &handle), "capture pipeline layout");
        layout = vk::PipelineLayout(device, handle);
        const auto code = vk::load_file_u32("Assets/Shaders/spirv/atmosphere_cube.comp.spv");
        VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        shader.codeSize = code.size() * sizeof(uint32_t);
        shader.pCode = code.data();
        VkShaderModule module{};
        Check(vkCreateShaderModule(device, &shader, nullptr, &module), "capture shader");
        vk::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule> guard(device, module);
        VkComputePipelineCreateInfo create{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        create.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        create.stage.module = module;
        create.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        create.stage.pName = "main";
        create.layout = handle;
        VkPipeline compute{};
        Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &create, nullptr, &compute), "capture pipeline");
        pipeline = vk::Pipeline(device, compute);
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        VkDescriptorPool storage{};
        Check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &storage), "capture pool");
        pool = vk::DescriptorPool(device, storage);
        set = vk::alloc_desc_set(context, storage, raw);
    }

    void Record(VkDevice device, VkCommandBuffer command, VkImageView target, uint32_t size,
                const SkyCapture& snapshot) const {
        const VkDescriptorImageInfo image{VK_NULL_HANDLE, target, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        write.descriptorCount = 1;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.handle);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, layout.handle, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(command, layout.handle, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(snapshot), &snapshot);
        vkCmdDispatch(command, (size + 7) / 8, (size + 7) / 8, 6);
    }
};

// The transfer command, its source and destination stay alive until the fence
// signals. The render thread never waits on this fence during a hot swap.
struct Upload {
    VkDevice device;
    VkCommandPool pool;
    VkCommandBuffer command{};
    vk::Buffer staging;
    vk::ImageWithView cube;
    vk::ImageView storageView;
    vk::Fence fence;
    bool submitted{};

    Upload(VkDevice device, VkCommandPool pool) : device(device), pool(pool) {}
    ~Upload() {
        if (submitted) vkWaitForFences(device, 1, &fence.handle, VK_TRUE, UINT64_MAX);
        if (command) vkFreeCommandBuffers(device, pool, 1, &command);
    }

    void Start(const vk::VulkanContext& context, const vk::Allocator& allocator, const SkyboxSource& src,
               const CapturePipeline* capture = nullptr, const SkyCapture& snapshot = {}) {
        const auto size = capture ? 128u : src.faceSize;
        const auto format = capture || src.hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_SRGB;
        VkFormatProperties features{};
        vkGetPhysicalDeviceFormatProperties(context.physicalDevice, format, &features);
        constexpr VkFormatFeatureFlags blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        const uint32_t levels = (features.optimalTilingFeatures & blit) == blit ? std::bit_width(size) : 1u;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {size, size, 1};
        info.mipLevels = levels;
        info.arrayLayers = 6;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (capture) info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        if (levels > 1) info.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VkImageFormatProperties limits{};
        Check(vkGetPhysicalDeviceImageFormatProperties(context.physicalDevice, format, info.imageType,
            info.tiling, info.usage, info.flags, &limits), "format query");
        if (!size || size > limits.maxExtent.width || size > limits.maxExtent.height || levels > limits.maxMipLevels)
            throw vk::Error("Skybox face size {} exceeds device limits", size);
        VmaAllocationCreateInfo allocationInfo{};
        allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VkImage raw{};
        VmaAllocation allocation{};
        Check(vmaCreateImage(allocator.allocator, &info, &allocationInfo, &raw, &allocation, nullptr), "cube allocation");
        cube = vk::ImageWithView(allocator.allocator, raw, allocation);
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = raw;
        view.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
        view.format = format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 6};
        Check(vkCreateImageView(device, &view, nullptr, &cube.view), "cube view");

        command = vk::alloc_command_buffer(context, pool);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(vkBeginCommandBuffer(command, &begin), "begin upload");
        constexpr auto transfer = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        constexpr auto dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        constexpr auto from = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        if (capture) {
            view.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            view.subresourceRange.levelCount = 1;
            VkImageView storage{};
            Check(vkCreateImageView(device, &view, nullptr, &storage), "capture view");
            storageView = vk::ImageView(device, storage);
            vk::image_barrier(command, raw, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_IMAGE_LAYOUT_GENERAL, view.subresourceRange);
            capture->Record(device, command, storage, size, snapshot);
            if (levels > 1)
                vk::image_barrier(command, raw, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_LAYOUT_UNDEFINED,
                    transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, dst, {VK_IMAGE_ASPECT_COLOR_BIT, 1, levels-1, 0, 6});
        } else {
            staging = vk::create_buffer(allocator, src.pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            Check(vmaCopyMemoryToAllocation(allocator.allocator, src.pixels.data(), staging.allocation,
                0, src.pixels.size()), "source copy");
            vk::image_barrier(command, raw, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_LAYOUT_UNDEFINED,
                transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, dst, view.subresourceRange);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6};
            copy.imageExtent = info.extent;
            vkCmdCopyBufferToImage(command, staging.buffer, raw, dst, 1, &copy);
        }
        for (uint32_t mip = 1; mip < levels; ++mip) {
            const bool generated = capture && mip == 1;
            vk::image_barrier(command, raw, generated ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : transfer,
                generated ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : VK_ACCESS_2_TRANSFER_WRITE_BIT,
                generated ? VK_IMAGE_LAYOUT_GENERAL : dst,
                transfer, VK_ACCESS_2_TRANSFER_READ_BIT, from, {VK_IMAGE_ASPECT_COLOR_BIT, mip-1, 1, 0, 6});
            const int a = int(size >> (mip-1)), b = int(size >> mip);
            VkImageBlit region{};
            region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip-1, 0, 6};
            region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 6};
            region.srcOffsets[1] = {a,a,1};
            region.dstOffsets[1] = {b,b,1};
            vkCmdBlitImage(command, raw, from, raw, dst, 1, &region, VK_FILTER_LINEAR);
        }
        const auto ready = [&](uint32_t mip, uint32_t count, VkImageLayout layout) {
            vk::image_barrier(command, raw, transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT,
                layout, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, {VK_IMAGE_ASPECT_COLOR_BIT, mip, count, 0, 6});
        };
        if (levels > 1) ready(0, levels-1, from);
        if (capture && levels == 1)
            vk::image_barrier(command, raw, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, view.subresourceRange);
        else ready(levels-1, 1, dst);
        Check(vkEndCommandBuffer(command), "end upload");
        fence = vk::create_fence(device);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        Check(vkQueueSubmit(context.graphicsQueue, 1, &submit, fence.handle), "submit upload");
        submitted = true;
    }
    bool Ready(bool wait) {
        const auto result = wait ? vkWaitForFences(device, 1, &fence.handle, VK_TRUE, UINT64_MAX)
                                 : vkGetFenceStatus(device, fence.handle);
        if (result == VK_NOT_READY) return false;
        Check(result, "upload completion");
        submitted = false;
        return true;
    }
};

struct Environment {
    vk::ImageWithView cube;
    IblResources ibl;
    vk::DescriptorPool pool;
    VkDescriptorSet scene{}, sky{};

    void Bind(const vk::VulkanContext& context, const SkyEnvironment::Bindings& b, VkImageView brdf) {
        // No updates to descriptors referenced by pending draws, including portal views.
        pool = vk::create_descriptor_pool(context, 5, 2);
        scene = vk::alloc_desc_set(context, pool.handle, b.sceneLayout);
        sky = vk::alloc_desc_set(context, pool.handle, b.skyLayout);
        const VkDescriptorBufferInfo ubo{b.sceneUniform, 0, VK_WHOLE_SIZE};
        const auto sampler = ibl.sampler.handle;
        constexpr auto read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const VkDescriptorImageInfo images[] = {
            {b.shadowSampler, b.shadow, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL},
            {sampler, ibl.prefilteredEnvMap.view, read},
            {sampler, ibl.irradianceMap.view, read},
            {sampler, brdf, read},
            {sampler, cube.view, read}
        };
        VkWriteDescriptorSet writes[7]{};
        for (uint32_t i = 0; i < 7; ++i) {
            auto& w = writes[i];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = i < 5 ? scene : sky;
            w.dstBinding = i < 5 ? i : i - 5;
            w.descriptorCount = 1;
            w.descriptorType = w.dstBinding ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            if (w.dstBinding) w.pImageInfo = &images[i < 5 ? i-1 : 4];
            else w.pBufferInfo = &ubo;
        }
        vkUpdateDescriptorSets(context.device, 7, writes, 0, nullptr);
    }
};

struct Request {
    std::string asset;
    fs::path fallback;
    uint32_t reload{};
    SkyCapture snapshot{};
    fs::path Path() const {
        return asset.empty() ? fs::absolute(fallback) : ResolveSkyboxAsset("Assets", asset);
    }
    std::string Label() const {
        if (snapshot.Dynamic()) return "Atmosphere";
        if (!asset.empty()) return asset;
        const auto text = fs::absolute(fallback).lexically_relative(fs::absolute("Assets")).generic_u8string();
        return {text.begin(), text.end()};
    }
};

IblBakeSettings BakeSettings(bool dynamic) {
    IblBakeSettings settings;
    if (dynamic) settings.environmentSamples = 128;
    return settings;
}

struct Pending {
    Request request;
    std::future<SkyboxSource> decode;
    std::optional<Upload> upload;
    Environment next;
    std::optional<IblBakeJob> bake;
};
} // namespace

struct SkyEnvironment::Impl {
    const vk::VulkanContext& context;
    const vk::Allocator& allocator;
    vk::ImageWithView brdf;
    Environment current;
    Request active;
    std::shared_ptr<const IblBakePipeline> filter;
    std::optional<CapturePipeline> capture;
    std::unique_ptr<Pending> pending;
    std::deque<std::pair<uint64_t, Environment>> retired;

    Impl(const vk::VulkanContext& c, const vk::Allocator& a) : context(c), allocator(a) {}
    const CapturePipeline* Generator() {
        if (!capture) capture.emplace(context);
        return &*capture;
    }
};

SkyEnvironment::SkyEnvironment() = default;
SkyEnvironment::~SkyEnvironment() = default;
void SkyEnvironment::Shutdown() { mImpl.reset(); }
SkyEnvironment::Views SkyEnvironment::Current() const {
    const auto& env = mImpl->current;
    return {env.scene, env.sky, env.cube.view, env.ibl.irradianceMap.view, env.ibl.sampler.handle,
            mImpl->active.snapshot.atmosphere};
}

void SkyEnvironment::Initialize(const vk::VulkanContext& context, const vk::Allocator& allocator,
    const Bindings& bindings, const fs::path& fallback, const std::string& asset, SkyboxStatus& status,
    const SkyCapture& initial) {
    auto state = std::make_unique<Impl>(context, allocator);
    state->active = {asset, fallback, 0, initial};
    Upload upload(context.device, bindings.commands);
    if (initial.Dynamic()) upload.Start(context, allocator, {}, state->Generator(), initial);
    else upload.Start(context, allocator, LoadSkyboxSource(state->active.Path()));
    upload.Ready(true);
    auto& env = state->current;
    env.cube = std::move(upload.cube);
    state->filter = std::make_shared<IblBakePipeline>(context);
    env.ibl = IblBakeJob(context, allocator, bindings.commands, env.cube.view, true,
        state->filter, BakeSettings(initial.Dynamic())).Finish();
    state->brdf = std::move(env.ibl.brdfLut);
    env.Bind(context, bindings, state->brdf.view);
    status = {state->active.Label(), {}, false, state->active.asset};
    status.dynamicSky = initial.Dynamic();
    mImpl = std::move(state);
}

bool SkyEnvironment::Update(const Bindings& bindings, const fs::path& fallback, EnvironmentLightingSettings& settings,
    uint32_t reload, uint64_t submitted, uint64_t completed, SkyboxStatus& status, const SkyCapture& live) {
    auto& s = *mImpl;
    auto& asset = settings.skyboxAsset;
    status.dynamicSky = s.active.snapshot.Dynamic();
    while (!s.retired.empty() && s.retired.front().first <= completed) s.retired.pop_front();
    auto& job = s.pending;
    // Compare by reference on the common path. No disk checks until selection or reload.
    const auto matches = [&](const Request& r) {
        // Wind and a running clock keep moving during filtering. Finish a
        // complete snapshot even if the next one will be due immediately.
        if (live.Dynamic() || r.snapshot.Dynamic()) return live.Dynamic() == r.snapshot.Dynamic();
        return reload == r.reload && asset == r.asset && (!asset.empty() || fallback == r.fallback);
    };
    const auto needsCapture = [&] {
        return live.Dynamic() && NeedsSkyCapture(s.active.snapshot, live,
            settings.atmosphere.useTimeOfDay && settings.atmosphere.animateTime);
    };
    if (!job && matches(s.active) && !needsCapture()) {
        status.loading = status.updatingIbl = false;
        return false;
    }
    status.loading = !live.Dynamic();
    status.updatingIbl = live.Dynamic();
    try {
        if (!job) {
            status.error.clear();
            auto pending = std::make_unique<Pending>();
            pending->request = {asset, fallback, reload, live};
            if (live.Dynamic()) {
                pending->upload.emplace(s.context.device, bindings.commands);
                pending->upload->Start(s.context, s.allocator, {}, s.Generator(), live);
            } else {
                pending->decode = std::async(std::launch::async, [path = pending->request.Path()] {
                    return LoadSkyboxSource(path);
                });
            }
            job = std::move(pending);
            return false;
        }
        // Coalesce rapid selections. Drain one outstanding GPU step before
        // releasing it; never publish a stale decode, upload or bake.
        const bool stale = !matches(job->request);
        if (job->decode.valid()) {
            if (job->decode.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
            if (stale) { job.reset(); return false; }
            const auto decoded = job->decode.get();
            job->upload.emplace(s.context.device, bindings.commands);
            job->upload->Start(s.context, s.allocator, decoded);
            return false;
        }
        if (job->upload) {
            if (!job->upload->Ready(false)) return false;
            if (stale) { job.reset(); return false; }
            job->next.cube = std::move(job->upload->cube);
            job->upload.reset();
            job->bake.emplace(s.context, s.allocator, bindings.commands, job->next.cube.view, false,
                s.filter, BakeSettings(job->request.snapshot.Dynamic()));
            return false;
        }
        if (stale) {
            if (job->bake->CanDiscard()) job.reset();
            return false;
        }
        if (!job->bake->Poll()) return false;
        auto label = job->request.Label();
        job->next.ibl = job->bake->Finish();
        job->next.Bind(s.context, bindings, s.brdf.view);
        s.retired.emplace_back(submitted, std::move(s.current));
        s.current = std::move(job->next);
        s.active = std::move(job->request);
        job.reset();
        status = {std::move(label), {}, false, s.active.asset};
        status.dynamicSky = s.active.snapshot.Dynamic();
        // A time scrub or fast cycle can already have passed the next threshold.
        status.updatingIbl = needsCapture();
        return true;
    } catch (const std::exception& e) {
        if (job && !matches(job->request)) { job.reset(); return false; }
        job.reset();
        // Keep the actual sky and its saved reference in sync. A reload is
        // explicit, so a broken file cannot cause a retry on every frame.
        asset = s.active.asset;
        settings.atmosphere.enabled = s.active.snapshot.Dynamic();
        s.active.reload = reload;
        status.error = e.what();
        status.loading = status.updatingIbl = false;
        return false;
    }
}
} // namespace engine

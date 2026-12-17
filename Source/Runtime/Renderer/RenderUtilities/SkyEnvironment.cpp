#include "SkyEnvironment.hpp"
#include "SkyboxSource.hpp"
#include "Ibl.hpp"
#include "../../Project/SkyboxAsset.hpp"
#include "../../UserState/RenderSettings.hpp"
#include "../../Rhi/commands.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/error.hpp"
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

// The transfer command, its source and destination stay alive until the fence
// signals. The render thread never waits on this fence during a hot swap.
struct Upload {
    VkDevice device;
    VkCommandPool pool;
    VkCommandBuffer command{};
    vk::Buffer staging;
    vk::ImageWithView cube;
    vk::Fence fence;
    bool submitted{};

    Upload(VkDevice device, VkCommandPool pool) : device(device), pool(pool) {}
    ~Upload() {
        if (submitted) vkWaitForFences(device, 1, &fence.handle, VK_TRUE, UINT64_MAX);
        if (command) vkFreeCommandBuffers(device, pool, 1, &command);
    }

    void Start(const vk::VulkanContext& context, const vk::Allocator& allocator, const SkyboxSource& src) {
        const auto size = src.faceSize;
        const auto format = src.hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_SRGB;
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

        staging = vk::create_buffer(allocator, src.pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        Check(vmaCopyMemoryToAllocation(allocator.allocator, src.pixels.data(), staging.allocation,
            0, src.pixels.size()), "source copy");
        command = vk::alloc_command_buffer(context, pool);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(vkBeginCommandBuffer(command, &begin), "begin upload");
        constexpr auto transfer = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        constexpr auto dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        constexpr auto from = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        vk::image_barrier(command, raw, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_LAYOUT_UNDEFINED,
            transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, dst, view.subresourceRange);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6};
        copy.imageExtent = info.extent;
        vkCmdCopyBufferToImage(command, staging.buffer, raw, dst, 1, &copy);
        for (uint32_t mip = 1; mip < levels; ++mip) {
            vk::image_barrier(command, raw, transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, dst,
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
        ready(levels-1, 1, dst);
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
    bool operator==(const Request&) const = default;
    fs::path Path() const {
        return asset.empty() ? fs::absolute(fallback) : ResolveSkyboxAsset("Assets", asset);
    }
    std::string Label() const {
        if (!asset.empty()) return asset;
        const auto text = fs::absolute(fallback).lexically_relative(fs::absolute("Assets")).generic_u8string();
        return {text.begin(), text.end()};
    }
};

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
    std::unique_ptr<Pending> pending;
    std::deque<std::pair<uint64_t, Environment>> retired;

    Impl(const vk::VulkanContext& c, const vk::Allocator& a) : context(c), allocator(a) {}
};

SkyEnvironment::SkyEnvironment() = default;
SkyEnvironment::~SkyEnvironment() = default;
void SkyEnvironment::Shutdown() { mImpl.reset(); }
SkyEnvironment::Views SkyEnvironment::Current() const {
    const auto& env = mImpl->current;
    return {env.scene, env.sky, env.cube.view, env.ibl.irradianceMap.view, env.ibl.sampler.handle};
}

void SkyEnvironment::Initialize(const vk::VulkanContext& context, const vk::Allocator& allocator,
    const Bindings& bindings, const fs::path& fallback, const std::string& asset, SkyboxStatus& status) {
    auto state = std::make_unique<Impl>(context, allocator);
    state->active = {asset, fallback};
    Upload upload(context.device, bindings.commands);
    upload.Start(context, allocator, LoadSkyboxSource(state->active.Path()));
    upload.Ready(true);
    auto& env = state->current;
    env.cube = std::move(upload.cube);
    env.ibl = create_ibl_resources(context, allocator, bindings.commands, env.cube.view);
    state->brdf = std::move(env.ibl.brdfLut);
    env.Bind(context, bindings, state->brdf.view);
    status = {state->active.Label(), {}, false, state->active.asset};
    mImpl = std::move(state);
}

bool SkyEnvironment::Update(const Bindings& bindings, const fs::path& fallback, std::string& asset,
    uint32_t reload, uint64_t submitted, uint64_t completed, SkyboxStatus& status) {
    auto& s = *mImpl;
    while (!s.retired.empty() && s.retired.front().first <= completed) s.retired.pop_front();
    auto& job = s.pending;
    // Compare by reference on the common path. No disk checks until selection or reload.
    const auto matches = [&](const Request& r) {
        return reload == r.reload && asset == r.asset && (!asset.empty() || fallback == r.fallback);
    };
    if (!job && matches(s.active)) {
        status.loading = false;
        return false;
    }
    status.loading = true;
    try {
        if (!job) {
            status.error.clear();
            auto pending = std::make_unique<Pending>();
            pending->request = {asset, fallback, reload};
            pending->decode = std::async(std::launch::async, [path = pending->request.Path()] {
                return LoadSkyboxSource(path);
            });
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
            job->bake.emplace(s.context, s.allocator, bindings.commands, job->next.cube.view);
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
        return true;
    } catch (const std::exception& e) {
        if (job && !matches(job->request)) { job.reset(); return false; }
        job.reset();
        // Keep the actual sky and its saved reference in sync. A reload is
        // explicit, so a broken file cannot cause a retry on every frame.
        asset = s.active.asset;
        s.active.reload = reload;
        status.error = e.what();
        status.loading = false;
        return false;
    }
}
} // namespace engine

#include "RayReflections.hpp"
#include "DdgiRenderer.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include <algorithm>
#include <array>

namespace engine {
namespace {
constexpr auto kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto kImage = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto kBuffer = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto kAs = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
constexpr std::array kTypes{kAs, kBuffer, kImage, kImage, kBuffer, kBuffer,
    kImage, kImage, kImage, kImage, kImage};
constexpr VkImageSubresourceRange kColor{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("Reflections {} failed ({})", what, int(result));
}

struct Constants {
    glm::mat4 inverseVP;
    glm::vec4 trace; // maximum roughness, distance, strength, pixel step
    glm::uvec4 mode; // hybrid, debug, reserved
};
static_assert(sizeof(Constants) == 96);

struct Targets {
    VkExtent2D size{}, traceSize{};
    lut::ImageWithView screen, radiance;
};
struct Materials { lut::Buffer entries, texels; };
struct Slot {
    VkDescriptorSet set{}, probes{};
    std::shared_ptr<Targets> targets;
    std::shared_ptr<Materials> materials;
};

template<class T>
lut::Buffer Upload(const lut::Allocator& allocator, const std::vector<T>& values, VkDeviceSize limit) {
    const auto size = values.size() * sizeof(T);
    if (!size || size > limit) throw lut::Error("Reflection material table exceeds storage buffer limit");
    auto result = lut::create_buffer(allocator, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    Check(vmaCopyMemoryToAllocation(allocator.allocator, values.data(), result.allocation, 0, size), "upload");
    return result;
}

void Publish(VkCommandBuffer cmd, VkImage image) {
    lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kColor);
}
void BeginTarget(VkCommandBuffer cmd, VkImage image) {
    // The preceding frame can still be sampling this scratch target.
    lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kColor);
}
} // namespace

struct RayReflections::Impl {
    lut::DescriptorSetLayout setLayout, probeSetLayout;
    lut::PipelineLayout layout, probeLayout;
    lut::Pipeline trace, resolve, probeTrace;
    lut::Sampler sampler;
    lut::DescriptorPool pool;
    std::vector<Slot> slots;
    std::shared_ptr<Targets> targets;
    std::shared_ptr<Materials> materials;
    VkDeviceSize limit{};
    ReflectionSettings settings;
    Inputs inputs{};
    VkDescriptorSet set{}, probeSet{};

    Impl(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout, uint32_t count) {
        const auto device = window.device;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(window.physicalDevice, &props);
        limit = props.limits.maxStorageBufferRange;
        std::array<VkDescriptorSetLayoutBinding, kTypes.size()> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, kTypes[i], 1, VK_SHADER_STAGE_FRAGMENT_BIT};
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = uint32_t(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayout ds{};
        Check(vkCreateDescriptorSetLayout(device, &info, nullptr, &ds), "set layout");
        setLayout = lut::DescriptorSetLayout(device, ds);
        const VkDescriptorSetLayout sets[]{sceneLayout, ds};
        const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Constants)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 2;
        pl.pSetLayouts = sets;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &range;
        VkPipelineLayout handle{};
        Check(vkCreatePipelineLayout(device, &pl, nullptr, &handle), "layout");
        layout = lut::PipelineLayout(device, handle);
        trace = CreateFullscreenEffectPipeline(window, handle, "Assets/Shaders/spirv/reflection_trace.frag.spv", kFormat);
        resolve = CreateFullscreenEffectPipeline(window, handle, "Assets/Shaders/spirv/reflection_resolve.frag.spv", kFormat);
        VkSamplerCreateInfo sm{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sm.addressModeU = sm.addressModeV = sm.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler nearest{};
        Check(vkCreateSampler(device, &sm, nullptr, &nearest), "sampler");
        sampler = lut::Sampler(device, nearest);
        const VkDescriptorPoolSize sizes[]{{kAs, count}, {kBuffer, count * 5}, {kImage, count * 7},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count}};
        VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        create.maxSets = count * 2;
        create.poolSizeCount = uint32_t(std::size(sizes));
        create.pPoolSizes = sizes;
        VkDescriptorPool raw{};
        Check(vkCreateDescriptorPool(device, &create, nullptr, &raw), "pool");
        pool = lut::DescriptorPool(device, raw);
        slots.resize(count);
        for (auto& frame : slots) frame.set = lut::alloc_desc_set(window, raw, ds);
    }

    // Only the DDGI variant needs these bindings. Avoid exposing the rest of
    // the probe update set (including its render targets) to the ray shader.
    void BindProbes(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout,
                    Slot& frame, const DdgiRenderer& ddgi) {
        constexpr VkDescriptorSetLayoutBinding bindings[]{
            {3, kBuffer, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
            {6, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
            {17, kBuffer, 1, VK_SHADER_STAGE_FRAGMENT_BIT}};
        if (!probeTrace.handle) {
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            info.bindingCount = uint32_t(std::size(bindings));
            info.pBindings = bindings;
            VkDescriptorSetLayout ds{};
            Check(vkCreateDescriptorSetLayout(window.device, &info, nullptr, &ds), "probe bindings");
            probeSetLayout = lut::DescriptorSetLayout(window.device, ds);
            const VkDescriptorSetLayout sets[]{sceneLayout, setLayout.handle, ds};
            const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Constants)};
            VkPipelineLayoutCreateInfo create{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            create.setLayoutCount = uint32_t(std::size(sets));
            create.pSetLayouts = sets;
            create.pushConstantRangeCount = 1;
            create.pPushConstantRanges = &range;
            VkPipelineLayout handle{};
            Check(vkCreatePipelineLayout(window.device, &create, nullptr, &handle), "probe layout");
            probeLayout = lut::PipelineLayout(window.device, handle);
            probeTrace = CreateFullscreenEffectPipeline(window, handle,
                "Assets/Shaders/spirv/reflection_ddgi.frag.spv", kFormat);
        }
        if (!frame.probes) frame.probes = lut::alloc_desc_set(window, pool.handle, probeSetLayout.handle);
        probeSet = frame.probes;
        const auto buffers = ddgi.ReflectionProbes();
        std::array<VkWriteDescriptorSet, std::size(bindings)> writes{};
        for (size_t i = 0; i < writes.size(); ++i)
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, probeSet, bindings[i].binding,
                0, 1, bindings[i].descriptorType, nullptr, &buffers[i], nullptr};
        vkUpdateDescriptorSets(window.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    }

    void Bind(VkDevice device, const RayQueryScene::Inputs& rays) const {
        VkWriteDescriptorSetAccelerationStructureKHR top{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        top.accelerationStructureCount = 1;
        top.pAccelerationStructures = &rays.world;
        const VkDescriptorBufferInfo buffers[]{{rays.meshes, 0, VK_WHOLE_SIZE},
            {materials->entries.buffer, 0, VK_WHOLE_SIZE}, {materials->texels.buffer, 0, VK_WHOLE_SIZE}};
        const VkImageView views[]{inputs.depth.view, inputs.normal.view, inputs.albedo.view,
            inputs.emission.view, inputs.material.view, targets->screen.view ? targets->screen.view : inputs.normal.view,
            targets->radiance.view};
        std::array<VkDescriptorImageInfo, std::size(views)> images{};
        std::array<VkWriteDescriptorSet, kTypes.size()> writes{};
        uint32_t image = 0, buffer = 0;
        for (uint32_t i = 0; i < writes.size(); ++i) {
            auto& w = writes[i];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstBinding = i;
            w.dstSet = set;
            w.descriptorCount = 1;
            w.descriptorType = kTypes[i];
            if (kTypes[i] == kAs) w.pNext = &top;
            else if (kTypes[i] == kBuffer) w.pBufferInfo = &buffers[buffer++];
            else {
                images[image] = {sampler.handle, views[image], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                w.pImageInfo = &images[image++];
            }
        }
        vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    }
};

RayReflections::RayReflections() = default;
RayReflections::~RayReflections() = default;
void RayReflections::Shutdown() { mImpl.reset(); }
void RayReflections::Invalidate() {
    if (!mImpl) return;
    mImpl->materials.reset();
    mImpl->targets.reset();
}

bool RayReflections::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator, size_t slot,
    size_t frameCount, const RayQueryScene* scene, const ReflectionSettings& settings, VkDescriptorSetLayout sceneLayout,
    VkExtent2D size, Inputs inputs, std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures, ReflectionStatus& status) {
    status = {};
    // Recycle references only after this slot's fence has signalled.
    if (mImpl && slot < mImpl->slots.size()) {
        mImpl->slots[slot].materials.reset();
        mImpl->slots[slot].targets.reset();
    }
    if (!scene || !size.width || !size.height) {
        Invalidate();
        return false;
    }
    try {
        if (!mImpl || frameCount != mImpl->slots.size())
            mImpl = std::make_unique<Impl>(window, sceneLayout, uint32_t(frameCount));
        auto& state = *mImpl;
        auto& frame = state.slots.at(slot);
        const auto rays = scene->LightingInputs();
        if (!state.materials || rays.layoutChanged || rays.materialsChanged) {
            const auto data = BuildDdgiMaterials(rays.batches, geometry, model, textures);
            auto next = std::make_shared<Materials>();
            next->entries = Upload(allocator, data.materials, state.limit);
            next->texels = Upload(allocator, data.texels, state.limit);
            state.materials = std::move(next);
        }
        if (!state.targets || state.targets->size.width != size.width || state.targets->size.height != size.height ||
            settings.halfResolution != state.settings.halfResolution || settings.mode != state.settings.mode) {
            auto next = std::make_shared<Targets>();
            next->size = size;
            next->traceSize = settings.halfResolution ? VkExtent2D{(size.width+1)/2, (size.height+1)/2} : size;
            next->radiance = create_offscreen_buffer(window, allocator, next->traceSize);
            if (settings.mode == ReflectionMode::Hybrid)
                next->screen = create_offscreen_buffer(window, allocator, size);
            state.targets = std::move(next);
        }
        state.inputs = inputs;
        state.settings = settings;
        frame.targets = state.targets;
        frame.materials = state.materials;
        state.set = frame.set;
        state.Bind(window.device, rays);
        state.probeSet = VK_NULL_HANDLE;
        if (inputs.ddgi) state.BindProbes(window, sceneLayout, frame, *inputs.ddgi);
        status.active = true;
    } catch (const std::exception& e) {
        Invalidate();
        status.message = std::string("Using SSR. ") + e.what();
    }
    return status.active;
}

bool RayReflections::Hybrid() const { return mImpl->settings.mode == ReflectionMode::Hybrid; }
bool RayReflections::Diagnostic() const { return mImpl->settings.debug != ReflectionDebug::Off; }

ImageAndView RayReflections::ScreenTarget(FrameGraphCapture& graph) const {
    const auto& t = *mImpl->targets;
    graph.Image(t.screen.image, "SSR hit radiance", t.size);
    return {t.screen.image, t.screen.view};
}

void RayReflections::Record(VkCommandBuffer cmd, VkDescriptorSet scene, const glm::mat4& viewProjection,
    const ImageAndView& output, FrameGraphCapture& graph) const {
    const auto& state = *mImpl;
    const auto& t = *state.targets;
    const auto& s = state.settings;
    const Constants pc{glm::inverse(viewProjection), {s.maxRoughness, s.maxDistance, s.strength, s.halfResolution ? 2.f : 1.f},
        {Hybrid() ? 1u : 0u, uint32_t(s.debug), 0, 0}};
    const VkDescriptorSet sets[]{scene, state.set, state.probeSet};
    auto draw = [&](VkPipeline pipe, VkExtent2D extent, VkImageView target, bool probes = false) {
        const auto layout = probes ? state.probeLayout.handle : state.layout.handle;
        graph.Viewport(extent);
        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = target;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea.extent = extent;
        info.layerCount = info.colorAttachmentCount = 1;
        info.pColorAttachments = &color;
        vkCmdBeginRendering(cmd, &info);
        const VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
        const VkRect2D rect{{0,0}, extent};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &rect);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, probes ? 3 : 2, sets, 0, nullptr);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
    };
    using Access = FrameGraph::Access;
    auto markReceivers = [&] {
        for (auto image : {state.inputs.depth, state.inputs.normal, state.inputs.material})
            graph.Use(image.image, Access::Sample);
        if (Hybrid()) graph.Use(t.screen.image, Access::Sample);
    };
    graph.Image(t.radiance.image, "Ray hit radiance and distance", t.traceSize);
    graph.Pass("RT reflections trace", "Reflections");
    markReceivers();
    graph.Use(t.radiance.image, Access::Color);
    BeginTarget(cmd, t.radiance.image);
    draw(state.probeSet ? state.probeTrace.handle : state.trace.handle,
         t.traceSize, t.radiance.view, state.probeSet != VK_NULL_HANDLE);
    Publish(cmd, t.radiance.image);
    graph.Pass("RT reflections resolve", "Reflections");
    markReceivers();
    graph.Use(state.inputs.albedo.image, Access::Sample);
    graph.Use(state.inputs.emission.image, Access::Sample);
    graph.Use(t.radiance.image, Access::Sample);
    graph.Use(output.image, Access::Color);
    BeginTarget(cmd, output.image);
    draw(state.resolve.handle, t.size, output.view);
    Publish(cmd, output.image);
}
} // namespace engine

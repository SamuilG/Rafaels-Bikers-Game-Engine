#include "ScreenSpaceGi.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/synch.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <utility>

namespace {
constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr uint32_t kBindingCount = 14;
constexpr uint32_t kAdaptiveSteps = 16u;
constexpr VkImageLayout kSampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkImageLayout kDepthRead = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
constexpr VkImageLayout kColor = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

struct alignas(16) Parameters {
    glm::mat4 projection;
    std::array<glm::vec4, 3> viewAxes;
    float radius, strength;
    uint32_t frame, flags;
};
static_assert(sizeof(Parameters) == 128 && offsetof(Parameters, flags) == 124);

void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw labut2::Error("{} failed ({})", operation, int(result));
}

void Transition(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to) {
    // These same images are reused in submission order on the graphics queue.
    const auto stages = from == kColor ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT :
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    const auto access = from == kColor ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    labut2::image_barrier(cmd, image, stages, access, from,
        to == kColor ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        to == kColor ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, to,
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1});
}

ImageAndView View(const labut2::ImageWithView& image) { return {image.image, image.view}; }

auto InputViews(const engine::ScreenSpaceGi::Inputs& in) {
    return std::array{in.depth.view, in.normal.view, in.bright.view, in.albedo.view,
        in.emissiveMetallic.view, in.motion.view, in.color.view, in.ssr.view, in.ssao.view};
}
}

namespace engine {
bool ScreenSpaceGi::NeedsConfigure(VkExtent2D extent, const Inputs& inputs) const {
    return !mPool.handle || extent.width != mExtent.width || extent.height != mExtent.height ||
        InputViews(inputs) != InputViews(mInputs);
}

void ScreenSpaceGi::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator, const Inputs& inputs, VkExtent2D extent) {
    if (!mLayout.handle) {
        std::array<VkDescriptorSetLayoutBinding, kBindingCount> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = uint32_t(bindings.size());
        setInfo.pBindings = bindings.data();
        VkDescriptorSetLayout setLayout{};
        Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &setLayout), "SSGI descriptor layout");
        mSetLayout = lut::DescriptorSetLayout(window.device, setLayout);

        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Parameters)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "SSGI pipeline layout");
        mLayout = lut::PipelineLayout(window.device, layout);
        mTrace = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/ssgi_trace.frag.spv", kFormat);
        mTemporal = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/ssgi_temporal.frag.spv", kFormat, 15, 2);
        mSpatial = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/ssgi_spatial.frag.spv", kFormat);
        mComposite = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/ssgi_composite.frag.spv", kFormat);

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler{};
        Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "SSGI sampler");
        mSampler = lut::Sampler(window.device, sampler);
    }
    mPool = {};
    mInputs = inputs;
    mExtent = extent.width && extent.height ? extent : window.swapchainExtent;
    mHalfExtent = {(mExtent.width + 1) / 2, (mExtent.height + 1) / 2};
    mSource = create_offscreen_buffer(window, allocator, mExtent);
    auto halfTarget = [&] { return create_offscreen_buffer(window, allocator, mHalfExtent, 0); };
    mRaw = halfTarget();
    mFiltered = halfTarget();
    for (auto& history : mHistory) {
        history.signal = halfTarget();
        history.guide = halfTarget();
    }

    constexpr uint32_t setCount = 2 * 4;
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, setCount * kBindingCount};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = setCount;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    VkDescriptorPool pool{};
    Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "SSGI descriptor pool");
    mPool = lut::DescriptorPool(window.device, pool);
    std::array<VkDescriptorSetLayout, setCount> layouts;
    layouts.fill(mSetLayout.handle);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool;
    allocate.descriptorSetCount = setCount;
    allocate.pSetLayouts = layouts.data();
    std::array<VkDescriptorSet, setCount> sets{};
    Check(vkAllocateDescriptorSets(window.device, &allocate, sets.data()), "SSGI descriptor sets");

    // Descriptors are immutable while frames are in flight. Each history
    // direction has separate sets, so neither output can alias a sampled input.
    using Binding = std::pair<uint32_t, VkImageView>;
    auto update = [&](VkDescriptorSet set, std::initializer_list<Binding> bindings) {
        std::array<VkDescriptorImageInfo, kBindingCount> images{};
        std::array<VkWriteDescriptorSet, kBindingCount> writes{};
        uint32_t i = 0;
        for (auto [binding, view] : bindings) {
            images[i] = {mSampler.handle, view, binding == 0 ? kDepthRead : kSampled};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = set;
            writes[i].dstBinding = binding;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &images[i];
            ++i;
        }
        vkUpdateDescriptorSets(window.device, i, writes.data(), 0, nullptr);
    };
    for (uint32_t i = 0; i < 2; ++i) {
        auto& current = mHistory[i];
        const auto& previous = mHistory[1 - i];
        current.trace = sets[4 * i];
        current.temporal = sets[1 + 4 * i];
        current.spatial = sets[2 + 4 * i];
        current.composite = sets[3 + 4 * i];
        update(current.trace, {{0, inputs.depth.view}, {1, inputs.normal.view}, {2, inputs.bright.view},
            {3, mSource.view}, {5, inputs.motion.view}, {6, previous.signal.view}, {7, previous.guide.view}});
        update(current.temporal, {{0, inputs.depth.view}, {1, inputs.normal.view}, {2, inputs.bright.view},
            {4, mRaw.view}, {5, inputs.motion.view}, {6, previous.signal.view}, {7, previous.guide.view}});
        update(current.spatial, {{6, current.signal.view}, {7, current.guide.view}});
        update(current.composite, {{0, inputs.depth.view}, {1, inputs.normal.view}, {2, inputs.bright.view},
            {7, current.guide.view}, {8, mFiltered.view}, {9, inputs.albedo.view}, {10, inputs.emissiveMetallic.view},
            {11, inputs.color.view}, {12, inputs.ssr.view}, {13, inputs.ssao.view}});
    }
    mHistoryLayoutsReady = false;
}

void ScreenSpaceGi::Draw(VkCommandBuffer cmd, VkPipeline pipeline, VkDescriptorSet set, VkExtent2D extent,
    std::span<const ImageAndView> targets, const void* parameters) const {
    std::array<VkRenderingAttachmentInfo, 2> attachments{};
    for (size_t i = 0; i < targets.size(); ++i) {
        attachments[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        attachments[i].imageView = targets[i].view;
        attachments[i].imageLayout = kColor;
        attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = uint32_t(targets.size());
    rendering.pColorAttachments = attachments.data();
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdBeginRendering(cmd, &rendering);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mLayout.handle, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, mLayout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Parameters), parameters);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}

void ScreenSpaceGi::Record(VkCommandBuffer cmd, const ImageAndView& output, const glsl::SceneUniform& scene,
    const ScreenSpaceGiSettings& settings, uint32_t frame, bool historyValid, bool editorBackdrop, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph);
    using Access = FrameGraph::Access;
    historyValid &= mHistoryLayoutsReady && frame != 0;
    const uint32_t write = frame % 2;
    const auto& current = mHistory[write];
    const auto& previous = mHistory[1 - write];
    uint32_t samplingFlags;
    if (settings.method == ScreenSpaceGiMethod::VisibilitySlices) {
        const auto slices = uint32_t(std::clamp(settings.sliceCount,
            ScreenSpaceGiSettings::kMinSliceCount, ScreenSpaceGiSettings::kMaxSliceCount));
        const auto steps = uint32_t(std::clamp(settings.sliceSteps,
            ScreenSpaceGiSettings::kMinSliceSteps, ScreenSpaceGiSettings::kMaxSliceSteps));
        const auto thicknessTenths = uint32_t(std::round(10.0f * std::clamp(settings.thickness,
            ScreenSpaceGiSettings::kMinThickness, ScreenSpaceGiSettings::kMaxThickness)));
        samplingFlags = 8u | (slices << 8u) | (steps << 16u) | (thicknessTenths << 24u);
        if (steps > ScreenSpaceGiSettings::kMinSliceSteps) samplingFlags |= kAdaptiveSteps;
    } else {
        const auto rays = uint32_t(std::clamp(settings.rayCount,
            ScreenSpaceGiSettings::kMinRayCount, ScreenSpaceGiSettings::kMaxRayCount));
        samplingFlags = rays << 8u;
    }
    const Parameters parameters{scene.projection, {scene.camera[0], scene.camera[1], scene.camera[2]},
        std::clamp(settings.radius, 0.5f, ScreenSpaceGiSettings::kMaxRadius),
        std::clamp(settings.intensity, 0.0f, ScreenSpaceGiSettings::kMaxIntensity), frame,
        (historyValid ? 1u : 0u) | (editorBackdrop ? 2u : 0u) | (settings.indirectOnly ? 4u : 0u) | samplingFlags};

    graph.Image(mRaw.image, "SSGI radiance / confidence", mHalfExtent, kFormat);
    graph.Image(mFiltered.image, "SSGI filtered radiance", mHalfExtent, kFormat);
    for (uint32_t i = 0; i < 2; ++i) {
        graph.Image(mHistory[i].signal.image, i == 0 ? "SSGI history A" : "SSGI history B", mHalfExtent, kFormat, 1, true);
        graph.Image(mHistory[i].guide.image, i == 0 ? "SSGI history guide A" : "SSGI history guide B", mHalfExtent, kFormat, 1, true);
    }
    const std::array guides{mInputs.depth.image, mInputs.normal.image, mInputs.bright.image};

    graph.Pass("SSGI ray trace", "Screen-space GI");
    graph.Viewport(mHalfExtent);
    if (!mHistoryLayoutsReady) {
        // Trace and resolve share these descriptors. Initialize read-only
        // layouts before tracing even when the shader skips unwritten history.
        for (const auto& history : mHistory)
            for (VkImage image : {VkImage(history.signal.image), VkImage(history.guide.image)})
                Transition(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, kSampled);
        mHistoryLayoutsReady = true;
    }
    for (auto guide : guides) graph.Use(guide, Access::Sample);
    graph.Use(mSource.image, Access::Sample);
    if (historyValid && (samplingFlags & kAdaptiveSteps) != 0u) {
        graph.Use(mInputs.motion.image, Access::Sample);
        graph.Use(previous.signal.image, Access::Sample);
        graph.Use(previous.guide.image, Access::Sample);
    }
    graph.Use(mRaw.image, Access::Color);
    Transition(cmd, mRaw.image, VK_IMAGE_LAYOUT_UNDEFINED, kColor);
    Draw(cmd, mTrace.handle, current.trace, mHalfExtent, std::array{View(mRaw)}, &parameters);
    Transition(cmd, mRaw.image, kColor, kSampled);

    graph.Pass("SSGI temporal resolve", "Screen-space GI");
    graph.Viewport(mHalfExtent);
    for (auto guide : guides) graph.Use(guide, Access::Sample);
    graph.Use(mRaw.image, Access::Sample);
    graph.Use(mInputs.motion.image, Access::Sample);
    if (historyValid) {
        graph.Use(previous.signal.image, Access::Sample);
        graph.Use(previous.guide.image, Access::Sample);
    }
    const std::array historyTargets{View(current.signal), View(current.guide)};
    for (const auto& target : historyTargets) {
        graph.Use(target.image, Access::Color);
        Transition(cmd, target.image, kSampled, kColor);
    }
    Draw(cmd, mTemporal.handle, current.temporal, mHalfExtent, historyTargets, &parameters);
    for (const auto& target : historyTargets) Transition(cmd, target.image, kColor, kSampled);

    graph.Pass("SSGI spatial filter", "Screen-space GI");
    for (const auto& target : historyTargets) graph.Use(target.image, Access::Sample);
    graph.Use(mFiltered.image, Access::Color);
    Transition(cmd, mFiltered.image, VK_IMAGE_LAYOUT_UNDEFINED, kColor);
    Draw(cmd, mSpatial.handle, current.spatial, mHalfExtent, std::array{View(mFiltered)}, &parameters);
    Transition(cmd, mFiltered.image, kColor, kSampled);

    graph.Pass("SSGI upsample / HDR composition", "Screen-space GI");
    for (auto guide : guides) graph.Use(guide, Access::Sample);
    for (VkImage image : {VkImage(mFiltered.image), VkImage(current.guide.image),
        mInputs.albedo.image, mInputs.emissiveMetallic.image, mInputs.color.image, mInputs.ssr.image, mInputs.ssao.image})
        graph.Use(image, Access::Sample);
    graph.Use(output.image, Access::Color);
    Draw(cmd, mComposite.handle, current.composite, mExtent, std::array{output}, &parameters);
}
}

#include "ScreenSpaceGi.hpp"
#include "RtgiTrace.hpp"
#include <cstring>
#include "SsrDepthHierarchy.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/synch.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <string>
#include <utility>

namespace {
constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr uint32_t kBindingCount = 15;
constexpr uint32_t kAdaptiveSteps = 16u;
constexpr uint32_t kRadianceCascades = 32u;
constexpr uint32_t kSkyVisibility = 1u << 31;
using Rc = engine::RadianceCascadeSettings;
int CascadeCount(const Rc& rc) { return std::clamp(rc.cascadeCount, Rc::kMinCascadeCount, Rc::kMaxCascadeCount); }
int ProbeSpacing(const Rc& rc) { return rc.probeSpacing == 8 ? 8 : 4; }
int BaseDirections(const Rc& rc) { return rc.baseDirections == 16 ? 16 : 8; }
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
        in.emissiveMetallic.view, in.motion.view, in.color.view, in.ssao.view, in.material.view};
}
}

namespace engine {
lut::DescriptorSetLayout ScreenSpaceGi::CreateFilterLayout(VkDevice device) {
    std::array<VkDescriptorSetLayoutBinding, 8> bindings{};
    for (uint32_t i = 0; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(bindings.size());
    info.pBindings = bindings.data();
    VkDescriptorSetLayout layout{};
    Check(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout), "GI filter descriptor layout");
    return lut::DescriptorSetLayout(device, layout);
}

bool ScreenSpaceGi::NeedsConfigure(VkExtent2D extent, const Inputs& inputs, const ScreenSpaceGiSettings& settings) const {
    const auto& rc = settings.rc;
    // Keep the atlases for instant A/B switching, but allocate none for ordinary SSGI.
    if (!inputs.traced && settings.method == ScreenSpaceGiMethod::RadianceCascades &&
        (CascadeCount(rc) != mCascadeCount || ProbeSpacing(rc) != mProbeSpacing ||
            BaseDirections(rc) != mBaseDirections)) return true;
    return !mPool.handle || extent.width != mExtent.width || extent.height != mExtent.height ||
        inputs.traced != mInputs.traced || inputs.fullResolution != mInputs.fullResolution || inputs.guided != mInputs.guided ||
        inputs.hybrid != mInputs.hybrid || InputViews(inputs) != InputViews(mInputs);
}

void ScreenSpaceGi::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator, const Inputs& inputs,
    const ScreenSpaceGiSettings& settings, VkExtent2D extent) {
    if (!mLayout.handle) {
        std::array<VkDescriptorSetLayoutBinding, kBindingCount> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        mSetLayout = CreateFilterLayout(window.device);

        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Parameters)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &mSetLayout.handle;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "SSGI pipeline layout");
        mLayout = lut::PipelineLayout(window.device, layout);
        mTrace = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/ssgi_trace.frag.spv", kFormat);
        mTemporal = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/ssgi_temporal.frag.spv", kFormat, 15, 2);
        mSpatial = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/ssgi_spatial.frag.spv", kFormat);
        // Use the currently published scene set for diffuse IBL, including
        // live sky replacements. Only eleven screen textures are needed here,
        // keeping the total below Vulkan's minimum limit of sixteen samplers.
        std::array<VkDescriptorSetLayoutBinding, 11> compositeBindings{};
        std::copy_n(bindings.begin(), 3, compositeBindings.begin());
        std::copy(bindings.begin() + 7, bindings.end(), compositeBindings.begin() + 3);
        setInfo.bindingCount = uint32_t(compositeBindings.size());
        setInfo.pBindings = compositeBindings.data();
        VkDescriptorSetLayout compositeSet{};
        Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &compositeSet), "SSGI composite descriptors");
        mCompositeSetLayout = lut::DescriptorSetLayout(window.device, compositeSet);
        const VkDescriptorSetLayout layouts[]{inputs.sceneLayout, compositeSet};
        layoutInfo.setLayoutCount = 2;
        layoutInfo.pSetLayouts = layouts;
        VkPipelineLayout compositeLayout{};
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &compositeLayout), "SSGI composite layout");
        mCompositeLayout = lut::PipelineLayout(window.device, compositeLayout);
        mComposite = CreateFullscreenEffectPipeline(window, compositeLayout, "Assets/Shaders/spirv/ssgi_composite.frag.spv", kFormat);

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler{};
        Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "SSGI sampler");
        mSampler = lut::Sampler(window.device, sampler);
    }
    if (inputs.guided && !mGuidedTemporal.handle)
        mGuidedTemporal = CreateFullscreenEffectPipeline(window, mLayout.handle, "Assets/Shaders/spirv/rtgi_temporal.frag.spv",
            kFormat, 15, 3);
    if (inputs.hybrid && !mBounceResolve.handle)
        mBounceResolve = CreateFullscreenEffectPipeline(window, mCompositeLayout.handle,
            "Assets/Shaders/spirv/rtgi_guided_hybrid_resolve.frag.spv", kFormat);
    mPool = {};
    mInputs = inputs;
    mExtent = extent.width && extent.height ? extent : window.swapchainExtent;
    mTraceExtent = inputs.fullResolution ? mExtent : VkExtent2D{(mExtent.width + 1) / 2, (mExtent.height + 1) / 2};
    mSource = {};
    if (!inputs.traced) mSource = create_offscreen_buffer(window, allocator, mExtent);
    auto traceTarget = [&] { return create_offscreen_buffer(window, allocator, mTraceExtent, 0); };
    for (auto& image : mRadiance) image = traceTarget();
    for (auto& history : mHistory) {
        history.signal = traceTarget();
        history.guide = traceTarget();
        history.moments = {};
        if (inputs.guided) history.moments = traceTarget();
    }

    mCascades = {};
    mCascadeCount = !inputs.traced && settings.method == ScreenSpaceGiMethod::RadianceCascades ? CascadeCount(settings.rc) : 0;
    mBaseDirections = BaseDirections(settings.rc);
    mProbeSpacing = ProbeSpacing(settings.rc);
    if (mCascadeCount && !mRcTrace.handle) {
        mRcTrace = CreateFullscreenEffectPipeline(window, mLayout.handle, "Assets/Shaders/spirv/rc_trace.frag.spv", kFormat);
        mRcResolve = CreateFullscreenEffectPipeline(window, mLayout.handle, "Assets/Shaders/spirv/rc_resolve.frag.spv", kFormat);
    }
    // Each level quarters the number of probes and doubles the number of
    // directions, alternating the two angular axes (see rc_common.glsl).
    for (int i = 0; i < mCascadeCount; ++i) {
        const uint32_t spacing = uint32_t(mProbeSpacing) << i;
        const uint32_t columns = 4u << ((i + 1) / 2);
        const uint32_t rows = uint32_t(mBaseDirections / 4) << (i / 2);
        auto& layer = mCascades[i];
        layer.extent = {((mExtent.width + spacing - 1) / spacing) * columns,
            ((mExtent.height + spacing - 1) / spacing) * rows};
        layer.intervals = create_offscreen_buffer(window, allocator, layer.extent, 0);
    }
    const uint32_t compositeSets = inputs.hybrid ? 4 : 2;
    const uint32_t historySets = 6 + compositeSets;
    constexpr uint32_t maxSets = 10 + 2 * Rc::kMaxCascadeCount;
    const uint32_t setCount = historySets + 2 * uint32_t(mCascadeCount);
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (setCount - compositeSets) * 8 + compositeSets * 11};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = setCount;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    VkDescriptorPool pool{};
    Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "SSGI descriptor pool");
    mPool = lut::DescriptorPool(window.device, pool);
    std::array<VkDescriptorSetLayout, maxSets> layouts;
    layouts.fill(mSetLayout.handle);
    layouts[3] = layouts[7] = mCompositeSetLayout.handle;
    if (inputs.hybrid) layouts[8] = layouts[9] = mCompositeSetLayout.handle;
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool;
    allocate.descriptorSetCount = setCount;
    allocate.pSetLayouts = layouts.data();
    std::array<VkDescriptorSet, maxSets> sets{};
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
            if (binding == 5 && inputs.hierarchy && inputs.hierarchy->View() == view)
                images[i].sampler = inputs.hierarchy->Sampler();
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
        // In RTGI the raw target becomes the filtered history after temporal resolve.
        // The previous temporal signal is dead by then, so it can hold the horizontal pass.
        const auto& raw = mRadiance[inputs.traced ? i : 0];
        const auto& filtered = inputs.traced ? raw : mRadiance[1];
        // Binding 3 supplies the local history age. Classic stores it in signal.a,
        // while the guided path stores it in moments.z.
        const auto stats = inputs.guided ? current.moments.view : current.signal.view;
        if (inputs.traced) update(current.trace, {{0, inputs.depth.view}, {1, previous.guide.view}, {3, stats},
            {4, mRadiance[1 - i].view}, {5, inputs.motion.view}, {6, previous.signal.view}, {7, current.guide.view}});
        else update(current.trace, {{0, inputs.depth.view}, {1, inputs.normal.view}, {2, inputs.bright.view},
            {3, mSource.view}, {5, inputs.motion.view}, {6, previous.signal.view}, {7, previous.guide.view}});
        update(current.temporal, {{0, inputs.depth.view}, {1, inputs.normal.view}, {2, inputs.bright.view},
            {3, inputs.guided ? previous.moments.view : previous.guide.view},
            {4, raw.view}, {5, inputs.motion.view}, {6, previous.signal.view}, {7, previous.guide.view}});
        update(current.spatial, {{0, inputs.depth.view}, {1, current.guide.view}, {3, stats},
            {4, current.signal.view}, {5, inputs.motion.view}, {6, current.signal.view}, {7, current.guide.view}});
        const auto composite = [&](VkDescriptorSet set, VkImageView radiance) {
            update(set, {{0, inputs.depth.view}, {1, inputs.normal.view}, {2, inputs.bright.view},
                {7, current.guide.view}, {8, radiance}, {9, inputs.albedo.view}, {10, inputs.emissiveMetallic.view},
                {11, inputs.color.view}, {13, inputs.ssao.view}, {14, inputs.material.view}});
        };
        composite(current.composite, filtered.view);
        if (inputs.hybrid) {
            current.hybridComposite = sets[8 + i];
            composite(current.hybridComposite, previous.signal.view);
        }
    }
    for (int i = 0; i < mCascadeCount; ++i) {
        auto& layer = mCascades[i];
        layer.trace = sets[historySets + 2 * i];
        layer.resolve = sets[historySets + 2 * i + 1];
        const auto farther = i + 1 < mCascadeCount ? mCascades[i + 1].intervals.view : mSource.view;
        const auto hierarchy = inputs.hierarchy && inputs.hierarchy->View() ? inputs.hierarchy->View() : mSource.view;
        update(layer.trace, {{0, inputs.depth.view}, {1, inputs.normal.view}, {2, inputs.bright.view},
            {3, mSource.view}, {4, farther}, {5, hierarchy}});
        update(layer.resolve, {{0, inputs.depth.view}, {1, inputs.normal.view}, {2, inputs.bright.view},
            {4, layer.intervals.view}});
    }
    mHistoryLayoutsReady = false;
}

void ScreenSpaceGi::Draw(VkCommandBuffer cmd, VkPipeline pipeline, VkDescriptorSet set, VkExtent2D extent,
    std::span<const ImageAndView> targets, const void* parameters, VkDescriptorSet sceneSet,
    VkPipelineLayout traceLayout, VkDescriptorSet feedback, VkDescriptorSet cache) const {
    std::array<VkRenderingAttachmentInfo, 3> attachments{};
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
    const auto layout = traceLayout ? traceLayout : sceneSet ? mCompositeLayout.handle : mLayout.handle;
    const VkDescriptorSet sets[]{sceneSet, set, feedback};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0,
        feedback ? 3u : sceneSet ? 2u : 1u, sceneSet ? sets : &set, 0, nullptr);
    if (cache)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 3, 1, &cache, 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Parameters), parameters);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}

void ScreenSpaceGi::Record(VkCommandBuffer cmd, const ImageAndView& output, const glsl::SceneUniform& scene,
    const ScreenSpaceGiSettings& settings, uint32_t frame, bool historyValid, bool editorBackdrop,
    VkDescriptorSet sceneSet, FrameGraph* frameGraph, const RtgiTrace* trace) {
    FrameGraphCapture graph(frameGraph);
    using Access = FrameGraph::Access;
    historyValid &= mHistoryLayoutsReady && frame != 0;
    const uint32_t write = frame % 2;
    const auto& current = mHistory[write];
    const auto& previous = mHistory[1 - write];
    const auto& raw = mRadiance[trace ? write : 0];
    const auto& filtered = trace ? raw : mRadiance[1];
    uint32_t samplingFlags;
    const auto rt = trace ? trace->Current() : RtgiTrace::Dispatch{};
    const bool cascaded = !trace && settings.method == ScreenSpaceGiMethod::RadianceCascades;
    const auto& rc = settings.rc;
    if (trace) {
        const auto samples = uint32_t(std::clamp(rt.settings.samples, 1, RtgiSettings::kMaxSamples));
        samplingFlags = (1u << 30) | (mInputs.fullResolution ? 1u << 29 : 0u) |
            (samples << 8) | (rt.settings.sunShadows ? 1u << 16 : 0u);
        const bool cacheOnly = rt.cacheSet && rt.settings.cacheOnly && !rt.settings.Hybrid();
        if (cacheOnly) samplingFlags |= 1u << 24;
        if (rt.relight) samplingFlags |= 1u << 25;
        if (mInputs.guided) {
            const auto& r = rt.settings;
            samplingFlags |= (1u << 17) | (rt.skinnedCount ? 1u << 18 : 0u) |
                (rt.skinnedCount && r.skinnedBounce ? 1u << 19 : 0u) |
                (rt.emitterCount && !cacheOnly ? 1u << 20 : 0u) | (cacheOnly || r.BounceInspecting() ? 0u : uint32_t(r.debug) << 21);
            if (r.adaptive && r.historyWeight > 0.f && r.stableRate < 4)
                samplingFlags |= kAdaptiveSteps;
        }
    } else if (cascaded) {
        assert(mCascadeCount > 0);
        // Bits 8..11 select the level for each draw. See rc_common.glsl.
        samplingFlags = kRadianceCascades | (mProbeSpacing == 8 ? 64u : 0u) | (mBaseDirections == 16 ? 128u : 0u)
            | (uint32_t(mCascadeCount) << 12) | (uint32_t(std::clamp(rc.steps, Rc::kMinSteps, Rc::kMaxSteps)) << 16)
            | (uint32_t(std::clamp(rc.debugView, 0, 4)) << 24);
    } else if (settings.method == ScreenSpaceGiMethod::VisibilitySlices) {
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
        // Smaller budgets do not amortize the motion and history checks.
        // Use the same flag for shader confidence and Frame Graph reads.
        if (rays >= 8u) samplingFlags |= kAdaptiveSteps;
    }
    if (scene.deferredSky > 0.f) samplingFlags |= kSkyVisibility;
    Parameters parameters{scene.projection, {scene.camera[0], scene.camera[1], scene.camera[2]},
        std::clamp(settings.radius, 0.5f, ScreenSpaceGiSettings::kMaxRadius),
        std::clamp(settings.intensity, 0.0f, ScreenSpaceGiSettings::kMaxIntensity), frame,
        (historyValid ? 1u : 0u) | (editorBackdrop ? 2u : 0u) | (settings.DebugOnly() ? 4u : 0u) | samplingFlags};

    if (trace) {
        // RTGI reads the world transform from the scene set. Reuse the free
        // push-constant lanes for cutout table address and trace controls.
        using Limits = RtgiSettings;
        parameters.radius = std::clamp(rt.settings.maxDistance, Limits::kMinDistance, Limits::kMaxDistance);
        parameters.viewAxes[0].w = std::clamp(rt.settings.normalBias, Limits::kMinBias, Limits::kMaxBias);
        // Apply the cache warmup / relighting cap only to the history that
        // actually contains probe radiance.
        const float cacheLimit = std::min(Limits::kMaxHistoryWeight, rt.cacheHistoryLimit);
        parameters.viewAxes[1].w = std::clamp(rt.settings.historyWeight, 0.f,
            rt.settings.Hybrid() ? Limits::kMaxHistoryWeight : cacheLimit);
        parameters.viewAxes[2].w = std::clamp(rt.settings.radianceClamp, Limits::kMinClamp, Limits::kMaxClamp);
        std::memcpy(&parameters.viewAxes[0].x, &rt.cutouts, sizeof(rt.cutouts));
        // The RTGI trace reconstructs positions from the scene descriptor.
        // This unused off-diagonal lane stores all 16 authored caster bits
        // numerically, independent of raster slots and direct-light sampling.
        static_assert(MAX_LIGHTS <= 16);
        parameters.projection[0].y = float(rt.localShadowMask & 0xffffu);
        parameters.viewAxes[0].z = float(rt.rigidCount);
        if (mInputs.guided) {
            const auto& r = rt.settings;
            // In RTGI the trace reconstructs positions with uScene. The filter
            // only needs projection[2..3].zw, leaving two words for the mask
            // of poses changed since the last submission (not the flight slot).
            std::memcpy(&parameters.projection[0].z, &rt.changedPoses, sizeof(rt.changedPoses));
            if (rt.reservoirs)
                std::memcpy(&parameters.projection[1].z, &rt.reservoirs, sizeof(rt.reservoirs));
            if (r.Hybrid()) {
                // Leave projection[2..3].zw intact for guide reconstruction.
                parameters.projection[0].x = float(r.bounceView);
                parameters.projection[2].x = std::clamp(r.secondBounceHistory,0.f,cacheLimit);
                parameters.projection[2].y = float(std::clamp(r.secondBounceBudget,0,100));
                parameters.projection[3].x = std::clamp(r.secondBounceGain,0.f,2.f);
                parameters.projection[3].y = settings.skyIntensity;
            }
            parameters.viewAxes[1].x = std::clamp(r.varianceStrength, 0.f, 1.f);
            parameters.viewAxes[1].y = std::clamp(r.noiseThreshold, Limits::kMinNoise, Limits::kMaxNoise);
            parameters.viewAxes[1].z = std::clamp(r.poseResponse, 0.f, 1.f);
            parameters.viewAxes[2].x = float(std::clamp(r.emitterCandidates, 1, Limits::kMaxCandidates));
            parameters.viewAxes[2].y = float(std::clamp(r.emitterRate, 1, 4));
            parameters.viewAxes[2].z = float(std::clamp(r.stableRate, 1, 4));
        }
    }
    const auto category = trace ? "RTGI" : "Screen-space GI";
    graph.Image(mRadiance[0].image, trace ? "RTGI filtered history A" : "SSGI radiance / confidence",
        mTraceExtent, kFormat, 1, trace != nullptr);
    graph.Image(mRadiance[1].image, trace ? "RTGI filtered history B" : "SSGI filtered radiance",
        mTraceExtent, kFormat, 1, trace != nullptr);
    for (uint32_t i = 0; i < 2; ++i) {
        graph.Image(mHistory[i].signal.image, trace ? (i ? "RTGI history B" : "RTGI history A") :
            (i ? "SSGI history B" : "SSGI history A"), mTraceExtent, kFormat, 1, true);
        graph.Image(mHistory[i].guide.image, trace ? (i ? "RTGI history guide B" : "RTGI history guide A") :
            (i ? "SSGI history guide B" : "SSGI history guide A"), mTraceExtent, kFormat, 1, true);
        if (mInputs.guided) graph.Image(mHistory[i].moments.image, i ? "RTGI moments B" : "RTGI moments A",
            mTraceExtent, kFormat, 1, true);
    }
    const std::array guides{mInputs.depth.image, mInputs.normal.image, mInputs.bright.image};

    int resolveLevel = 0;
    if (cascaded) {
        // The normal transform only uses xyz. Keep the push range within 128 bytes.
        parameters.viewAxes[0].w = std::clamp(rc.thickness, Rc::kMinThickness, Rc::kMaxThickness);
        parameters.viewAxes[1].w = std::clamp(rc.temporalWeight, 0.0f, Rc::kMaxTemporalWeight);
        parameters.viewAxes[2].w = std::clamp(rc.intervalScale, Rc::kMinIntervalScale, Rc::kMaxIntervalScale);
        for (int i = mCascadeCount - 1; i >= 0; --i) {
            const auto& layer = mCascades[i];
            const auto target = View(layer.intervals);
            if (graph) {
                const auto name = "C" + std::to_string(i);
                graph.Image(target.image, "RC intervals " + name, layer.extent, kFormat);
                graph.Pass("RC trace / merge " + name, "Screen-space GI");
                graph.Viewport(layer.extent);
                for (auto guide : guides) graph.Use(guide, Access::Sample);
                graph.Use(mSource.image, Access::Sample);
                if (mInputs.hierarchy && mInputs.hierarchy->View()) mInputs.hierarchy->MarkSampled(graph);
                if (i + 1 < mCascadeCount) graph.Use(mCascades[i + 1].intervals.image, Access::Sample);
                graph.Use(target.image, Access::Color);
            }
            auto level = parameters;
            level.flags |= uint32_t(i) << 8;
            Transition(cmd, target.image, VK_IMAGE_LAYOUT_UNDEFINED, kColor);
            Draw(cmd, mRcTrace.handle, layer.trace, layer.extent, std::array{target}, &level);
            Transition(cmd, target.image, kColor, kSampled);
        }
        if (rc.debugView >= 1 && rc.debugView <= 3)
            resolveLevel = std::clamp(rc.debugCascade, 0, mCascadeCount - 1);
        parameters.flags |= uint32_t(resolveLevel) << 8;
    }
    graph.Pass(trace ? "RTGI trace" : cascaded ? "RC irradiance resolve" : "SSGI ray trace", category);
    graph.Viewport(mTraceExtent);
    if (!mHistoryLayoutsReady) {
        // Trace and resolve share these descriptors. Initialize read-only
        // layouts before tracing even when the shader skips unwritten history.
        for (const auto& history : mHistory)
            for (VkImage image : {VkImage(history.signal.image), VkImage(history.guide.image)})
                Transition(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, kSampled);
        if (mInputs.guided) for (const auto& history : mHistory)
            Transition(cmd, history.moments.image, VK_IMAGE_LAYOUT_UNDEFINED, kSampled);
        if (trace) for (const auto& image : mRadiance)
            Transition(cmd, image.image, VK_IMAGE_LAYOUT_UNDEFINED, kSampled);
        mHistoryLayoutsReady = true;
    }
    for (auto guide : guides) graph.Use(guide, Access::Sample);
    if (cascaded) graph.Use(mCascades[resolveLevel].intervals.image, Access::Sample);
    else if (!trace) graph.Use(mSource.image, Access::Sample);
    if (historyValid && ((samplingFlags & kAdaptiveSteps) != 0u || rt.reservoirs)) {
        graph.Use(mInputs.motion.image, Access::Sample);
        graph.Use(previous.signal.image, Access::Sample);
        graph.Use(previous.guide.image, Access::Sample);
        if (mInputs.guided) graph.Use(previous.moments.image, Access::Sample);
    }
    graph.Use(raw.image, Access::Color);
    if (rt.reservoirs) {
        // The previous write becomes a read and the previous read becomes
        // a write. Both halves alternate by history frame, not flight slot.
        constexpr auto stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        constexpr auto access = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        lut::buffer_barrier(cmd, rt.reservoirBuffer, stage, access, stage, access);
        if (rt.counterReadback) {
            constexpr auto copy = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            lut::buffer_barrier(cmd, rt.reservoirBuffer, copy, VK_ACCESS_2_TRANSFER_READ_BIT, copy,
                VK_ACCESS_2_TRANSFER_WRITE_BIT, 4, rt.counterOffset);
            vkCmdFillBuffer(cmd, rt.reservoirBuffer, rt.counterOffset, 4, 0);
            lut::buffer_barrier(cmd, rt.reservoirBuffer, copy, VK_ACCESS_2_TRANSFER_WRITE_BIT, stage,
                access, 4, rt.counterOffset);
        }
    }
    Transition(cmd, raw.image, trace ? kSampled : VK_IMAGE_LAYOUT_UNDEFINED, kColor);
    if (trace) {
        // A discontinuous light change invalidates paths and skipped work.
        // Retain the denoiser's separate, locally reactive colour history.
        auto traceParameters = parameters;
        if (rt.relight) traceParameters.flags &= ~1u;
        Draw(cmd, rt.pipeline, rt.set, mTraceExtent, std::array{View(raw)}, &traceParameters, sceneSet, rt.layout,
            mInputs.guided ? current.temporal : VK_NULL_HANDLE, rt.cacheSet);
        if (rt.counterReadback) {
            constexpr auto copy = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            constexpr auto frag = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            lut::buffer_barrier(cmd, rt.reservoirBuffer, frag, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                frag | copy, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferCopy region{rt.counterOffset, 0, sizeof(uint32_t)};
            vkCmdCopyBuffer(cmd, rt.reservoirBuffer, rt.counterReadback, 1, &region);
            lut::buffer_barrier(cmd, rt.counterReadback, copy, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        }
    } else Draw(cmd, cascaded ? mRcResolve.handle : mTrace.handle, cascaded ? mCascades[resolveLevel].resolve : current.trace,
        mTraceExtent, std::array{View(raw)}, &parameters);
    Transition(cmd, raw.image, kColor, kSampled);

    graph.Pass(trace ? "RTGI temporal resolve" : "SSGI temporal resolve", category);
    graph.Viewport(mTraceExtent);
    for (auto guide : guides) graph.Use(guide, Access::Sample);
    graph.Use(raw.image, Access::Sample);
    graph.Use(mInputs.motion.image, Access::Sample);
    if (historyValid) {
        graph.Use(previous.signal.image, Access::Sample);
        graph.Use(previous.guide.image, Access::Sample);
        if (mInputs.guided) graph.Use(previous.moments.image, Access::Sample);
    }
    const std::array targets{View(current.signal), View(current.guide), View(current.moments)};
    const auto historyTargets = std::span(targets).first(mInputs.guided ? 3 : 2);
    for (const auto& target : historyTargets) {
        graph.Use(target.image, Access::Color);
        Transition(cmd, target.image, kSampled, kColor);
    }
    Draw(cmd, mInputs.guided ? mGuidedTemporal.handle : mTemporal.handle, current.temporal, mTraceExtent, historyTargets, &parameters);
    for (const auto& target : historyTargets) Transition(cmd, target.image, kColor, kSampled);

    if (trace) {
        // A perspective jitter of j pixels subtracts 2*j/extent from projection[2].xy.
        // Use that delta for motion classification only. Reprojection still uses the
        // original jittered vectors. These two lanes are free during spatial filtering.
        const glm::vec2 offset(scene.projection[2]);
        const auto jitter = (offset - mLastProjectionOffset) * 0.5f * glm::vec2(mExtent.width, mExtent.height);
        mLastProjectionOffset = offset;
        parameters.projection[1].x = jitter.x;
        parameters.projection[1].y = jitter.y;

        graph.Pass("RTGI horizontal filter", category);
        graph.Viewport(mTraceExtent);
        for (const auto& target : historyTargets) graph.Use(target.image, Access::Sample);
        graph.Use(previous.signal.image, Access::Color);
        Transition(cmd, previous.signal.image, kSampled, kColor);
        auto horizontal = parameters;
        horizontal.flags |= 128u;
        Draw(cmd, mSpatial.handle, current.spatial, mTraceExtent, std::array{View(previous.signal)}, &horizontal);
        Transition(cmd, previous.signal.image, kColor, kSampled);
    }
    graph.Pass(trace ? "RTGI spatial filter" : "SSGI spatial filter", category);
    graph.Viewport(mTraceExtent);
    graph.Use(trace ? VkImage(previous.signal.image) : VkImage(current.signal.image), Access::Sample);
    graph.Use(current.guide.image, Access::Sample);
    if (trace && historyValid) {
        graph.Use(mRadiance[1 - write].image, Access::Sample);
        graph.Use(previous.guide.image, Access::Sample);
        graph.Use(mInputs.depth.image, Access::Sample);
        graph.Use(mInputs.motion.image, Access::Sample);
    }
    if (mInputs.guided) graph.Use(current.moments.image, Access::Sample);
    else if (trace) graph.Use(current.signal.image, Access::Sample);
    graph.Use(filtered.image, Access::Color);
    Transition(cmd, filtered.image, trace ? kSampled : VK_IMAGE_LAYOUT_UNDEFINED, kColor);
    Draw(cmd, mSpatial.handle, trace ? current.trace : current.spatial, mTraceExtent, std::array{View(filtered)}, &parameters);
    Transition(cmd, filtered.image, kColor, kSampled);

    // The previous signal's last reader was the vertical pass. Reuse it
    // without feeding any higher-order energy into first-bounce history.
    const bool combine = mInputs.hybrid && (!rt.settings.Inspecting() || rt.settings.BounceInspecting());
    if (combine) {
        graph.Pass("RTGI second bounce resolve", category);
        graph.Viewport(mTraceExtent);
        graph.Use(filtered.image, Access::Sample);
        graph.Use(current.guide.image, Access::Sample);
        graph.Use(previous.signal.image, Access::Color);
        Transition(cmd, previous.signal.image, kSampled, kColor);
        Draw(cmd, mBounceResolve.handle, current.composite, mTraceExtent, std::array{View(previous.signal)}, &parameters, sceneSet);
        Transition(cmd, previous.signal.image, kColor, kSampled);
        if (rt.settings.BounceInspecting()) parameters.flags |= (rt.settings.bounceView >= RtgiBounceView::Budget ? 4u : 1u) << 21;
    }
    graph.Pass(trace ? "RTGI HDR composition" : "SSGI upsample / HDR composition", category);
    graph.Viewport(mExtent);
    for (auto guide : guides) graph.Use(guide, Access::Sample);
    for (VkImage image : {VkImage(combine ? previous.signal.image : filtered.image), VkImage(current.guide.image),
        mInputs.albedo.image, mInputs.emissiveMetallic.image, mInputs.color.image, mInputs.ssao.image,
        mInputs.material.image})
        graph.Use(image, Access::Sample);
    graph.Use(output.image, Access::Color);
    // The composite no longer needs cascade intervals or the sequence index.
    if (trace) {
        parameters.projection = scene.projection;
        // Composite-only lanes. A zero tolerance selects the legacy bilateral resolve.
        const auto& r = rt.settings;
        parameters.viewAxes[2].x = r.halfResolution && r.geometryUpsampling
            ? std::clamp(r.planeTolerance, RtgiSettings::kMinPlaneTolerance, RtgiSettings::kMaxPlaneTolerance) : 0.f;
        parameters.viewAxes[2].y = std::clamp(r.upsampleNormalThreshold,
            RtgiSettings::kMinUpsampleNormal, RtgiSettings::kMaxUpsampleNormal);
    }
    parameters.viewAxes[0].w = std::clamp(settings.skyIntensity, 0.f, ScreenSpaceGiSettings::kMaxIntensity);
    // The composite no longer needs the RC temporal weight or camera translation.
    parameters.viewAxes[1].w = settings.unifiedLighting ? 1.f : 0.f;
    // Only magnify the final diagnostic. Keep the probe atlas, RTGI
    // history, clamp, normal exposure and fallback at their authored gains.
    if (rt.cacheSet && rt.settings.cacheOnly && !rt.settings.Hybrid())
        parameters.strength *= std::exp2(float(std::clamp(rt.settings.cachePreviewEv, 0, RtgiSettings::kMaxCachePreviewEv)));
    parameters.frame = settings.DebugView();
    Draw(cmd, mComposite.handle, combine ? current.hybridComposite : current.composite, mExtent, std::array{output}, &parameters, sceneSet);
}
}

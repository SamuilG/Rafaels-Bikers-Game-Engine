#include "Bloom.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../../UserState/RenderSettings.hpp"
#include "../FrameGraphCapture.hpp"
#include <algorithm>
#include <cassert>
#include <span>
#include <string>

namespace {
constexpr auto kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkImageSubresourceRange kColorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
struct PrefilterParameters {
    float threshold;
    float softKnee;
    float clamp;
    uint32_t flags;
};
static_assert(sizeof(PrefilterParameters) == 16);
struct TemporalParameters {
    glm::vec2 currentJitterPixels;
    glm::vec2 previousJitterPixels;
    float nearPlane;
    float farPlane;
    uint32_t historyValid;
    float bloomThreshold;
};
static_assert(sizeof(TemporalParameters) == 32);
constexpr uint32_t kEditorBackdrop = 1;
constexpr uint32_t kApplyScreenEffects = 2;

void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("{} failed ({})", what, int(result));
}

VkExtent2D HalfExtent(VkExtent2D extent) {
    return {(extent.width + 1) / 2, (extent.height + 1) / 2};
}

void CreateLayout(const lut::VulkanWindow& window, uint32_t bindingCount, uint32_t parameterBytes,
    lut::DescriptorSetLayout& setLayout, lut::PipelineLayout& layout) {
    std::array<VkDescriptorSetLayoutBinding, 5> bindings{};
    assert(bindingCount <= bindings.size());
    for (uint32_t i = 0; i < bindingCount; ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = bindingCount;
    setInfo.pBindings = bindings.data();
    VkDescriptorSetLayout descriptorLayout{};
    Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &descriptorLayout), "Bloom descriptor layout");
    setLayout = lut::DescriptorSetLayout(window.device, descriptorLayout);

    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, parameterBytes};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pSetLayouts = &descriptorLayout;
    layoutInfo.pPushConstantRanges = &push;
    VkPipelineLayout pipelineLayout{};
    Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &pipelineLayout), "Bloom pipeline layout");
    layout = lut::PipelineLayout(window.device, pipelineLayout);
}

VkImageMemoryBarrier2 ImageBarrier(VkImage image, VkPipelineStageFlags2 sourceStage, VkAccessFlags2 sourceAccess,
    VkImageLayout before, VkPipelineStageFlags2 targetStage, VkAccessFlags2 targetAccess, VkImageLayout after) {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = sourceStage;
    barrier.srcAccessMask = sourceAccess;
    barrier.dstStageMask = targetStage;
    barrier.dstAccessMask = targetAccess;
    barrier.oldLayout = before;
    barrier.newLayout = after;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = kColorRange;
    return barrier;
}

void Sync(VkCommandBuffer cmd, std::span<const VkImageMemoryBarrier2> barriers) {
    // Resampling crosses pixel boundaries, so this dependency covers entire images.
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = uint32_t(barriers.size());
    dependency.pImageMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(cmd, &dependency);
}

void Draw(VkCommandBuffer cmd, VkPipelineLayout layout, VkPipeline pipeline, VkDescriptorSet set,
    const lut::ImageWithView& target, VkExtent2D extent, const void* parameters = nullptr, uint32_t parameterBytes = 0) {
    // Each draw overwrites its target. Wait for any fragment sampling from prior frames before discarding it.
    const auto toColor = ImageBarrier(target.image, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Sync(cmd, {&toColor, 1});

    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = target.view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const VkRect2D scissor{{}, extent};
    vkCmdBeginRendering(cmd, &rendering);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
    if (parameterBytes)
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, parameterBytes, parameters);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);

    const auto toSample = ImageBarrier(target.image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Sync(cmd, {&toSample, 1});
}
}

namespace engine {
void Bloom::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator, VkExtent2D sourceExtent,
    const ImageAndView& hdr, const ImageAndView& metadata, const ImageAndView& ssr, const ImageAndView& ssao,
    ImageAndView temporalDepth, ImageAndView temporalMotion) {
    assert(sourceExtent.width && sourceExtent.height);
    if (!mLayout.handle) {
        CreateLayout(window, 4, sizeof(PrefilterParameters), mSetLayout, mLayout);
        mPrefilter = CreateFullscreenEffectPipeline(window, mLayout.handle, "Assets/Shaders/spirv/bloom_prefilter.frag.spv", kFormat);
        mDownsample = CreateFullscreenEffectPipeline(window, mLayout.handle, "Assets/Shaders/spirv/bloom_downsample.frag.spv", kFormat);
        mUpsample = CreateFullscreenEffectPipeline(window, mLayout.handle, "Assets/Shaders/spirv/bloom_upsample.frag.spv", kFormat);
        mSampler = create_post_proc_sampler(window);
    }

    mPool = {};
    mLevels = {};
    mHistory = {};
    mTemporalDepth = temporalDepth;
    mTemporalMotion = temporalMotion;
    mTemporalLayoutsReady = false;
    mNextHistory = 0;
    ResetHistory();
    mInputs = {hdr, metadata, ssr, ssao};
    mLevelCount = 0;
    VkExtent2D extent = HalfExtent(sourceExtent);
    while (mLevelCount < kMaxLevels) {
        auto& level = mLevels[mLevelCount++];
        level.extent = extent;
        level.down = create_offscreen_buffer(window, allocator, extent);
        if (extent.width == 1 && extent.height == 1) break;
        extent = HalfExtent(extent);
    }

    // The last upsample provides a stable composite view for both history slots.
    const bool temporalEnabled = mLevelCount > 1 && mTemporalDepth.view && mTemporalMotion.view;
    if (temporalEnabled && !mTemporalResolve.handle) {
        CreateLayout(window, 5, sizeof(TemporalParameters), mTemporalSetLayout, mTemporalLayout);
        mTemporalResolve = CreateFullscreenEffectPipeline(window, mTemporalLayout.handle,
            "Assets/Shaders/spirv/bloom_temporal.frag.spv", kFormat);
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler{};
        Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "Bloom history sampler");
        mTemporalSampler = lut::Sampler(window.device, sampler);
    }
    const uint32_t standardSetCount = uint32_t(2 * mLevelCount - 1);
    const uint32_t temporalSetCount = temporalEnabled ? uint32_t(3 * mHistory.size()) : 0;
    const uint32_t temporalExtraBindings = temporalEnabled ? uint32_t(mHistory.size()) : 0;
    const uint32_t setCount = standardSetCount + temporalSetCount;
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * setCount + temporalExtraBindings};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = setCount;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    VkDescriptorPool pool{};
    Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "Bloom descriptor pool");
    mPool = lut::DescriptorPool(window.device, pool);

    const auto buildSet = [&](std::span<const VkImageView> views, bool temporal = false) {
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = pool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = temporal ? &mTemporalSetLayout.handle : &mSetLayout.handle;
        VkDescriptorSet set{};
        Check(vkAllocateDescriptorSets(window.device, &allocate, &set), "Bloom descriptor set");
        std::array<VkDescriptorImageInfo, 5> images{};
        std::array<VkWriteDescriptorSet, 5> writes{};
        for (uint32_t i = 0; i < views.size(); ++i) {
            const auto sampler = temporal && i >= 2 ? mTemporalSampler.handle : mSampler.handle;
            images[i] = {sampler, views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &images[i];
        }
        vkUpdateDescriptorSets(window.device, uint32_t(views.size()), writes.data(), 0, nullptr);
        return set;
    };

    const VkImageView inputViews[]{hdr.view, metadata.view, ssr.view, ssao.view};
    mLevels[0].downSet = buildSet(inputViews);
    for (std::size_t i = 1; i < mLevelCount; ++i) {
        const VkImageView input = mLevels[i - 1].down.view;
        mLevels[i].downSet = buildSet({&input, 1});
    }
    for (std::size_t i = mLevelCount - 1; i > 0; --i) {
        auto& level = mLevels[i - 1];
        const auto& coarse = mLevels[i];
        level.up = create_offscreen_buffer(window, allocator, level.extent);
        const VkImageView inputs[]{level.down.view, coarse.up.view ? coarse.up.view : coarse.down.view};
        level.upSet = buildSet(inputs);
    }
    if (temporalEnabled) {
        const auto& first = mLevels[0];
        const auto& coarse = mLevels[1];
        for (auto& history : mHistory)
            history.target = create_offscreen_buffer(window, allocator, first.extent);
        for (std::size_t i = 0; i < mHistory.size(); ++i) {
            auto& history = mHistory[i];
            const VkImageView resolveInputs[]{first.down.view, mHistory[1 - i].target.view,
                mTemporalDepth.view, mTemporalMotion.view, metadata.view};
            history.resolveSet = buildSet(resolveInputs, true);
            history.downSet = buildSet({&history.target.view, 1});
            const VkImageView upInputs[]{history.target.view, coarse.up.view ? coarse.up.view : coarse.down.view};
            history.upSet = buildSet(upInputs);
        }
    }
}

ImageAndView Bloom::Output() const {
    const auto& first = mLevels[0];
    const auto& output = mLevelCount > 1 ? first.up : first.down;
    return {output.image, output.view};
}

void Bloom::Record(VkCommandBuffer cmd, const BloomSettings& settings, bool editorBackdrop, bool applyScreenEffects,
    FrameGraph* frameGraph, const BloomTemporalFrame* temporal) {
    assert(mLevelCount > 0);
    FrameGraphCapture graph(frameGraph);
    using Access = FrameGraph::Access;
    if (graph) {
        for (std::size_t i = 0; i < mLevelCount; ++i) {
            const auto& level = mLevels[i];
            const auto number = std::to_string(i + 1);
            graph.Image(level.down.image, "Bloom downsample level " + number, level.extent, kFormat);
            if (level.up.image)
                graph.Image(level.up.image, "Bloom upsample level " + number, level.extent, kFormat);
        }
    }

    const PrefilterParameters prefilter{std::max(0.0f, settings.threshold), std::clamp(settings.softKnee, 0.0f, 1.0f),
        std::clamp(settings.clamp, 0.0f, 65504.0f), (editorBackdrop ? kEditorBackdrop : 0) |
        (applyScreenEffects ? kApplyScreenEffects : 0)};
    auto& first = mLevels[0];
    graph.Pass("Bloom prefilter", "Post process");
    std::array<VkImageMemoryBarrier2, 4> inputs{};
    const std::size_t inputCount = applyScreenEffects ? mInputs.size() : 2;
    for (std::size_t i = 0; i < inputCount; ++i) {
        const auto image = mInputs[i].image;
        graph.Use(image, Access::Sample);
        inputs[i] = ImageBarrier(image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    Sync(cmd, {inputs.data(), inputCount});
    graph.Use(first.down.image, Access::Color);
    Draw(cmd, mLayout.handle, mPrefilter.handle, first.downSet, first.down, first.extent, &prefilter, sizeof(prefilter));

    const History* history = nullptr;
    if (temporal && mHistory[0].target.image)
        history = &RecordTemporal(cmd, *temporal, prefilter.threshold, graph);
    else
        ResetHistory();

    for (std::size_t i = 1; i < mLevelCount; ++i) {
        const auto& level = mLevels[i];
        const bool firstReduction = history && i == 1;
        if (graph) graph.Pass("Bloom downsample " + std::to_string(i + 1), "Post process");
        graph.Use(firstReduction ? history->target.image : mLevels[i - 1].down.image, Access::Sample);
        graph.Use(level.down.image, Access::Color);
        Draw(cmd, mLayout.handle, mDownsample.handle, firstReduction ? history->downSet : level.downSet, level.down, level.extent);
    }

    const float spread = std::clamp(settings.spread, 0.0f, 1.0f);
    for (std::size_t i = mLevelCount - 1; i > 0; --i) {
        const auto& level = mLevels[i - 1];
        const auto& coarse = mLevels[i];
        const bool finalExpansion = history && i == 1;
        if (graph) graph.Pass("Bloom upsample " + std::to_string(i), "Post process");
        graph.Use(finalExpansion ? history->target.image : level.down.image, Access::Sample);
        graph.Use(coarse.up.image ? coarse.up.image : coarse.down.image, Access::Sample);
        graph.Use(level.up.image, Access::Color);
        Draw(cmd, mLayout.handle, mUpsample.handle, finalExpansion ? history->upSet : level.upSet,
            level.up, level.extent, &spread, sizeof(spread));
    }
}

const Bloom::History& Bloom::RecordTemporal(VkCommandBuffer cmd, const BloomTemporalFrame& temporal,
    float bloomThreshold, FrameGraphCapture& graph) {
    using Access = FrameGraph::Access;
    constexpr const char* historyNames[]{"Bloom temporal history A", "Bloom temporal history B"};
    const auto& first = mLevels[0];
    const auto& current = mHistory[mNextHistory];
    const auto& previous = mHistory[1 - mNextHistory];
    const bool historyValid = mHistoryValid && temporal.historyValid;
    if (!mTemporalLayoutsReady) {
        std::array<VkImageMemoryBarrier2, 2> layouts{};
        for (std::size_t i = 0; i < layouts.size(); ++i)
            layouts[i] = ImageBarrier(mHistory[i].target.image, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        // Descriptor layout validity also applies when the shader skips the first history read.
        Sync(cmd, layouts);
        mTemporalLayoutsReady = true;
    }
    graph.Image(current.target.image, historyNames[mNextHistory], first.extent, kFormat);
    if (historyValid)
        graph.Image(previous.target.image, historyNames[1 - mNextHistory], first.extent, kFormat, 1, true);
    graph.Pass("DLAA Bloom temporal resolve", "Post process");
    graph.Viewport(first.extent);
    graph.Use(first.down.image, Access::Sample);
    graph.Use(mTemporalDepth.image, Access::Sample);
    graph.Use(mTemporalMotion.image, Access::Sample);
    graph.Use(mInputs[1].image, Access::Sample);
    if (historyValid) graph.Use(previous.target.image, Access::Sample);
    graph.Use(current.target.image, Access::Color);
    const TemporalParameters parameters{temporal.jitterPixels, mPreviousJitter, temporal.nearPlane,
        temporal.farPlane, historyValid ? 1u : 0u, bloomThreshold};
    Draw(cmd, mTemporalLayout.handle, mTemporalResolve.handle, current.resolveSet,
        current.target, first.extent, &parameters, sizeof(parameters));

    mPreviousJitter = temporal.jitterPixels;
    mNextHistory = 1 - mNextHistory;
    mHistoryValid = true;
    return current;
}

void Bloom::ResetHistory() {
    mHistoryValid = false;
}

void Bloom::Shutdown() {
    mPool = {};
    mLevels = {};
    mHistory = {};
    mLevelCount = 0;
    mInputs = {};
    mTemporalDepth = mTemporalMotion = {};
    mTemporalLayoutsReady = false;
    mNextHistory = 0;
    ResetHistory();
    mPrefilter = {};
    mDownsample = {};
    mUpsample = {};
    mTemporalResolve = {};
    mLayout = {};
    mTemporalLayout = {};
    mSetLayout = {};
    mTemporalSetLayout = {};
    mSampler = {};
    mTemporalSampler = {};
}
}

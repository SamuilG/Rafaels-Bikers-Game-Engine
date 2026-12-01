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
constexpr uint32_t kEditorBackdrop = 1;
constexpr uint32_t kApplyScreenEffects = 2;

void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("{} failed ({})", what, int(result));
}

VkExtent2D HalfExtent(VkExtent2D extent) {
    return {(extent.width + 1) / 2, (extent.height + 1) / 2};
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
void Bloom::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator, VkExtent2D resolvedExtent,
    const ImageAndView& hdr, const ImageAndView& metadata, const ImageAndView& ssr, const ImageAndView& ssao) {
    assert(resolvedExtent.width && resolvedExtent.height);
    if (!mLayout.handle) {
        std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = uint32_t(bindings.size());
        setInfo.pBindings = bindings.data();
        VkDescriptorSetLayout setLayout{};
        Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &setLayout), "Bloom descriptor layout");
        mSetLayout = lut::DescriptorSetLayout(window.device, setLayout);

        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PrefilterParameters)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "Bloom pipeline layout");
        mLayout = lut::PipelineLayout(window.device, layout);
        mPrefilter = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/bloom_prefilter.frag.spv", kFormat);
        mDownsample = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/bloom_downsample.frag.spv", kFormat);
        mUpsample = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/bloom_upsample.frag.spv", kFormat);

        mSampler = create_post_proc_sampler(window);
    }

    mPool = {};
    mLevels = {};
    mInputs = {hdr, metadata, ssr, ssao};
    mLevelCount = 0;
    VkExtent2D extent = HalfExtent(resolvedExtent);
    while (mLevelCount < kMaxLevels) {
        auto& level = mLevels[mLevelCount++];
        level.extent = extent;
        level.down = create_offscreen_buffer(window, allocator, extent);
        if (extent.width == 1 && extent.height == 1) break;
        extent = HalfExtent(extent);
    }

    const uint32_t setCount = uint32_t(2 * mLevelCount - 1);
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * setCount};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = setCount;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    VkDescriptorPool pool{};
    Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "Bloom descriptor pool");
    mPool = lut::DescriptorPool(window.device, pool);

    const auto buildSet = [&](std::span<const VkImageView> views) {
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = pool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &mSetLayout.handle;
        VkDescriptorSet set{};
        Check(vkAllocateDescriptorSets(window.device, &allocate, &set), "Bloom descriptor set");
        std::array<VkDescriptorImageInfo, 4> images{};
        std::array<VkWriteDescriptorSet, 4> writes{};
        for (uint32_t i = 0; i < views.size(); ++i) {
            images[i] = {mSampler.handle, views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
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
}

ImageAndView Bloom::Output() const {
    const auto& first = mLevels[0];
    const auto& output = mLevelCount > 1 ? first.up : first.down;
    return {output.image, output.view};
}

void Bloom::Record(VkCommandBuffer cmd, const BloomSettings& settings, bool editorBackdrop, bool applyScreenEffects,
    FrameGraph* frameGraph) {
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

    for (std::size_t i = 1; i < mLevelCount; ++i) {
        const auto& level = mLevels[i];
        if (graph) graph.Pass("Bloom downsample " + std::to_string(i + 1), "Post process");
        graph.Use(mLevels[i - 1].down.image, Access::Sample);
        graph.Use(level.down.image, Access::Color);
        Draw(cmd, mLayout.handle, mDownsample.handle, level.downSet, level.down, level.extent);
    }

    const float spread = std::clamp(settings.spread, 0.0f, 1.0f);
    for (std::size_t i = mLevelCount - 1; i > 0; --i) {
        const auto& level = mLevels[i - 1];
        const auto& coarse = mLevels[i];
        if (graph) graph.Pass("Bloom upsample " + std::to_string(i), "Post process");
        graph.Use(level.down.image, Access::Sample);
        graph.Use(coarse.up.image ? coarse.up.image : coarse.down.image, Access::Sample);
        graph.Use(level.up.image, Access::Color);
        Draw(cmd, mLayout.handle, mUpsample.handle, level.upSet, level.up, level.extent, &spread, sizeof(spread));
    }
}

void Bloom::Shutdown() {
    mPool = {};
    mLevels = {};
    mLevelCount = 0;
    mInputs = {};
    mPrefilter = {};
    mDownsample = {};
    mUpsample = {};
    mLayout = {};
    mSetLayout = {};
    mSampler = {};
}
}

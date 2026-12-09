#include "SceneScanSmoothing.hpp"

#include "FullscreenEffectPipeline.hpp"
#include "ScanPointCloudDraw.hpp"
#include "setup.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/synch.hpp"
#include "../FrameGraphCapture.hpp"
#include <cassert>
#include <span>

namespace {

constexpr auto kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto kHistoryDepthFormat = VK_FORMAT_R16_SFLOAT;
constexpr auto kColorStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
constexpr auto kColorWrite = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
constexpr auto kColorReadWrite = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | kColorWrite;
constexpr auto kFragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto kSampleRead = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
constexpr auto kColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr auto kSampledLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto kDepthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
constexpr VkImageSubresourceRange kColorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
constexpr VkImageSubresourceRange kDepthRange{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
constexpr uint32_t kBindings = 9;

struct Parameters {
    glm::vec2 depthMapping;
    uint32_t srgbOutput;
    uint32_t backdrop;
    glm::mat4 previousClipFromCurrentClip;
    uint32_t historyValid;
};
static_assert(offsetof(Parameters, previousClipFromCurrentClip) == 16);
static_assert(offsetof(Parameters, historyValid) == 80);
static_assert(sizeof(Parameters) == 84);

void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw labut2::Error("Gaussian scan smoothing: {} failed ({})", operation, int(result));
}

void BeginTarget(VkCommandBuffer cmd, VkExtent2D extent, std::span<const VkRenderingAttachmentInfo> colors,
    const VkRenderingAttachmentInfo* depth = nullptr) {
    const VkRect2D scissor{{0, 0}, extent};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = scissor;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = uint32_t(colors.size());
    rendering.pColorAttachments = colors.data();
    rendering.pDepthAttachment = depth;
    vkCmdBeginRendering(cmd, &rendering);
    const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

VkRenderingAttachmentInfo ColorAttachment(VkImageView view, VkAttachmentLoadOp load) {
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = view;
    attachment.imageLayout = kColorLayout;
    attachment.loadOp = load;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    return attachment;
}

void ImageBarrier(VkCommandBuffer cmd, VkImage image, VkPipelineStageFlags2 srcStage,
    VkAccessFlags2 srcAccess, VkImageLayout oldLayout, VkPipelineStageFlags2 dstStage,
    VkAccessFlags2 dstAccess, VkImageLayout newLayout, VkImageSubresourceRange range) {
    VkImageMemoryBarrier2 imageBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    imageBarrier.srcStageMask = srcStage;
    imageBarrier.srcAccessMask = srcAccess;
    imageBarrier.dstStageMask = dstStage;
    imageBarrier.dstAccessMask = dstAccess;
    imageBarrier.oldLayout = oldLayout;
    imageBarrier.newLayout = newLayout;
    imageBarrier.srcQueueFamilyIndex = imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageBarrier.image = image;
    imageBarrier.subresourceRange = range;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    // Neighbor taps and reprojected history can cross framebuffer regions.
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &imageBarrier;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

void BeginWrite(VkCommandBuffer cmd, VkImage image) {
    // Contents are overwritten, but earlier frames can still be sampling them.
    ImageBarrier(cmd, image, kFragment | kColorStage, kSampleRead | kColorWrite, VK_IMAGE_LAYOUT_UNDEFINED,
        kColorStage, kColorReadWrite, kColorLayout, kColorRange);
}

void EndWrite(VkCommandBuffer cmd, VkImage image) {
    ImageBarrier(cmd, image, kColorStage, kColorWrite, kColorLayout,
        kFragment, kSampleRead, kSampledLayout, kColorRange);
}

} // namespace

namespace engine {

bool SceneScanSmoothing::NeedsConfigure(VkExtent2D extent, VkFormat format) const {
    return mSets.empty() || mExtent.width != extent.width || mExtent.height != extent.height || mFormat != format;
}

void SceneScanSmoothing::Configure(const labut2::VulkanWindow& window, const labut2::Allocator& allocator,
    VkExtent2D extent, VkFormat format, std::size_t frameSlots) {
    if (!NeedsConfigure(extent, format) && mSets.size() == frameSlots) return;
    assert(extent.width && extent.height && frameSlots);
    Shutdown();

    std::array<VkDescriptorSetLayoutBinding, kBindings> bindings{};
    for (uint32_t i = 0; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = uint32_t(bindings.size());
    setInfo.pBindings = bindings.data();
    VkDescriptorSetLayout setLayout{};
    Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &setLayout), "descriptor layout");
    mSetLayout = labut2::DescriptorSetLayout(window.device, setLayout);

    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Parameters)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &push;
    VkPipelineLayout layout{};
    Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "pipeline layout");
    mLayout = labut2::PipelineLayout(window.device, layout);

    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler{};
    Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "sampler");
    mSampler = labut2::Sampler(window.device, sampler);

    constexpr auto rgb = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    constexpr auto rgba = rgb | VK_COLOR_COMPONENT_A_BIT;
    mFilter = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/scan_gaussian_filter.frag.spv",
        kFormat, rgba, 2);
    mClosure = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/scan_gaussian_closure.frag.spv",
        kFormat, rgba, 2, VK_FORMAT_UNDEFINED, nullptr, kHistoryDepthFormat);
    VkPipelineColorBlendAttachmentState premultiplied{};
    premultiplied.blendEnable = VK_TRUE;
    premultiplied.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    premultiplied.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    premultiplied.colorBlendOp = VK_BLEND_OP_ADD;
    premultiplied.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    premultiplied.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    premultiplied.alphaBlendOp = VK_BLEND_OP_ADD;
    mResolve = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/scan_gaussian_resolve.frag.spv",
        format, rgb, 1, VK_FORMAT_UNDEFINED, &premultiplied);

    const VkExtent2D halfExtent{(extent.width + 1) / 2, (extent.height + 1) / 2};
    for (auto& image : mFull) image = create_offscreen_buffer(window, allocator, extent, 0, kFormat);
    for (auto& image : mHalf) image = create_offscreen_buffer(window, allocator, halfExtent, 0, kFormat);
    for (auto& history : mHistory) {
        history.color = create_offscreen_buffer(window, allocator, extent, 0, kFormat);
        history.depth = create_offscreen_buffer(window, allocator, extent, 0, kHistoryDepthFormat);
    }
    const auto setCount = uint32_t(2 * frameSlots);
    mPool = labut2::create_descriptor_pool(window, kBindings * setCount, setCount);
    mSets.reserve(frameSlots);
    for (std::size_t i = 0; i < frameSlots; ++i) {
        mSets.push_back({labut2::alloc_desc_set(window, mPool.handle, setLayout),
            labut2::alloc_desc_set(window, mPool.handle, setLayout)});
    }

    mDevice = window.device;
    mExtent = extent;
    mHalfExtent = halfExtent;
    mFormat = format;
}

void SceneScanSmoothing::Shutdown() {
    mSets.clear();
    mPool = {};
    mResolve = {};
    mClosure = {};
    mFilter = {};
    mLayout = {};
    mSetLayout = {};
    mSampler = {};
    mHistory = {};
    mHalf = {};
    mFull = {};
    mDevice = VK_NULL_HANDLE;
    mExtent = {};
    mHalfExtent = {};
    mFormat = VK_FORMAT_UNDEFINED;
    mHistoryIndex = 0;
    InvalidateHistory();
}

void SceneScanSmoothing::Record(VkCommandBuffer cmd, FrameGraph* frameGraph, std::size_t frameSlot,
    const ScanPointCloudDraw& draw, VkBuffer points, uint32_t count, const glm::mat4& clipFromWorld,
    bool restricted, float minRadiusPixels, const ImageAndView& depth, const ImageAndView& output,
    glm::vec2 depthMapping, bool srgbOutput,
    const ImageAndView& rasterColor, const ImageAndView& rasterDepth, uint64_t captureRevision) {
    if (!points || !count) {
        InvalidateHistory();
        return;
    }
    assert(frameSlot < mSets.size());
    const auto& sets = mSets.at(frameSlot);
    const bool historyValid = mHistoryValid && mLastCaptureRevision == captureRevision && mLastRestricted == restricted;
    const std::size_t currentIndex = 1 - mHistoryIndex;
    const auto& current = mHistory[currentIndex];
    const auto& previous = mHistory[mHistoryIndex];
    VkDescriptorImageInfo samples[kBindings]{
        {mSampler.handle, mFull[0].view, kSampledLayout},
        {mSampler.handle, mFull[1].view, kSampledLayout},
        {mSampler.handle, mHalf[0].view, kSampledLayout},
        {mSampler.handle, mHalf[1].view, kSampledLayout},
        {mSampler.handle, depth.view, kDepthLayout},
        {mSampler.handle, rasterColor.view, kSampledLayout},
        {mSampler.handle, rasterDepth.view, kDepthLayout}
    };
    const auto updateSet = [&](VkDescriptorSet set, VkImageView closure, VkImageView axialDepth) {
        samples[7] = {mSampler.handle, closure, kSampledLayout};
        samples[8] = {mSampler.handle, axialDepth, kSampledLayout};
        VkWriteDescriptorSet writes[kBindings]{};
        for (uint32_t i = 0; i < kBindings; ++i) {
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &samples[i], nullptr, nullptr};
        }
        vkUpdateDescriptorSets(mDevice, kBindings, writes, 0, nullptr);
    };
    updateSet(sets.current, current.color.view, current.depth.view);
    // On the first frame use readable stand-ins. The closure shader skips history reads then.
    updateSet(sets.previous, historyValid ? previous.color.view : mFull[0].view,
        historyValid ? previous.depth.view : mFull[1].view);

    FrameGraphCapture graph(frameGraph);
    using Access = FrameGraphCapture::Access;
    graph.Image(mFull[0].image, "Gaussian color accumulation", mExtent, kFormat);
    graph.Image(mFull[1].image, "Gaussian depth and coverage guide", mExtent, kFormat);
    graph.Image(mHalf[0].image, "Gaussian filtered color", mHalfExtent, kFormat);
    graph.Image(mHalf[1].image, "Gaussian filtered guide", mHalfExtent, kFormat);
    graph.Image(current.color.image, "Gaussian stabilized fill", mExtent, kFormat);
    graph.Image(current.depth.image, "Gaussian stabilized fill depth", mExtent, kHistoryDepthFormat);
    if (historyValid) {
        graph.Image(previous.color.image, "Gaussian fill history", mExtent, kFormat, 1, true);
        graph.Image(previous.depth.image, "Gaussian fill depth history", mExtent, kHistoryDepthFormat, 1, true);
    }
    graph.Image(depth.image, "Scanner occlusion depth", mExtent, cfg::kDepthFormat, 1, true);
    graph.Image(rasterColor.image, "Scanner raster detail color", mExtent, kFormat, 1, true);
    graph.Image(rasterDepth.image, "Scanner raster detail depth", mExtent, cfg::kDepthFormat, 1, true);
    graph.Image(output.image, "Scanner destination", mExtent, mFormat, 1, true);
    graph.Pass("Gaussian scan accumulation", "Scene scanner");
    graph.Viewport(mExtent);
    graph.Use(depth.image, Access::DepthRead);
    for (const auto& image : mFull) {
        graph.Use(image.image, Access::Color);
        BeginWrite(cmd, image.image);
    }

    constexpr auto depthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    ImageBarrier(cmd, depth.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
        kDepthLayout, depthStages | kFragment, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | kSampleRead, kDepthLayout, kDepthRange);
    VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depthAttachment.imageView = depth.view;
    depthAttachment.imageLayout = kDepthLayout;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
    std::array fullAttachments{
        ColorAttachment(mFull[0].view, VK_ATTACHMENT_LOAD_OP_CLEAR),
        ColorAttachment(mFull[1].view, VK_ATTACHMENT_LOAD_OP_CLEAR)
    };
    fullAttachments[1].clearValue.color = {{65504.0f, 0.0f, 1.0f, 1.0f}};
    BeginTarget(cmd, mExtent, fullAttachments, &depthAttachment);
    draw.DrawGaussianAccumulation(cmd, points, count, clipFromWorld, mExtent, restricted, minRadiusPixels);
    vkCmdEndRendering(cmd);
    for (const auto& image : mFull) EndWrite(cmd, image.image);

    const Parameters parameters{depthMapping, uint32_t(srgbOutput), uint32_t(!restricted),
        historyValid ? mPreviousClipFromWorld * glm::inverse(clipFromWorld) : glm::mat4(1.0f), uint32_t(historyValid)};
    const auto drawFullscreen = [&](VkPipeline pipeline, VkDescriptorSet set) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mLayout.handle, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, mLayout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(parameters), &parameters);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    };

    graph.Pass("Gaussian scan filter (half resolution)", "Scene scanner");
    graph.Viewport(mHalfExtent);
    for (const auto& image : mFull) graph.Use(image.image, Access::Sample);
    for (const auto& image : mHalf) {
        graph.Use(image.image, Access::Color);
        BeginWrite(cmd, image.image);
    }
    const std::array halfAttachments{
        ColorAttachment(mHalf[0].view, VK_ATTACHMENT_LOAD_OP_DONT_CARE),
        ColorAttachment(mHalf[1].view, VK_ATTACHMENT_LOAD_OP_DONT_CARE)
    };
    BeginTarget(cmd, mHalfExtent, halfAttachments);
    drawFullscreen(mFilter.handle, sets.previous);
    vkCmdEndRendering(cmd);
    for (const auto& image : mHalf) EndWrite(cmd, image.image);

    graph.Pass("Gaussian scan temporal closure", "Scene scanner");
    graph.Viewport(mExtent);
    for (const auto& image : mFull) graph.Use(image.image, Access::Sample);
    graph.Use(mHalf[1].image, Access::Sample);
    graph.Use(depth.image, Access::Sample);
    graph.Use(rasterDepth.image, Access::Sample);
    if (historyValid) {
        graph.Use(previous.color.image, Access::Sample);
        graph.Use(previous.depth.image, Access::Sample);
    }
    graph.Use(current.color.image, Access::Color);
    graph.Use(current.depth.image, Access::Color);
    if (rasterDepth.image != depth.image) {
        ImageBarrier(cmd, rasterDepth.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            kDepthLayout, kFragment, kSampleRead, kDepthLayout, kDepthRange);
    }
    BeginWrite(cmd, current.color.image);
    BeginWrite(cmd, current.depth.image);
    const std::array closureAttachments{
        ColorAttachment(current.color.view, VK_ATTACHMENT_LOAD_OP_DONT_CARE),
        ColorAttachment(current.depth.view, VK_ATTACHMENT_LOAD_OP_DONT_CARE)
    };
    BeginTarget(cmd, mExtent, closureAttachments);
    drawFullscreen(mClosure.handle, sets.previous);
    vkCmdEndRendering(cmd);
    EndWrite(cmd, current.color.image);
    EndWrite(cmd, current.depth.image);

    graph.Pass("Gaussian scan resolve", "Scene scanner");
    graph.Viewport(mExtent);
    for (const auto& image : mFull) graph.Use(image.image, Access::Sample);
    for (const auto& image : mHalf) graph.Use(image.image, Access::Sample);
    graph.Use(depth.image, Access::Sample);
    graph.Use(rasterColor.image, Access::Sample);
    graph.Use(rasterDepth.image, Access::Sample);
    graph.Use(current.color.image, Access::Sample);
    graph.Use(output.image, Access::LoadColor);
    labut2::image_barrier(cmd, output.image, kColorStage, kColorWrite, kColorLayout,
        kColorStage, kColorReadWrite, kColorLayout, kColorRange);
    const auto resolveAttachment = ColorAttachment(output.view, VK_ATTACHMENT_LOAD_OP_LOAD);
    BeginTarget(cmd, mExtent, std::span(&resolveAttachment, 1));
    drawFullscreen(mResolve.handle, sets.current);
    vkCmdEndRendering(cmd);

    mPreviousClipFromWorld = clipFromWorld;
    mLastCaptureRevision = captureRevision;
    mHistoryIndex = currentIndex;
    mLastRestricted = restricted;
    mHistoryValid = true;
}

} // namespace engine

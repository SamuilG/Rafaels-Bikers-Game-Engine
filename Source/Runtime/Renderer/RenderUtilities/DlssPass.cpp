#include "DlssPass.hpp"
#include "AntiAliasing.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"

#include <cmath>

namespace engine {
namespace {
constexpr VkFormat kHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr VkFormat kMotionFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr VkImageSubresourceRange kColorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
constexpr VkImageSubresourceRange kDepthRange{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
using Access = FrameGraph::Access;

void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("{} failed ({})", what, int(result));
}

void Barrier(VkCommandBuffer cmd, VkImage image, VkImageSubresourceRange range, VkImageLayout oldLayout, VkImageLayout layout) {
    lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, oldLayout,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, layout, range);
}
}

bool DlssPass::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator, lut::DlssMode mode, VkExtent2D output) {
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(window.physicalDevice, kHdrFormat, &format);
    constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT
        | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((format.optimalTilingFeatures & required) != required || !mNgx.Configure(window, mode, output, mInput)) return false;
    mMode = mode;
    mOutput = output;
    mColor = create_offscreen_buffer(window, allocator, output, VK_IMAGE_USAGE_STORAGE_BIT);
    mDepth = create_depth_buffer(window, allocator, output);
    mMotion = create_offscreen_buffer(window, allocator, mInput, 0, kMotionFormat);

    if (!mDepthPipeline.handle) {
        const VkDescriptorSetLayoutBinding bindings[]{
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = uint32_t(std::size(bindings));
        setInfo.pBindings = bindings;
        VkDescriptorSetLayout setLayout{};
        Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &setLayout), "DLSS preparation descriptors");
        mInputLayout = lut::DescriptorSetLayout(window.device, setLayout);
        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 2 * sizeof(glm::mat4)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "DLSS preparation pipeline layout");
        mPipelineLayout = lut::PipelineLayout(window.device, layout);
        mDepthPipeline = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/upscale_depth.frag.spv",
            VK_FORMAT_UNDEFINED, 0, 0, kDepthFormat);
        mMotionPipeline = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/dlss_motion.frag.spv",
            kMotionFormat, VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT);
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler{};
        Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "Upscaled depth sampler");
        mInputSampler = lut::Sampler(window.device, sampler);
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, uint32_t(std::size(bindings))};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        VkDescriptorPool pool{};
        Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "Upscaled depth pool");
        mPool = lut::DescriptorPool(window.device, pool);
        mInputs = lut::alloc_desc_set(window, pool, setLayout);
    }
    return true;
}

void DlssPass::BindInputs(const lut::VulkanWindow& window, VkImageView depth, VkImageView motion) {
    const VkDescriptorImageInfo images[]{
        {mInputSampler.handle, depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {mInputSampler.handle, motion, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
    };
    VkWriteDescriptorSet writes[std::size(images)]{};
    for (uint32_t i = 0; i < std::size(images); ++i) {
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = mInputs;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(window.device, uint32_t(std::size(writes)), writes, 0, nullptr);
}

uint32_t DlssPass::JitterPhases() const {
    return uint32_t(std::ceil(8.0 * mOutput.width * mOutput.height / (double(mInput.width) * mInput.height)));
}

void DlssPass::Reset() {
    mNgx.ReleaseFeature();
    mColor = {};
    mDepth = {};
    mMotion = {};
    mInput = mOutput = {};
    mFailed = false;
}

void DlssPass::Shutdown() {
    Reset();
    mPool = {};
    mInputs = VK_NULL_HANDLE;
    mDepthPipeline = {};
    mMotionPipeline = {};
    mPipelineLayout = {};
    mInputLayout = {};
    mInputSampler = {};
    mNgx.Shutdown();
}

void DlssPass::Record(VkCommandBuffer cmd, const ImageAndView& color, const ImageAndView& depth,
    const TemporalAntiAliasing& temporal, FrameGraph* frameGraph) {
    PrepareMotion(cmd, depth, temporal, frameGraph);
    FrameGraphCapture graph(frameGraph);
    const bool nativeAa = mMode == lut::DlssMode::Dlaa;
    graph.Image(mColor.image, nativeAa ? "DLAA HDR output" : "DLSS HDR output", mOutput, kHdrFormat);
    graph.Pass(nativeAa ? "DLAA" : "DLSS Super Resolution", nativeAa ? "Temporal AA" : "Upscaling");
    for (const auto image : {color.image, depth.image, mMotion.image}) graph.Use(image, Access::Sample);
    graph.Use(mColor.image, Access::StorageWrite);
    // Synchronize previous readers of the shared targets and graphics producers with NGX compute.
    Barrier(cmd, color.image, kColorRange, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Barrier(cmd, mColor.image, kColorRange, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    const auto jitter = temporal.Jitter();
    auto colorLayout = VK_IMAGE_LAYOUT_GENERAL;
    mFailed = !mNgx.Evaluate(cmd, {color.image, color.view}, {depth.image, depth.view},
        {mMotion.image, mMotion.view}, {mColor.image, mColor.view},
        mInput, mOutput, jitter.x, jitter.y, !temporal.HistoryValid());
    if (mFailed) {
        graph.Pass(nativeAa ? "Spatial fallback / failed DLAA frame" : "Spatial fallback / failed DLSS frame",
            nativeAa ? "Temporal AA" : "Upscaling");
        graph.Use(color.image, Access::CopySource);
        graph.Use(mColor.image, Access::CopyDestination);
        Barrier(cmd, color.image, kColorRange, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        Barrier(cmd, mColor.image, kColorRange, colorLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit blit{};
        blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {int32_t(mInput.width), int32_t(mInput.height), 1};
        blit.dstOffsets[1] = {int32_t(mOutput.width), int32_t(mOutput.height), 1};
        vkCmdBlitImage(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            mColor.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        Barrier(cmd, color.image, kColorRange, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        colorLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    }
    Barrier(cmd, mColor.image, kColorRange, colorLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    ReconstructDepth(cmd, depth, jitter.x, jitter.y, frameGraph);
}

void DlssPass::PrepareMotion(VkCommandBuffer cmd, const ImageAndView& depth,
    const TemporalAntiAliasing& temporal, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph);
    const bool nativeAa = mMode == lut::DlssMode::Dlaa;
    graph.Image(mMotion.image, nativeAa ? "DLAA motion vectors (pixels)" : "DLSS motion vectors (pixels)", mInput, kMotionFormat);
    graph.Pass(nativeAa ? "Prepare DLAA motion vectors" : "Prepare DLSS motion vectors",
        nativeAa ? "Temporal AA" : "Upscaling");
    graph.Use(depth.image, Access::Sample);
    graph.Use(temporal.Motion().image, Access::Sample);
    graph.Use(mMotion.image, Access::Color);
    Barrier(cmd, mMotion.image, kColorRange, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo motion{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    motion.imageView = mMotion.view;
    motion.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    motion.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    motion.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
    pass.renderArea.extent = mInput;
    pass.layerCount = pass.colorAttachmentCount = 1;
    pass.pColorAttachments = &motion;
    vkCmdBeginRendering(cmd, &pass);
    const VkViewport viewport{0, 0, float(mInput.width), float(mInput.height), 0, 1};
    const VkRect2D scissor{{}, mInput};
    const auto reprojection = temporal.MotionReprojection();
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mMotionPipeline.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mPipelineLayout.handle, 0, 1, &mInputs, 0, nullptr);
    vkCmdPushConstants(cmd, mPipelineLayout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(reprojection), reprojection.data());
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
    Barrier(cmd, mMotion.image, kColorRange, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void DlssPass::ReconstructDepth(VkCommandBuffer cmd, const ImageAndView& lowDepth, float jitterX, float jitterY, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph);
    graph.Image(mDepth.image, "Output-resolution depth", mOutput, kDepthFormat);
    graph.Pass("Reconstruct post-process depth", "Upscaling");
    graph.Use(lowDepth.image, Access::Sample);
    graph.Use(mDepth.image, Access::Depth);
    Barrier(cmd, mDepth.image, kDepthRange, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = mDepth.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
    pass.renderArea.extent = mOutput;
    pass.layerCount = 1;
    pass.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &pass);
    const VkViewport viewport{0, 0, float(mOutput.width), float(mOutput.height), 0, 1};
    const VkRect2D scissor{{}, mOutput};
    const float jitter[]{jitterX, jitterY};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mDepthPipeline.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mPipelineLayout.handle, 0, 1, &mInputs, 0, nullptr);
    vkCmdPushConstants(cmd, mPipelineLayout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(jitter), jitter);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
    Barrier(cmd, mDepth.image, kDepthRange, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
}
}

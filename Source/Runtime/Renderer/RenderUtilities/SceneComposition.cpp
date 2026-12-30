#include "SceneComposition.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "ScreenSpaceGi.hpp"
#include "DdgiRenderer.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"

namespace {
namespace lut = labut2;
void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("{} failed ({})", what, int(result));
}
void Barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout before, VkImageLayout after) {
    VkImageMemoryBarrier info{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    info.image = image; info.oldLayout = before; info.newLayout = after;
    info.srcAccessMask = info.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    info.srcQueueFamilyIndex = info.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, 1, &info);
}
lut::ImageWithView Mask(const lut::VulkanContext& context, const lut::Allocator& allocator, VkExtent2D extent) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8_UNORM; info.extent = {extent.width, extent.height, 1}; info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT; info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VmaAllocationCreateInfo allocationInfo{}; allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImage image{}; VmaAllocation allocation{}; Check(vmaCreateImage(allocator.allocator, &info, &allocationInfo, &image, &allocation, nullptr), "Reactive mask");
    lut::Image owner(allocator.allocator, image, allocation);
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D; viewInfo.format = info.format; viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view{}; Check(vkCreateImageView(context.device, &viewInfo, nullptr, &view), "Reactive mask view");
    return lut::ImageWithView(std::move(owner), view);
}
}
namespace engine {
bool SceneComposition::NeedsConfigure(VkExtent2D extent, VkImageView mainColor, bool hdr) const {
    return !mSets[0] || mExtent.width != extent.width || mExtent.height != extent.height || mColors[0].view != mainColor || (hdr && !mHdrScratch.image);
}
void SceneComposition::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    VkDescriptorSetLayout scene, VkDescriptorSetLayout material, VkDescriptorSetLayout bones, VkImageView fallback,
    const Views& colors, const Views& sceneMasks,
    const ImageAndView& ssr, const ImageAndView& ssao, bool hdr, VkExtent2D extent) {
    constexpr uint32_t textureCount = 4;
    if (!mLayout.handle) {
        VkDescriptorSetLayoutBinding bindings[textureCount]{};
        for (uint32_t i = 0; i < textureCount; ++i) bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; setInfo.bindingCount = textureCount; setInfo.pBindings = bindings;
        VkDescriptorSetLayout set{}; Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &set), "Composition descriptors"); mSetLayout = lut::DescriptorSetLayout(window.device, set);
        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; layoutInfo.setLayoutCount = 1; layoutInfo.pSetLayouts = &set;
        layoutInfo.pushConstantRangeCount = 1; layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{}; Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "Composition layout"); mLayout = lut::PipelineLayout(window.device, layout);
        mHdrEffects = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/scene_effects.frag.spv", VK_FORMAT_R16G16B16A16_SFLOAT);
        VkPipelineColorBlendAttachmentState add{};
        add.blendEnable = VK_TRUE;
        add.srcColorBlendFactor = add.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        add.colorBlendOp = VK_BLEND_OP_ADD;
        constexpr auto rgb = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
        mReflectionAdd = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/reflection_add.frag.spv",
            VK_FORMAT_R16G16B16A16_SFLOAT, rgb, 1, VK_FORMAT_UNDEFINED, &add);
        mSeed = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/temporal_reactive.frag.spv", VK_FORMAT_R8_UNORM, VK_COLOR_COMPONENT_R_BIT);
        // Set 2 stays reserved for bones even on rigid draws. The background
        // belongs to a view, never to the shared glTF material set.
        setInfo.bindingCount = 1;
        Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &set), "Glass background layout");
        mBackgroundLayout = lut::DescriptorSetLayout(window.device, set);
        const VkDescriptorSetLayout transparentSets[]{scene, material, bones, set};
        push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
        layoutInfo.setLayoutCount = uint32_t(std::size(transparentSets));
        layoutInfo.pSetLayouts = transparentSets;
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "Transparency layout");
        mTransparencyLayout = lut::PipelineLayout(window.device, layout);
        mRigid = create_transparent_pipeline(window, layout);
        mSkinned = create_transparent_skinned_pipeline(window, layout);
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; samplerInfo.minFilter = samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler{}; Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "Composition sampler"); mSampler = lut::Sampler(window.device, sampler);
        samplerInfo.minFilter = samplerInfo.magFilter = VK_FILTER_LINEAR;
        Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "Glass background sampler");
        mBackgroundSampler = lut::Sampler(window.device, sampler);
    }
    mPool = {}; mSets = {}; mExtent = extent.width && extent.height ? extent : window.swapchainExtent; mColors = colors; mSceneMasks = sceneMasks; mSsr = ssr; mSsao = ssao;
    mWindow = &window;
    mAllocator = &allocator;
    mHalfBackground = {};
    mHalfSet = mFullSet = VK_NULL_HANDLE;
    mHdrScratch = {};
    if (hdr) mHdrScratch = create_offscreen_buffer(window, allocator, mExtent, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    for (auto& mask : mReactive) mask = Mask(window, allocator, mExtent);
    // Reserve immutable fallback, full-size and half-size descriptors. The
    // latter two are allocated only on the first refractive draw at that size.
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, textureCount * 2 + 3};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; poolInfo.maxSets = 5; poolInfo.poolSizeCount = 1; poolInfo.pPoolSizes = &size;
    VkDescriptorPool pool{}; Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "Composition pool"); mPool = lut::DescriptorPool(window.device, pool);
    mSets[0] = lut::alloc_desc_set(window, pool, mSetLayout.handle);
    WriteViewSet(window.device, mSets[0], colors[0], sceneMasks[0]);
    // An independent DI-only frame can also trace SSR after direct lighting.
    // The reflection image is not in a sampled layout yet on that path.
    mSets[kBeforeReflections] = lut::alloc_desc_set(window, pool, mSetLayout.handle);
    WriteViewSet(window.device, mSets[kBeforeReflections], colors[0], sceneMasks[0], true);
    mFallbackSet = BackgroundSet(fallback);
}
VkDescriptorSet SceneComposition::BackgroundSet(VkImageView view) const {
    const auto set = lut::alloc_desc_set(*mWindow, mPool.handle, mBackgroundLayout.handle);
    const VkDescriptorImageInfo image{mBackgroundSampler.handle, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image, nullptr, nullptr};
    vkUpdateDescriptorSets(mWindow->device, 1, &write, 0, nullptr);
    return set;
}
void SceneComposition::WriteViewSet(VkDevice device, VkDescriptorSet set,
    const ImageAndView& color, const ImageAndView& sceneMask, bool beforeReflections) const {
    const VkImageView views[]{color.view, beforeReflections ? color.view : mSsr.view, mSsao.view, sceneMask.view};
    VkDescriptorImageInfo images[std::size(views)]{};
    VkWriteDescriptorSet writes[std::size(views)]{};
    for (uint32_t i = 0; i < std::size(views); ++i) {
        images[i] = {mSampler.handle, views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[i].dstSet = set; writes[i].dstBinding = i;
        writes[i].descriptorCount = 1; writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[i].pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(device, uint32_t(std::size(writes)), writes, 0, nullptr);
}
VkDescriptorSet SceneComposition::CreatePortalViewSet(const lut::VulkanWindow& window, VkDescriptorPool pool,
    const ImageAndView& color, const ImageAndView& sceneMask) const {
    const auto set = lut::alloc_desc_set(window, pool, mSetLayout.handle);
    WriteViewSet(window.device, set, color, sceneMask);
    return set;
}
void SceneComposition::SetPortalView(uint32_t view, const ImageAndView& color,
    const ImageAndView& sceneMask, VkDescriptorSet set) {
    mColors[view] = color;
    mSceneMasks[view] = sceneMask;
    mSets[view] = set;
}
void SceneComposition::Shutdown() {
    mPool = {}; mSets = {}; mHdrScratch = {}; for (auto& mask : mReactive) mask = {};
    mHdrEffects = {}; mReflectionAdd = {}; mSeed = {}; mRigid = {}; mSkinned = {};
    mLayout = {}; mSetLayout = {}; mSampler = {};
    mTransparencyLayout = {}; mBackgroundLayout = {}; mBackgroundSampler = {}; mHalfBackground = {};
    mFallbackSet = mFullSet = mHalfSet = VK_NULL_HANDLE;
    mAllocator = nullptr; mWindow = nullptr;
    mExtent = {}; mColors = {}; mSceneMasks = {};
}
void SceneComposition::Fullscreen(VkCommandBuffer cmd, uint32_t view, VkPipeline pipeline,
    const ImageAndView& output, VkAttachmentLoadOp load, float parameter, VkExtent2D extent) {
    if (!extent.width || !extent.height) extent = mExtent;
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; attachment.imageView = output.view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; attachment.loadOp = load; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO}; info.renderArea.extent = extent; info.layerCount = info.colorAttachmentCount = 1; info.pColorAttachments = &attachment;
    vkCmdBeginRendering(cmd, &info);
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1}; const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport); vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mLayout.handle, 0, 1, &mSets[view], 0, nullptr);
    vkCmdPushConstants(cmd, mLayout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float), &parameter);
    vkCmdDraw(cmd, 3, 1, 0, 0); vkCmdEndRendering(cmd);
}
void SceneComposition::ComposeLighting(VkCommandBuffer cmd, bool backdrop, FrameGraph* frameGraph,
    const ScreenSpaceGiFrame* gi, DdgiRenderer* ddgi, StaticEmitterRenderer* emitters, const glm::mat4& vp) {
    FrameGraphCapture graph(frameGraph); using Access = FrameGraph::Access;
    graph.Image(mHdrScratch.image, "HDR screen-space composition", mExtent);
    const bool beforeReflections = emitters && emitters->SampledDiffuseMask() && !emitters->Only();
    if (!gi && !ddgi) {
        graph.Pass(beforeReflections ? "Deferred HDR base (SSAO)" : "Deferred HDR effects (SSR / SSAO)", "HDR composition");
        if (!beforeReflections) graph.Use(mSsr.image, Access::Sample);
        for (const auto image : {mColors[0].image, mSceneMasks[0].image, mSsao.image}) graph.Use(image, Access::Sample);
        graph.Use(mHdrScratch.image, Access::Color);
    }
    Barrier(cmd, mSceneMasks[0].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Barrier(cmd, mHdrScratch.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const ImageAndView output{mHdrScratch.image, mHdrScratch.view};
    if (ddgi) {
        ddgi->RecordComposite(cmd, output, backdrop, frameGraph);
    } else if (gi) {
        if (emitters && emitters->Enabled() && !gi->trace) {
            // The source excludes the indexed meshes' own emission. Add
            // their reflected light for the next segment, reusing receivers.
            const auto source = gi->renderer.RadianceSource();
            Barrier(cmd, source.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            emitters->Record(cmd, vp, source, backdrop, frameGraph, true);
            Barrier(cmd, source.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        gi->renderer.Record(cmd, output, gi->scene, gi->settings, gi->frame, gi->historyValid, backdrop, gi->sceneSet, frameGraph, gi->trace);
    } else {
        Fullscreen(cmd, beforeReflections ? kBeforeReflections : 0, mHdrEffects.handle, output,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE, (beforeReflections ? 2.f : 0.f) + (backdrop ? 1.f : 0.f));
    }
    const bool isolated = (ddgi && ddgi->IndirectOnly()) || (gi && gi->settings.DebugOnly());
    if (emitters && (emitters->Only() || (!isolated && emitters->Enabled())))
        emitters->Record(cmd, vp, output, backdrop, frameGraph);
}
void SceneComposition::PublishLighting(VkCommandBuffer cmd) {
    lut::image_barrier(cmd, mHdrScratch.image,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}
void SceneComposition::AddReflections(VkCommandBuffer cmd, bool backdrop, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph);
    graph.Pass("GI reflection correction", "Reflections");
    graph.Viewport(mExtent);
    for (const auto image : {mColors[0].image, mSceneMasks[0].image, mSsr.image, mSsao.image})
        graph.Use(image, FrameGraph::Access::Sample);
    graph.Use(mHdrScratch.image, FrameGraph::Access::LoadColor);
    // Wait for the screen trace to finish sampling before adding its signed
    // correction in place. The completed HDR image is also the glass background.
    lut::image_barrier(cmd, mHdrScratch.image,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Fullscreen(cmd, 0, mReflectionAdd.handle, HdrScratch(), VK_ATTACHMENT_LOAD_OP_LOAD, backdrop ? 1.f : 0.f);
}
void SceneComposition::FinishHdrEffects(VkCommandBuffer cmd, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph); using Access = FrameGraph::Access;
    Barrier(cmd, mHdrScratch.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    Barrier(cmd, mColors[0].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    graph.Pass("Copy HDR effects to scene", "Transfer"); graph.Use(mHdrScratch.image, Access::CopySource); graph.Use(mColors[0].image, Access::CopyDestination);
    VkImageCopy copy{}; copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.extent = {mExtent.width, mExtent.height, 1};
    vkCmdCopyImage(cmd, mHdrScratch.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mColors[0].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    Barrier(cmd, mColors[0].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Barrier(cmd, mSceneMasks[0].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}
void SceneComposition::SeedReactive(VkCommandBuffer cmd, uint32_t view, bool force, FrameGraph* frameGraph, VkExtent2D extent) {
    FrameGraphCapture graph(frameGraph); using Access = FrameGraph::Access;
    const auto& mask = Reactive(view);
    const std::string prefix = view == 0 ? "" : view < 3 ? "Portal A / " : "Portal B / ";
    graph.Image(mask.image, view == 0 ? "Temporal reactive mask" : view < 3 ? "Portal A reactive mask" : "Portal B reactive mask", mExtent, VK_FORMAT_R8_UNORM);
    graph.Pass(prefix + "Portal reactive mask", "Temporal AA"); graph.Use(mSceneMasks[view].image, Access::Sample); graph.Use(mask.image, Access::Color);
    Barrier(cmd, mSceneMasks[view].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Barrier(cmd, mask.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Fullscreen(cmd, view, mSeed.handle, {mask.image, mask.view}, VK_ATTACHMENT_LOAD_OP_DONT_CARE, force ? 1.f : 0.f, extent);
    Barrier(cmd, mSceneMasks[view].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}
void SceneComposition::BeginTransparency(VkCommandBuffer cmd, uint32_t view, const ImageAndView& depth,
    FrameGraphCapture& graph, VkExtent2D extent, bool refractive, bool composed) {
    if (!extent.width || !extent.height) extent = mExtent;
    using Access = FrameGraph::Access;
    const auto& mask = Reactive(view);
    VkDescriptorSet backgroundSet = mFallbackSet;
    VkImage background = VK_NULL_HANDLE;
    if (refractive) {
        // One immutable snapshot for all sorted surfaces in this view. Portal
        // views run serially; the next copy waits for the previous sampler.
        const bool half = extent.width != mExtent.width || extent.height != mExtent.height;
        auto& scratch = half ? mHalfBackground : mHdrScratch;
        auto& set = half ? mHalfSet : mFullSet;
        if (!scratch.image) scratch = create_offscreen_buffer(*mWindow, *mAllocator, extent, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        if (!set) set = BackgroundSet(scratch.view);
        background = scratch.image;
        backgroundSet = set;
        if (composed) {
            // Deferred SSR, AO, GI and optional fog already copied the final
            // opaque HDR image out of this scratch. Avoid a second copy.
            Barrier(cmd, background, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        } else {
            // The Forward MSAA resolve and portal targets are single-sample.
            // Copy before binding them for writes, avoiding a feedback loop.
            const auto color = mColors[view].image;
            graph.Image(background, half ? "Glass background (half portal)" : "HDR screen-space composition", extent);
            graph.Pass(view == 0 ? "Copy glass background" : view < 3 ?
                "Portal A / Copy glass background" : "Portal B / Copy glass background", "Transfer");
            graph.Use(color, Access::CopySource);
            graph.Use(background, Access::CopyDestination);
            Barrier(cmd, color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            Barrier(cmd, background, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkImageCopy copy{};
            copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.extent = {extent.width, extent.height, 1};
            vkCmdCopyImage(cmd, color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, background, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            Barrier(cmd, background, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            Barrier(cmd, color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        }
    }
    graph.Pass(view == 0 ? "Forward transparency (HDR)" : view < 3 ? "Portal A / Forward transparency (HDR)" : "Portal B / Forward transparency (HDR)", "Transparency");
    if (background) graph.Use(background, Access::Sample);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mTransparencyLayout.handle, 3, 1, &backgroundSet, 0, nullptr);
    const ImageAndView targets[]{mColors[view], mSceneMasks[view], {mask.image, mask.view}};
    VkRenderingAttachmentInfo colors[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        Barrier(cmd, targets[i].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        graph.Use(targets[i].image, Access::LoadColor);
        colors[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; colors[i].imageView = targets[i].view; colors[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colors[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; colors[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    graph.Use(depth.image, Access::DepthRead);
    VkRenderingAttachmentInfo depthInfo{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; depthInfo.imageView = depth.view;
    depthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL; depthInfo.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; depthInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO}; info.renderArea.extent = extent; info.layerCount = 1; info.colorAttachmentCount = 3; info.pColorAttachments = colors; info.pDepthAttachment = &depthInfo;
    vkCmdBeginRendering(cmd, &info);
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1}; const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport); vkCmdSetScissor(cmd, 0, 1, &scissor);
}
}

#include "SceneComposition.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/error.hpp"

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
lut::Pipeline Pipeline(const lut::VulkanContext& context, VkPipelineLayout layout,
    const char* fragment, VkFormat format, VkColorComponentFlags writeMask = 15) {
    using Shader = lut::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule>;
    std::array<Shader, 2> modules;
    VkPipelineShaderStageCreateInfo stages[2]{};
    const char* paths[]{"Assets/Shaders/spirv/fullscreen.vert.spv", fragment};
    for (int i = 0; i < 2; ++i) {
        const auto code = lut::load_file_u32(paths[i]);
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; info.codeSize = code.size() * 4; info.pCode = code.data();
        VkShaderModule module{}; Check(vkCreateShaderModule(context.device, &info, nullptr, &module), "Composition shader");
        modules[i] = Shader(context.device, module);
        stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = module; stages[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.polygonMode = VK_POLYGON_MODE_FILL; raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState attachment{}; attachment.colorWriteMask = writeMask;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blend.attachmentCount = 1; blend.pAttachments = &attachment;
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = states;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; rendering.colorAttachmentCount = 1; rendering.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; info.pNext = &rendering; info.layout = layout;
    info.stageCount = 2; info.pStages = stages; info.pVertexInputState = &vertex; info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport; info.pRasterizationState = &raster; info.pMultisampleState = &samples;
    info.pColorBlendState = &blend; info.pDynamicState = &dynamic;
    VkPipeline pipeline{}; Check(vkCreateGraphicsPipelines(context.device, {}, 1, &info, nullptr, &pipeline), "Composition pipeline");
    return lut::Pipeline(context.device, pipeline);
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
    VkPipelineLayout rigid, VkPipelineLayout skinned, const Views& colors, const Views& bright,
    const ImageAndView& ssr, const ImageAndView& ssao, bool hdr) {
    if (!mLayout.handle) {
        VkDescriptorSetLayoutBinding bindings[5]{};
        for (uint32_t i = 0; i < 5; ++i) bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; setInfo.bindingCount = 5; setInfo.pBindings = bindings;
        VkDescriptorSetLayout set{}; Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &set), "Composition descriptors"); mSetLayout = lut::DescriptorSetLayout(window.device, set);
        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; layoutInfo.setLayoutCount = 1; layoutInfo.pSetLayouts = &set;
        layoutInfo.pushConstantRangeCount = 1; layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{}; Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "Composition layout"); mLayout = lut::PipelineLayout(window.device, layout);
        mHdrEffects = Pipeline(window, layout, "Assets/Shaders/spirv/scene_effects.frag.spv", VK_FORMAT_R16G16B16A16_SFLOAT);
        mSeed = Pipeline(window, layout, "Assets/Shaders/spirv/temporal_reactive.frag.spv", VK_FORMAT_R8_UNORM, VK_COLOR_COMPONENT_R_BIT);
        mBloom = Pipeline(window, layout, "Assets/Shaders/spirv/bloom_extract.frag.spv", VK_FORMAT_R16G16B16A16_SFLOAT, 7);
        mRigid = create_transparent_pipeline(window, rigid); mSkinned = create_transparent_skinned_pipeline(window, skinned);
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; samplerInfo.minFilter = samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler{}; Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "Composition sampler"); mSampler = lut::Sampler(window.device, sampler);
    }
    mPool = {}; mSets = {}; mExtent = window.swapchainExtent; mColors = colors; mBright = bright; mSsr = ssr; mSsao = ssao;
    if (hdr || mHdrScratch.image) mHdrScratch = create_offscreen_buffer(window, allocator, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    for (auto& mask : mReactive) mask = Mask(window, allocator, mExtent);
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 25};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; poolInfo.maxSets = 5; poolInfo.poolSizeCount = 1; poolInfo.pPoolSizes = &size;
    VkDescriptorPool pool{}; Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "Composition pool"); mPool = lut::DescriptorPool(window.device, pool);
    std::array<VkDescriptorSetLayout, 5> layouts; layouts.fill(mSetLayout.handle);
    VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; allocation.descriptorPool = pool; allocation.descriptorSetCount = 5; allocation.pSetLayouts = layouts.data();
    Check(vkAllocateDescriptorSets(window.device, &allocation, mSets.data()), "Composition sets");
    for (uint32_t view = 0; view < 5; ++view) {
        const VkImageView views[]{colors[view].view, ssr.view, ssao.view, bright[view].view, Reactive(view).view};
        VkDescriptorImageInfo images[5]{}; VkWriteDescriptorSet writes[5]{};
        for (uint32_t i = 0; i < 5; ++i) {
            images[i] = {mSampler.handle, views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[i].dstSet = mSets[view]; writes[i].dstBinding = i;
            writes[i].descriptorCount = 1; writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[i].pImageInfo = &images[i];
        }
        vkUpdateDescriptorSets(window.device, 5, writes, 0, nullptr);
    }
}
void SceneComposition::Shutdown() {
    mPool = {}; mSets = {}; mHdrScratch = {}; for (auto& mask : mReactive) mask = {};
    mHdrEffects = {}; mSeed = {}; mBloom = {}; mRigid = {}; mSkinned = {}; mLayout = {}; mSetLayout = {}; mSampler = {};
    mExtent = {}; mColors = {}; mBright = {};
}
void SceneComposition::Fullscreen(VkCommandBuffer cmd, uint32_t view, VkPipeline pipeline,
    const ImageAndView& output, VkAttachmentLoadOp load, float parameter) {
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; attachment.imageView = output.view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; attachment.loadOp = load; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO}; info.renderArea.extent = mExtent; info.layerCount = info.colorAttachmentCount = 1; info.pColorAttachments = &attachment;
    vkCmdBeginRendering(cmd, &info);
    const VkViewport viewport{0, 0, float(mExtent.width), float(mExtent.height), 0, 1}; const VkRect2D scissor{{0, 0}, mExtent};
    vkCmdSetViewport(cmd, 0, 1, &viewport); vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mLayout.handle, 0, 1, &mSets[view], 0, nullptr);
    vkCmdPushConstants(cmd, mLayout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float), &parameter);
    vkCmdDraw(cmd, 3, 1, 0, 0); vkCmdEndRendering(cmd);
}
void SceneComposition::ApplyHdrEffects(VkCommandBuffer cmd, bool backdrop, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph); using Access = FrameGraph::Access;
    graph.Image(mHdrScratch.image, "HDR screen-space composition", mExtent);
    graph.Pass("Deferred HDR effects (SSR / SSAO)", "HDR composition");
    for (const auto image : {mColors[0].image, mBright[0].image, mSsr.image, mSsao.image}) graph.Use(image, Access::Sample);
    graph.Use(mHdrScratch.image, Access::Color);
    Barrier(cmd, mBright[0].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Barrier(cmd, mHdrScratch.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Fullscreen(cmd, 0, mHdrEffects.handle, {mHdrScratch.image, mHdrScratch.view}, VK_ATTACHMENT_LOAD_OP_DONT_CARE, backdrop ? 1.f : 0.f);
    Barrier(cmd, mHdrScratch.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    Barrier(cmd, mColors[0].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    graph.Pass("Copy HDR effects to scene", "Transfer"); graph.Use(mHdrScratch.image, Access::CopySource); graph.Use(mColors[0].image, Access::CopyDestination);
    VkImageCopy copy{}; copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.extent = {mExtent.width, mExtent.height, 1};
    vkCmdCopyImage(cmd, mHdrScratch.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mColors[0].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    Barrier(cmd, mColors[0].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Barrier(cmd, mBright[0].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}
void SceneComposition::SeedReactive(VkCommandBuffer cmd, uint32_t view, bool force, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph); using Access = FrameGraph::Access;
    const auto& mask = Reactive(view);
    const std::string prefix = view == 0 ? "" : view < 3 ? "Portal A / " : "Portal B / ";
    graph.Image(mask.image, view == 0 ? "Temporal reactive mask" : view < 3 ? "Portal A reactive mask" : "Portal B reactive mask", mExtent, VK_FORMAT_R8_UNORM);
    graph.Pass(prefix + "Portal reactive mask", "Temporal AA"); graph.Use(mBright[view].image, Access::Sample); graph.Use(mask.image, Access::Color);
    Barrier(cmd, mBright[view].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Barrier(cmd, mask.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Fullscreen(cmd, view, mSeed.handle, {mask.image, mask.view}, VK_ATTACHMENT_LOAD_OP_DONT_CARE, force ? 1.f : 0.f);
    Barrier(cmd, mBright[view].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}
void SceneComposition::BeginTransparency(VkCommandBuffer cmd, uint32_t view, const ImageAndView& depth, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph); using Access = FrameGraph::Access;
    const auto& mask = Reactive(view);
    graph.Pass(view == 0 ? "Forward transparency (HDR)" : view < 3 ? "Portal A / Forward transparency (HDR)" : "Portal B / Forward transparency (HDR)", "Transparency");
    const ImageAndView targets[]{mColors[view], mBright[view], {mask.image, mask.view}};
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
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO}; info.renderArea.extent = mExtent; info.layerCount = 1; info.colorAttachmentCount = 3; info.pColorAttachments = colors; info.pDepthAttachment = &depthInfo;
    vkCmdBeginRendering(cmd, &info);
    const VkViewport viewport{0, 0, float(mExtent.width), float(mExtent.height), 0, 1}; const VkRect2D scissor{{0, 0}, mExtent};
    vkCmdSetViewport(cmd, 0, 1, &viewport); vkCmdSetScissor(cmd, 0, 1, &scissor);
}
void SceneComposition::ExtractBloom(VkCommandBuffer cmd, FrameGraph* frameGraph) {
    FrameGraphCapture graph(frameGraph); using Access = FrameGraph::Access;
    graph.Pass("Bloom extract (resolved HDR)", "Post process"); graph.Use(mColors[0].image, Access::Sample);
    graph.Use(Reactive(0).image, Access::Sample); graph.Use(mBright[0].image, Access::LoadColor);
    Barrier(cmd, Reactive(0).image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Barrier(cmd, mBright[0].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Fullscreen(cmd, 0, mBloom.handle, mBright[0], VK_ATTACHMENT_LOAD_OP_LOAD, 0.f);
    Barrier(cmd, Reactive(0).image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}
}

#include "DeferredRendering.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/synch.hpp"
#include <glm/gtc/matrix_inverse.hpp>
#include <algorithm>
#include <vector>

namespace {
namespace lut = labut2;
void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("{} failed ({})", what, int(result));
}
void Barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout before, VkImageLayout after,
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = before; barrier.newLayout = after; barrier.image = image;
    barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {aspect, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier);
}
lut::Pipeline LightingPipeline(const lut::VulkanContext& context, VkPipelineLayout layout, bool gi = false, bool contacts = false, bool local = false, bool quad = false) {
    using Shader = lut::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule>;
    std::array<Shader, 2> modules;
    VkPipelineShaderStageCreateInfo stages[2]{};
    const char* paths[]{"Assets/Shaders/spirv/fullscreen.vert.spv", contacts
        ? (gi ? "Assets/Shaders/spirv/deferred_contact_gi_lighting.frag.spv" : "Assets/Shaders/spirv/deferred_contact_lighting.frag.spv")
        : (gi ? "Assets/Shaders/spirv/deferred_gi_lighting.frag.spv" : "Assets/Shaders/spirv/deferred_lighting.frag.spv")};
    if (local) paths[1] = contacts
        ? (gi ? "Assets/Shaders/spirv/deferred_local_contact_gi.frag.spv" : "Assets/Shaders/spirv/deferred_local_contact.frag.spv")
        : (gi ? "Assets/Shaders/spirv/deferred_local_gi.frag.spv" : "Assets/Shaders/spirv/deferred_local.frag.spv");
    if (quad) paths[1] = contacts
        ? (gi ? "Assets/Shaders/spirv/deferred_local_contact_quad_gi.frag.spv" : "Assets/Shaders/spirv/deferred_local_contact_quad.frag.spv")
        : (gi ? "Assets/Shaders/spirv/deferred_local_quad_gi.frag.spv" : "Assets/Shaders/spirv/deferred_local_quad.frag.spv");
    for (int i = 0; i < 2; ++i) {
        const auto code = lut::load_file_u32(paths[i]);
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; info.codeSize = code.size() * 4; info.pCode = code.data();
        VkShaderModule module{}; Check(vkCreateShaderModule(context.device, &info, nullptr, &module), "Deferred shader");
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
    const uint32_t colorCount = gi ? 3 : 2;
    VkPipelineColorBlendAttachmentState attachments[3]{}; for (auto& attachment : attachments) attachment.colorWriteMask = 15;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blend.attachmentCount = colorCount; blend.pAttachments = attachments;
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = states;
    std::array<VkFormat, 3> formats; formats.fill(VK_FORMAT_R16G16B16A16_SFLOAT);
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; rendering.colorAttachmentCount = colorCount; rendering.pColorAttachmentFormats = formats.data();
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; info.pNext = &rendering; info.layout = layout;
    info.stageCount = 2; info.pStages = stages; info.pVertexInputState = &vertex; info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport; info.pRasterizationState = &raster; info.pMultisampleState = &samples;
    info.pColorBlendState = &blend; info.pDynamicState = &dynamic;
    VkPipeline pipeline{}; Check(vkCreateGraphicsPipelines(context.device, {}, 1, &info, nullptr, &pipeline), "Deferred lighting pipeline");
    return lut::Pipeline(context.device, pipeline);
}
}
namespace engine {
#include "DeferredContactShadows.inl"

DeferredRendering::DeferredRendering() = default;
DeferredRendering::~DeferredRendering() = default;

bool DeferredRendering::NeedsConfigure(VkExtent2D extent, VkImageView normal, VkImageView depth) const {
    return !mSet || mExtent.width != extent.width || mExtent.height != extent.height || mNormal != normal || mDepth != depth;
}
void DeferredRendering::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    VkPipelineLayout geometryLayout, VkPipelineLayout skinnedLayout, VkDescriptorSetLayout sceneLayout,
    VkDescriptorSetLayout ssrLayout, VkImageView normal, VkImageView depth, VkExtent2D extent) {
    if (!extent.width || !extent.height) extent = window.swapchainExtent;
    if (!mLighting.handle) {
        std::array<VkDescriptorSetLayoutBinding, 5> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i) bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; setInfo.bindingCount = uint32_t(bindings.size()); setInfo.pBindings = bindings.data();
        VkDescriptorSetLayout set{}; Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &set), "G-buffer descriptor layout"); mSetLayout = lut::DescriptorSetLayout(window.device, set);
        const VkDescriptorSetLayout layouts[]{sceneLayout, set, ssrLayout};
        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 80};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; layoutInfo.setLayoutCount = 2; layoutInfo.pSetLayouts = layouts;
        layoutInfo.pushConstantRangeCount = 1; layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{}; Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "Deferred lighting layout"); mLightLayout = lut::PipelineLayout(window.device, layout);
        mGeometryLayout = geometryLayout;
        mSkinLayout = skinnedLayout;
        mGeometry = create_gbuffer_pipeline(window, geometryLayout);
        mInstancedGeometry = create_instanced_gbuffer_pipeline(window, geometryLayout);
        mSkinned = create_gbuffer_skinned_pipeline(window, skinnedLayout);
        mCheckpoint = create_gbuffer_checkpoint_pipeline(window, skinnedLayout);
        mLighting = LightingPipeline(window, layout);
        const VkPushConstantRange reflectionPush{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 6 * sizeof(float)};
        layoutInfo.setLayoutCount = 3;
        layoutInfo.pPushConstantRanges = &reflectionPush;
        VkPipelineLayout reflectionLayout{};
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &reflectionLayout), "Deferred SSR layout");
        mReflectionLayout = lut::PipelineLayout(window.device, reflectionLayout);
        mReflections = CreateFullscreenEffectPipeline(window, reflectionLayout,
            "Assets/Shaders/spirv/ssr_deferred.frag.spv", VK_FORMAT_R16G16B16A16_SFLOAT);
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler{}; Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "G-buffer sampler"); mSampler = lut::Sampler(window.device, sampler);
    }
    // Configure runs after the view's resources are idle. Do not retain
    // an oversized target or a cached allocation failure across a resize.
    if (mExtent.width != extent.width || mExtent.height != extent.height) {
        mLocalFailure.clear();
        if (mContacts) {
            mContacts->layerGloss.reset();
            for (auto& slot : mContacts->slots) slot.retainedGloss.reset();
        }
    }
    mPool = {}; mSet = VK_NULL_HANDLE;
    for (auto& image : mImages) image = create_offscreen_buffer(window, allocator, extent);
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; poolInfo.maxSets = 1; poolInfo.poolSizeCount = 1; poolInfo.pPoolSizes = &size;
    VkDescriptorPool pool{}; Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "G-buffer descriptors"); mPool = lut::DescriptorPool(window.device, pool);
    VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; allocation.descriptorPool = pool; allocation.descriptorSetCount = 1; allocation.pSetLayouts = &mSetLayout.handle;
    Check(vkAllocateDescriptorSets(window.device, &allocation, &mSet), "G-buffer descriptor set");
    const VkImageView views[]{mImages[0].view, normal, mImages[1].view, mImages[2].view, depth};
    VkDescriptorImageInfo images[5]{}; VkWriteDescriptorSet writes[5]{};
    for (uint32_t i = 0; i < 5; ++i) {
        images[i] = {mSampler.handle, views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[i].dstSet = mSet; writes[i].dstBinding = i;
        writes[i].descriptorCount = 1; writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[i].pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(window.device, 5, writes, 0, nullptr);
    mExtent = extent; mNormal = normal; mDepth = depth;
}
void DeferredRendering::Shutdown() {
    mContacts.reset();
    mContactFailure.clear();
    mLocalFailure.clear();
    mUseLocal = false;
    mLocalGeometry = {};
    mPool = {}; mSet = VK_NULL_HANDLE; for (auto& image : mImages) image = {};
    mGeometry = {}; mInstancedGeometry = {}; mSkinned = {}; mCheckpoint = {};
    mLighting = {}; mGiLighting = {}; mLightLayout = {}; mSetLayout = {}; mSampler = {};
    mReflections = {}; mReflectionLayout = {};
    mExtent = {}; mNormal = mDepth = VK_NULL_HANDLE;
}
VkPipelineLayout DeferredRendering::BindReflections(VkCommandBuffer cmd, VkDescriptorSet scene,
    VkDescriptorSet trace, FrameGraphCapture& graph) const {
    for (const auto& image : mImages) graph.Use(image.image, FrameGraph::Access::Sample);
    const VkDescriptorSet sets[]{scene, mSet, trace};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mReflections.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mReflectionLayout.handle, 0, 3, sets, 0, nullptr);
    return mReflectionLayout.handle;
}
void DeferredRendering::EnableGi(const lut::VulkanWindow& window) {
    if (!mGiLighting.handle) mGiLighting = LightingPipeline(window, mLightLayout.handle, true);
}
void DeferredRendering::BeginGeometry(VkCommandBuffer cmd, const ImageAndView& normal, const ImageAndView& depth, FrameGraphCapture& graph, bool resume) {
    using Access = FrameGraph::Access;
    graph.Image(mImages[0].image, "G-buffer albedo / alpha", mExtent);
    graph.Image(mImages[1].image, "G-buffer emissive / metallic", mExtent);
    graph.Image(mImages[2].image, "G-buffer material AO", mExtent);
    graph.Pass(resume ? "G-buffer (GPU culled / skinned)" : "G-buffer (opaque / skinned)", "Deferred geometry");
    graph.Viewport(mExtent);
    // Dynamic rendering has no implicit dependency between the two passes.
    if (resume) {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            0, 1, &barrier, 0, nullptr, 0, nullptr);
    }
    for (const auto& image : mImages) {
        if (!resume) Barrier(cmd, image.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        graph.Use(image.image, resume ? Access::LoadColor : Access::Color);
    }
    graph.Use(normal.image, resume ? Access::LoadColor : Access::Color);
    graph.Use(depth.image, resume ? Access::LoadDepth : Access::Depth);
    const auto load = resume ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    if (mUseLocal) {
        const auto image = mContacts->layerGloss->mask.image;
        graph.Image(image, "Layered local highlights", mExtent, VK_FORMAT_R32G32B32A32_UINT);
        if (!resume) Barrier(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        graph.Use(image, resume ? Access::LoadColor : Access::Color);
    }
    const uint32_t count = mUseLocal ? 5 : 4;
    const VkImageView views[]{mImages[0].view, normal.view, mImages[1].view, mImages[2].view,
        mUseLocal ? mContacts->layerGloss->mask.view : VK_NULL_HANDLE};
    VkRenderingAttachmentInfo colors[5]{};
    for (uint32_t i = 0; i < count; ++i) {
        colors[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; colors[i].imageView = views[i]; colors[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colors[i].loadOp = load; colors[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingAttachmentInfo depthInfo{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; depthInfo.imageView = depth.view;
    depthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; depthInfo.loadOp = load; depthInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE; depthInfo.clearValue.depthStencil = {1.f, 0};
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO}; pass.renderArea.extent = mExtent; pass.layerCount = 1;
    pass.colorAttachmentCount = count; pass.pColorAttachments = colors; pass.pDepthAttachment = &depthInfo;
    vkCmdBeginRendering(cmd, &pass);
}
void DeferredRendering::Light(VkCommandBuffer cmd, const glsl::SceneUniform& uniform, VkDescriptorSet scene,
    const ImageAndView& color, const ImageAndView& bright, const ImageAndView& normal, const ImageAndView& depth,
    VkImage shadow, VkClearColorValue clearColor, FrameGraph* frameGraph, ImageAndView giSource) {
    FrameGraphCapture graph(frameGraph); using Access = FrameGraph::Access;
    const bool contacts = mContacts && mContacts->set;
    if (contacts) {
        const auto& target = *mContacts->target;
        graph.Image(target.mask.image, "Sun contact mask", target.size, VK_FORMAT_R8_UNORM);
        graph.Pass("RT contact shadows (sun)", "Contact shadows");
        graph.Viewport(target.size);
    } else {
        graph.Pass("Deferred lighting (PBR / shadows / IBL)", "Deferred lighting");
        graph.Viewport(mExtent);
    }
    for (const auto& image : mImages) {
        Barrier(cmd, image.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    Barrier(cmd, normal.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Barrier(cmd, depth.image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
    if (contacts) {
        graph.Use(normal.image, Access::Sample);
        graph.Use(depth.image, Access::Sample);
        graph.Use(mImages[2].image, Access::Sample);
        graph.Use(mContacts->target->mask.image, Access::Color);
        mContacts->Trace(cmd, scene, mSet);
        graph.Pass("Deferred lighting (PBR / shadows / IBL)", "Deferred lighting");
        graph.Viewport(mExtent);
        graph.Use(mContacts->target->mask.image, Access::Sample);
    }
    if (mUseLocal) {
        const auto image = mContacts->layerGloss->mask.image;
        Barrier(cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        graph.Use(image, Access::Sample);
    }
    for (const auto& image : mImages) graph.Use(image.image, Access::Sample);
    graph.Use(normal.image, Access::Sample); graph.Use(depth.image, Access::Sample);
    if (uniform.directionalShadow.raster.z >= 0.5f)
        for (uint32_t i = 0; i < kCascadeCount - 1; ++i)
            graph.Use(shadow, Access::Sample, i);
    if (std::any_of(uniform.lights, uniform.lights + uniform.lightCount,
        [](const GpuLight& light) { return light.params.w == 2.0f; }))
        graph.Use(shadow, Access::Sample, kCascadeCount - 1);
    graph.Use(color.image, Access::Color); graph.Use(bright.image, Access::Color);
    const uint32_t colorCount = giSource.image ? 3 : 2;
    VkRenderingAttachmentInfo colors[3]{};
    const VkImageView views[]{color.view, bright.view, giSource.view};
    if (giSource.image) {
        graph.Image(giSource.image, "SSGI diffuse and emissive source", mExtent);
        Barrier(cmd, giSource.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        graph.Use(giSource.image, Access::Color);
    }
    for (uint32_t i = 0; i < colorCount; ++i) {
        colors[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; colors[i].imageView = views[i]; colors[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colors[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; colors[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO}; pass.renderArea.extent = mExtent; pass.layerCount = 1; pass.colorAttachmentCount = colorCount; pass.pColorAttachments = colors;
    vkCmdBeginRendering(cmd, &pass);
    const VkViewport viewport{0, 0, float(mExtent.width), float(mExtent.height), 0, 1}; const VkRect2D scissor{{0, 0}, mExtent};
    vkCmdSetViewport(cmd, 0, 1, &viewport); vkCmdSetScissor(cmd, 0, 1, &scissor);
    const bool local = mContacts && mContacts->localSet;
    const VkDescriptorSet sets[]{scene, mSet, local ? mContacts->localSet : contacts ? mContacts->set : VK_NULL_HANDLE};
    const auto layout = contacts || local ? mContacts->layout.handle : mLightLayout.handle;
    const auto lighting = local ? mContacts->localLighting[contacts][giSource.image ? 1 : 0][mContacts->useQuad].handle :
        contacts ? mContacts->lighting[giSource.image ? 1 : 0].handle :
        (giSource.image ? mGiLighting.handle : mLighting.handle);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, lighting);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, contacts || local ? 3 : 2, sets, 0, nullptr);
    struct alignas(16) Parameters { glm::mat4 inverseViewProjection; VkClearColorValue clearColor; };
    const Parameters parameters{glm::inverse(uniform.projCam), clearColor}; static_assert(sizeof(Parameters) == 80);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(parameters), &parameters);
    if (local) vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 80, 16, &mContacts->localParams);
    vkCmdDraw(cmd, 3, 1, 0, 0); vkCmdEndRendering(cmd);
    if (giSource.image)
        Barrier(cmd, giSource.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Barrier(cmd, normal.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    Barrier(cmd, depth.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
    for (const auto image : {color.image, bright.image}) Barrier(cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}
}

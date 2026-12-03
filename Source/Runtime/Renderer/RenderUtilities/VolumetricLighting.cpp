#include "VolumetricLighting.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../../UserState/RenderSettings.hpp"
#include "../FrameGraphCapture.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <span>

namespace {
constexpr auto kHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkImageSubresourceRange kColorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
constexpr VkImageSubresourceRange kDepthRange{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
constexpr uint32_t kSpotLayer = kCascadeCount - 1;
constexpr VkImageSubresourceRange kDirectionalCascades{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, kSpotLayer};
constexpr VkImageSubresourceRange kSpotDepth{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, kSpotLayer, 1};
constexpr auto kColorOutput = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
constexpr auto kColorWrite = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
constexpr auto kFragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto kSampleRead = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
constexpr auto kCopy = VK_PIPELINE_STAGE_2_COPY_BIT;
constexpr auto kCopyRead = VK_ACCESS_2_TRANSFER_READ_BIT;
constexpr auto kCopyWrite = VK_ACCESS_2_TRANSFER_WRITE_BIT;
constexpr auto kColorAttachment = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr auto kSampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto kCopySource = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
constexpr auto kCopyDestination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

struct alignas(16) Parameters {
    glm::mat4 inverseViewProjection;
    glm::vec4 cameraPosition;
    glm::vec4 medium;   // Density, scattering strength, anisotropy, maximum distance.
    glm::vec4 controls; // Steps, editor backdrop, spot light mask, padding.
};
static_assert(sizeof(Parameters) == 112);
static_assert(engine::MAX_LIGHTS <= 24); // All mask bits must survive conversion to float.

struct ActiveSpots {
    uint32_t mask = 0;
    bool samplesShadow = false;
};

ActiveSpots FindActiveSpots(const glsl::SceneUniform& scene) {
    ActiveSpots result;
    const uint32_t lightCount = std::min(scene.lightCount, engine::MAX_LIGHTS);
    for (uint32_t i = 0; i < lightCount; ++i) {
        const auto& light = scene.lights[i];
        if (light.position.w != float(engine::LightType::Spot) || light.color.a <= 0.0f ||
            std::max({light.color.r, light.color.g, light.color.b}) <= 0.0f || light.direction.w <= 0.0f)
            continue;
        result.mask |= uint32_t(1) << i;
        result.samplesShadow |= light.params.w == 2.0f;
    }
    return result;
}

bool HasDirectionalLight(const glsl::SceneUniform& scene) {
    const glm::vec3 towardSun(scene.lightPos);
    return scene.lightColor.w > 0.0f && glm::dot(towardSun, towardSun) > 0.001f;
}

void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("{} failed ({})", what, int(result));
}

VkImageMemoryBarrier2 ImageBarrier(VkImage image, VkPipelineStageFlags2 sourceStage, VkAccessFlags2 sourceAccess,
    VkImageLayout before, VkPipelineStageFlags2 targetStage, VkAccessFlags2 targetAccess, VkImageLayout after,
    VkImageSubresourceRange range = kColorRange) {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = sourceStage;
    barrier.srcAccessMask = sourceAccess;
    barrier.dstStageMask = targetStage;
    barrier.dstAccessMask = targetAccess;
    barrier.oldLayout = before;
    barrier.newLayout = after;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = range;
    return barrier;
}

void Sync(VkCommandBuffer cmd, std::span<const VkImageMemoryBarrier2> barriers) {
    // Ray marching and reconstruction sample other pixels and resolutions.
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = uint32_t(barriers.size());
    dependency.pImageMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(cmd, &dependency);
}

void Draw(VkCommandBuffer cmd, VkPipelineLayout layout, VkPipeline pipeline, VkDescriptorSet scene,
    VkDescriptorSet volume, VkImageView target, VkExtent2D extent, const Parameters& parameters) {
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = target;
    attachment.imageLayout = kColorAttachment;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const VkRect2D scissor{{}, extent};
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.renderArea = scissor;
    info.layerCount = info.colorAttachmentCount = 1;
    info.pColorAttachments = &attachment;
    const VkDescriptorSet sets[]{scene, volume};
    vkCmdBeginRendering(cmd, &info);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(parameters), &parameters);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}
}

namespace engine {
bool VolumetricLighting::HasLights(const glsl::SceneUniform& scene) {
    return HasDirectionalLight(scene) || FindActiveSpots(scene).mask != 0;
}

bool VolumetricLighting::NeedsConfigure(VkImageView depth) const {
    return !mSet || mSceneDepth.view != depth;
}

void VolumetricLighting::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    VkDescriptorSetLayout sceneLayout, VkExtent2D extent, const ImageAndView& sceneColor, const ImageAndView& sceneDepth) {
    assert(extent.width > 0 && extent.height > 0);
    if (!mSetLayout.handle) {
        std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = uint32_t(bindings.size());
        setInfo.pBindings = bindings.data();
        VkDescriptorSetLayout setLayout{};
        Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &setLayout), "Volumetric lighting descriptor layout");
        mSetLayout = lut::DescriptorSetLayout(window.device, setLayout);

        const VkDescriptorSetLayout layouts[]{sceneLayout, setLayout};
        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Parameters)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 2;
        layoutInfo.pSetLayouts = layouts;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "Volumetric lighting pipeline layout");
        mLayout = lut::PipelineLayout(window.device, layout);
        mIntegrate = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/volumetric_integrate.frag.spv", kHdrFormat);
        mComposite = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/volumetric_composite.frag.spv", kHdrFormat);

        // No hardware interpolation is needed for depth-aware reconstruction.
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.minFilter = samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler{};
        Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "Volumetric lighting sampler");
        mSampler = lut::Sampler(window.device, sampler);

        const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, uint32_t(bindings.size())};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &poolSize;
        VkDescriptorPool pool{};
        Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "Volumetric lighting descriptor pool");
        mPool = lut::DescriptorPool(window.device, pool);
        VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocation.descriptorPool = pool;
        allocation.descriptorSetCount = 1;
        allocation.pSetLayouts = &setLayout;
        Check(vkAllocateDescriptorSets(window.device, &allocation, &mSet), "Volumetric lighting descriptor set");
    }

    mSceneColor = sceneColor;
    mSceneDepth = sceneDepth;
    mExtent = extent;
    mHalfExtent = {(mExtent.width + 1) / 2, (mExtent.height + 1) / 2};
    mScattering = create_offscreen_buffer(window, allocator, mHalfExtent);
    const VkImageView views[]{sceneDepth.view, sceneColor.view, mScattering.view};
    std::array<VkDescriptorImageInfo, 3> images{};
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (uint32_t i = 0; i < writes.size(); ++i) {
        images[i] = {mSampler.handle, views[i], kSampled};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = mSet;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(window.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
}

void VolumetricLighting::Record(VkCommandBuffer cmd, VkDescriptorSet sceneSet, const glsl::SceneUniform& uniform,
    const VolumetricLightingSettings& settings, const ImageAndView& hdrScratch, VkImage shadowMap,
    VkImageLayout depthLayout, bool editorBackdrop, FrameGraph* frameGraph) const {
    assert(mSet && hdrScratch.view);
    using Access = FrameGraph::Access;
    FrameGraphCapture graph(frameGraph);
    graph.Image(mScattering.image, "Volumetric scattering and ray depth", mHalfExtent);

    const auto spots = FindActiveSpots(uniform);
    const Parameters pc{glm::inverse(uniform.projCam), uniform.cameraPos,
        {std::clamp(settings.density, 0.0f, settings.kMaxDensity),
            std::clamp(settings.scatteringStrength, 0.0f, settings.kMaxScatteringStrength),
            std::clamp(settings.anisotropy, settings.kMinAnisotropy, settings.kMaxAnisotropy),
            std::clamp(settings.maxDistance, settings.kMinDistance, settings.kMaxDistance)},
        {float(std::clamp(settings.stepCount, settings.kMinSteps, settings.kMaxSteps)), editorBackdrop ? 1.0f : 0.0f, float(spots.mask), 0.0f}};

    graph.Pass("Volumetric lighting integration", "HDR composition");
    graph.Use(mSceneDepth.image, Access::Sample);
    graph.Use(mScattering.image, Access::Color);
    std::array<VkImageMemoryBarrier2, 4> integrationBarriers{
        ImageBarrier(mSceneDepth.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            depthLayout, kFragment, kSampleRead, kSampled, kDepthRange),
        ImageBarrier(mScattering.image, kFragment, kSampleRead, VK_IMAGE_LAYOUT_UNDEFINED,
            kColorOutput, kColorWrite, kColorAttachment)
    };
    std::size_t barrierCount = 2;
    if (uniform.directionalShadow.raster.z >= 0.5f) {
        for (uint32_t layer = 0; layer < kDirectionalCascades.layerCount; ++layer)
            graph.Use(shadowMap, Access::Sample, layer);
        integrationBarriers[barrierCount++] = ImageBarrier(shadowMap, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, kFragment, kSampleRead,
            VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, kDirectionalCascades);
    }
    if (spots.samplesShadow) {
        graph.Use(shadowMap, Access::Sample, kSpotLayer);
        integrationBarriers[barrierCount++] = ImageBarrier(shadowMap, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, kFragment, kSampleRead,
            VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, kSpotDepth);
    }
    Sync(cmd, {integrationBarriers.data(), barrierCount});
    Draw(cmd, mLayout.handle, mIntegrate.handle, sceneSet, mSet, mScattering.view, mHalfExtent, pc);

    graph.Pass("Volumetric lighting composite", "HDR composition");
    graph.Use(mSceneColor.image, Access::Sample);
    graph.Use(mSceneDepth.image, Access::Sample);
    graph.Use(mScattering.image, Access::Sample);
    graph.Use(hdrScratch.image, Access::Color);
    const VkImageMemoryBarrier2 compositeBarriers[]{
        ImageBarrier(mScattering.image, kColorOutput, kColorWrite, kColorAttachment, kFragment, kSampleRead, kSampled),
        ImageBarrier(mSceneColor.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            kColorAttachment, kFragment, kSampleRead, kSampled),
        ImageBarrier(hdrScratch.image, kCopy, kCopyRead, kCopySource, kColorOutput, kColorWrite, kColorAttachment)
    };
    Sync(cmd, compositeBarriers);
    Draw(cmd, mLayout.handle, mComposite.handle, sceneSet, mSet, hdrScratch.view, mExtent, pc);

    graph.Pass("Copy volumetric lighting to scene", "Transfer");
    graph.Use(hdrScratch.image, Access::CopySource);
    graph.Use(mSceneColor.image, Access::CopyDestination);
    const VkImageMemoryBarrier2 copyBarriers[]{
        ImageBarrier(hdrScratch.image, kColorOutput, kColorWrite, kColorAttachment, kCopy, kCopyRead, kCopySource),
        ImageBarrier(mSceneColor.image, kFragment, kSampleRead, kSampled, kCopy, kCopyWrite, kCopyDestination)
    };
    Sync(cmd, copyBarriers);
    VkImageCopy copy{};
    copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.extent = {mExtent.width, mExtent.height, 1};
    vkCmdCopyImage(cmd, hdrScratch.image, kCopySource, mSceneColor.image, kCopyDestination, 1, &copy);

    const VkImageMemoryBarrier2 restoreBarriers[]{
        ImageBarrier(mSceneColor.image, kCopy, kCopyWrite, kCopyDestination, kColorOutput,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | kColorWrite, kColorAttachment),
        ImageBarrier(mSceneDepth.image, kFragment, kSampleRead, kSampled,
            kFragment | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            kSampleRead | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT, depthLayout, kDepthRange)
    };
    Sync(cmd, restoreBarriers);
}

void VolumetricLighting::Shutdown() {
    mPool = {};
    mSet = {};
    mScattering = {};
    mSampler = {};
    mIntegrate = {};
    mComposite = {};
    mLayout = {};
    mSetLayout = {};
    mSceneColor = {};
    mSceneDepth = {};
    mExtent = {};
    mHalfExtent = {};
}
}

#include "SceneScanCapture.hpp"

#include "setup.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/synch.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <vector>

namespace engine {
namespace {

constexpr VkFormat kAlbedoFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto kSampledLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto kColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr auto kDepthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
constexpr VkImageSubresourceRange kDepthRange{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
constexpr auto kDepthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
constexpr VkDeviceSize kPointSize = sizeof(glm::vec4) * 2;

struct alignas(16) CaptureParameters {
    glm::mat4 inverseViewProjection;
    glm::vec4 originAndRange;
    uint32_t firstPoint;
    uint32_t phase;
    uint32_t pointStyle;
    uint32_t sampleCount;
    VkExtent2D sampleExtent;
    uint32_t colorSrgbEncoded;
    uint32_t tileSize;
    uint32_t scanTemplate;
    float centerDensity;
};
static_assert(offsetof(CaptureParameters, originAndRange) == 64);
static_assert(offsetof(CaptureParameters, phase) == 84);
static_assert(offsetof(CaptureParameters, pointStyle) == 88);
static_assert(offsetof(CaptureParameters, sampleCount) == 92);
static_assert(offsetof(CaptureParameters, sampleExtent) == 96);
static_assert(offsetof(CaptureParameters, colorSrgbEncoded) == 104);
static_assert(offsetof(CaptureParameters, tileSize) == 108);
static_assert(offsetof(CaptureParameters, scanTemplate) == 112);
static_assert(offsetof(CaptureParameters, centerDensity) == 116);
static_assert(sizeof(CaptureParameters) <= 128);

void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw labut2::Error("Scene scanner: {} failed ({})", operation, int(result));
}

void WriteCaptureSet(VkDevice device, VkDescriptorSet set, VkSampler sampler, VkBuffer points,
    VkImageView colorView, VkImageView depthView, VkImageLayout depthLayout) {
    const VkDescriptorImageInfo color{sampler, colorView, kSampledLayout};
    const VkDescriptorImageInfo depth{sampler, depthView, depthLayout};
    const VkDescriptorBufferInfo output{points, 0, VK_WHOLE_SIZE};
    const VkWriteDescriptorSet writes[]{
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &color},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &depth},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &output}
    };
    vkUpdateDescriptorSets(device, uint32_t(std::size(writes)), writes, 0, nullptr);
}

} // namespace

bool SceneScanCapture::Configure(const labut2::VulkanWindow& window, const labut2::Allocator& allocator,
    VkPipelineLayout rigidLayout, VkPipelineLayout skinnedLayout, std::size_t frameSlots) {
    if (mCapture.handle) return true;
    if (mUnsupported) return false;
    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(window.physicalDevice, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(window.physicalDevice, &familyCount, families.data());
    if (window.graphicsFamilyIndex >= familyCount ||
        !(families[window.graphicsFamilyIndex].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
        mUnsupported = true;
        return false;
    }

    mAlbedo = create_offscreen_buffer(window, allocator, Extent(), 0, kAlbedoFormat);
    mDepth = create_depth_buffer(window, allocator, Extent());
    mPoints = labut2::create_buffer(allocator, Capacity() * kPointSize,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
    mRigid = create_debug_pipeline(window, rigidLayout, cfg::kDebugVertShaderPath, cfg::kDebugAlbedoFragShaderPath, kAlbedoFormat);
    mSkinned = create_debug_pipeline(window, skinnedLayout, cfg::kDebugVertShaderPath, cfg::kDebugAlbedoFragShaderPath, kAlbedoFormat, true);

    constexpr VkDescriptorSetLayoutBinding bindings[]{
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}
    };
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = uint32_t(std::size(bindings));
    setInfo.pBindings = bindings;
    VkDescriptorSetLayout setLayout{};
    Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &setLayout), "descriptor set layout");
    mSetLayout = labut2::DescriptorSetLayout(window.device, setLayout);

    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler{};
    Check(vkCreateSampler(window.device, &samplerInfo, nullptr, &sampler), "sampler");
    mSampler = labut2::Sampler(window.device, sampler);

    const uint32_t setCount = 1 + uint32_t(frameSlots);
    const VkDescriptorPoolSize poolSizes[]{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * setCount},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, setCount}
    };
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = setCount;
    poolInfo.poolSizeCount = uint32_t(std::size(poolSizes));
    poolInfo.pPoolSizes = poolSizes;
    VkDescriptorPool pool{};
    Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "descriptor pool");
    mPool = labut2::DescriptorPool(window.device, pool);
    mProbeSet = labut2::alloc_desc_set(window, mPool.handle, setLayout);
    WriteCaptureSet(window.device, mProbeSet, sampler, mPoints.buffer, mAlbedo.view, mDepth.view, kSampledLayout);
    mLitSets.resize(frameSlots);
    for (auto& set : mLitSets) set = labut2::alloc_desc_set(window, mPool.handle, setLayout);

    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CaptureParameters)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &push;
    VkPipelineLayout layout{};
    Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "compute pipeline layout");
    mCaptureLayout = labut2::PipelineLayout(window.device, layout);

    const auto code = labut2::load_file_u32("Assets/Shaders/spirv/scene_scan_capture.comp.spv");
    VkShaderModuleCreateInfo shaderInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    shaderInfo.codeSize = code.size() * sizeof(uint32_t);
    shaderInfo.pCode = code.data();
    VkShaderModule shader{};
    Check(vkCreateShaderModule(window.device, &shaderInfo, nullptr, &shader), "compute shader module");
    const labut2::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule> shaderModule(window.device, shader);
    VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipelineInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main"};
    pipelineInfo.layout = layout;
    VkPipeline pipeline{};
    Check(vkCreateComputePipelines(window.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline), "compute pipeline");
    mCapture = labut2::Pipeline(window.device, pipeline);
    mDevice = window.device;
    return true;
}

void SceneScanCapture::Shutdown() {
    mCapture = {};
    mSkinned = {};
    mRigid = {};
    mPool = {};
    mSampler = {};
    mCaptureLayout = {};
    mSetLayout = {};
    mPoints = {};
    mDepth = {};
    mAlbedo = {};
    mProbeSet = VK_NULL_HANDLE;
    mLitSets.clear();
    mDevice = VK_NULL_HANDLE;
    mProbeInitialized = mUnsupported = false;
    Clear();
}

void SceneScanCapture::Record(VkCommandBuffer cmd, const glm::mat4& inverseViewProjection, const glm::vec3& origin,
    FrameGraph* frameGraph, const std::function<void(VkPipeline, VkPipeline)>& drawGeometry) {
    if (!mCapture.handle) return;

    FrameGraphCapture graph(frameGraph);
    using Access = FrameGraphCapture::Access;
    graph.Image(mAlbedo.image, "Scan probe albedo", Extent(), kAlbedoFormat);
    graph.Image(mDepth.image, "Scan probe depth", Extent(), cfg::kDepthFormat);
    graph.Pass("Laser scanner / albedo probe", "Scene scanner");
    graph.Viewport(Extent());
    graph.Use(mAlbedo.image, Access::Color);
    graph.Use(mDepth.image, Access::Depth);

    constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    constexpr auto sampleRead = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    constexpr auto colorWrite = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    constexpr auto depthWrite = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto colorStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    const auto oldLayout = mProbeInitialized ? kSampledLayout : VK_IMAGE_LAYOUT_UNDEFINED;
    const auto oldStage = mProbeInitialized ? compute : VK_PIPELINE_STAGE_2_NONE;
    const auto oldAccess = mProbeInitialized ? sampleRead : VK_ACCESS_2_NONE;
    labut2::image_barrier(cmd, mAlbedo.image, oldStage, oldAccess, oldLayout, colorStage, colorWrite, kColorLayout);
    labut2::image_barrier(cmd, mDepth.image, oldStage, oldAccess, oldLayout,
        kDepthStages, depthWrite | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT, kDepthLayout, kDepthRange);

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = mAlbedo.view;
    color.imageLayout = kColorLayout;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = mDepth.view;
    depth.imageLayout = kDepthLayout;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = Extent();
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = &depth;
    const VkViewport viewport{0.0f, 0.0f, float(Extent().width), float(Extent().height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, Extent()};
    vkCmdBeginRendering(cmd, &rendering);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    drawGeometry(mRigid.handle, mSkinned.handle);
    vkCmdEndRendering(cmd);

    labut2::image_barrier(cmd, mAlbedo.image, colorStage, colorWrite, kColorLayout, compute, sampleRead, kSampledLayout);
    labut2::image_barrier(cmd, mDepth.image, kDepthStages, depthWrite, kDepthLayout, compute, sampleRead, kSampledLayout, kDepthRange);
    mProbeInitialized = true;
    Dispatch(cmd, inverseViewProjection, origin, frameGraph, mProbeSet, mAlbedo.image, mDepth.image,
        kProbeTileSize, kReturnsPerCapture, false, false);
}

void SceneScanCapture::RecordLit(VkCommandBuffer cmd, const glm::mat4& inverseViewProjection, const glm::vec3& origin,
    FrameGraph* frameGraph, std::size_t frameSlot, const ImageAndView& color, const ImageAndView& depth,
    bool colorSrgbEncoded, const SceneScannerSettings& settings) {
    if (!mCapture.handle || frameSlot >= mLitSets.size() || !color.view || !depth.view) return;
    const auto set = mLitSets[frameSlot];
    WriteCaptureSet(mDevice, set, mSampler.handle, mPoints.buffer, color.view, depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    const auto sampleCount = uint32_t(std::clamp(settings.gaussianSampleCount,
        SceneScannerSettings::MinGaussianSampleCount, SceneScannerSettings::MaxGaussianSampleCount));
    const auto tileSize = uint32_t(std::ceil(std::sqrt(double(sampleCount) / kReturnsPerCapture)));
    const float centerDensity = std::isfinite(settings.gaussianCenterDensity)
        ? std::clamp(settings.gaussianCenterDensity, SceneScannerSettings::MinGaussianCenterDensity,
            SceneScannerSettings::MaxGaussianCenterDensity)
        : SceneScannerSettings::DefaultGaussianCenterDensity;
    Dispatch(cmd, inverseViewProjection, origin, frameGraph, set, color.image, depth.image,
        tileSize, sampleCount, true, colorSrgbEncoded, settings.gaussianScanTemplate, centerDensity);
}

void SceneScanCapture::Dispatch(VkCommandBuffer cmd, const glm::mat4& inverseViewProjection, const glm::vec3& origin,
    FrameGraph* frameGraph, VkDescriptorSet set, VkImage color, VkImage depth, uint32_t tileSize, uint32_t sampleCount,
    bool gaussian, bool colorSrgbEncoded, GaussianScanTemplate scanTemplate, float centerDensity) {
    const VkExtent2D sampleExtent{kTileGrid.width * tileSize, kTileGrid.height * tileSize};
    FrameGraphCapture graph(frameGraph);
    graph.Pass("Laser scanner / capture points", "Scene scanner");
    graph.Viewport(sampleExtent);
    graph.Use(color, FrameGraphCapture::Access::Sample);
    graph.Use(depth, FrameGraphCapture::Access::Sample);

    constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    constexpr auto vertexRead = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    constexpr auto vertexInput = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT;
    constexpr auto storageWrite = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    const uint32_t tailCount = std::min(sampleCount, Capacity() - mNext);
    const uint32_t wrapCount = sampleCount - tailCount;
    const auto barrierWrittenRanges = [&](VkPipelineStageFlags2 srcStages, VkAccessFlags2 srcAccess,
        VkPipelineStageFlags2 dstStages, VkAccessFlags2 dstAccess) {
        labut2::buffer_barrier(cmd, mPoints.buffer, srcStages, srcAccess, dstStages, dstAccess,
            tailCount * kPointSize, mNext * kPointSize);
        if (wrapCount) {
            labut2::buffer_barrier(cmd, mPoints.buffer, srcStages, srcAccess, dstStages, dstAccess, wrapCount * kPointSize, 0);
        }
    };
    barrierWrittenRanges(compute | vertexInput, storageWrite | vertexRead, compute, storageWrite);

    const CaptureParameters parameters{inverseViewProjection, glm::vec4(origin, MaxRange()), mNext, mPhase,
        gaussian ? 2u : 1u, sampleCount, sampleExtent, uint32_t(colorSrgbEncoded), tileSize, uint32_t(scanTemplate), centerDensity};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mCapture.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mCaptureLayout.handle, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, mCaptureLayout.handle, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(parameters), &parameters);
    vkCmdDispatch(cmd, (sampleCount + 63) / 64, 1, 1);
    barrierWrittenRanges(compute, storageWrite, vertexInput, vertexRead);

    mLatestFirst = mNext;
    mLatestCount = sampleCount;
    if (gaussian || (HasGaussian() && sampleCount > Capacity() - mCount)) ++mGaussianRevision;
    mNext = (mNext + sampleCount) % Capacity();
    mCount = std::min(Capacity(), mCount + sampleCount);
    mGaussianAge = gaussian ? 0 : std::min(Capacity(), mGaussianAge + sampleCount);
    mRoundAge = gaussian ? std::min(Capacity(), mRoundAge + sampleCount) : 0;
    if (!gaussian) ++mPhase;
}

} // namespace engine

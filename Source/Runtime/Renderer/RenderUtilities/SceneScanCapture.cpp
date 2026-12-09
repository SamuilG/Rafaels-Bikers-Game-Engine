#include "SceneScanCapture.hpp"

#include "setup.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/synch.hpp"
#include <algorithm>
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
};
static_assert(offsetof(CaptureParameters, originAndRange) == 64);
static_assert(offsetof(CaptureParameters, phase) == 84);
static_assert(offsetof(CaptureParameters, pointStyle) == 88);
static_assert(offsetof(CaptureParameters, sampleCount) == 92);

void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw labut2::Error("Scene scanner: {} failed ({})", operation, int(result));
}

} // namespace

bool SceneScanCapture::Configure(const labut2::VulkanWindow& window, const labut2::Allocator& allocator,
    VkPipelineLayout rigidLayout, VkPipelineLayout skinnedLayout) {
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

    constexpr VkDescriptorPoolSize poolSizes[]{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}
    };
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = uint32_t(std::size(poolSizes));
    poolInfo.pPoolSizes = poolSizes;
    VkDescriptorPool pool{};
    Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "descriptor pool");
    mPool = labut2::DescriptorPool(window.device, pool);
    mSet = labut2::alloc_desc_set(window, mPool.handle, setLayout);
    const VkDescriptorImageInfo albedo{sampler, mAlbedo.view, kSampledLayout};
    const VkDescriptorImageInfo depth{sampler, mDepth.view, kSampledLayout};
    const VkDescriptorBufferInfo points{mPoints.buffer, 0, VK_WHOLE_SIZE};
    const VkWriteDescriptorSet writes[]{
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, mSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &albedo},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, mSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &depth},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, mSet, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &points}
    };
    vkUpdateDescriptorSets(window.device, uint32_t(std::size(writes)), writes, 0, nullptr);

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
    mSet = VK_NULL_HANDLE;
    mProbeInitialized = mUnsupported = false;
    Clear();
}

void SceneScanCapture::Record(VkCommandBuffer cmd, const glm::mat4& inverseViewProjection, const glm::vec3& origin,
    FrameGraph* frameGraph, const std::function<void(VkPipeline, VkPipeline)>& drawGeometry, bool gaussian) {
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

    graph.Pass("Laser scanner / capture points", "Scene scanner");
    graph.Use(mAlbedo.image, Access::Sample);
    graph.Use(mDepth.image, Access::Sample);
    labut2::image_barrier(cmd, mAlbedo.image, colorStage, colorWrite, kColorLayout, compute, sampleRead, kSampledLayout);
    labut2::image_barrier(cmd, mDepth.image, kDepthStages, depthWrite, kDepthLayout, compute, sampleRead, kSampledLayout, kDepthRange);

    constexpr auto vertexRead = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    constexpr auto vertexInput = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT;
    constexpr auto storageWrite = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    const uint32_t sampleCount = gaussian ? kDenseReturns : kReturnsPerCapture;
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

    constexpr float maxRange = 100.0f;
    const CaptureParameters parameters{inverseViewProjection, glm::vec4(origin, maxRange), mNext, mPhase,
        gaussian ? 2u : 1u, sampleCount};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mCapture.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mCaptureLayout.handle, 0, 1, &mSet, 0, nullptr);
    vkCmdPushConstants(cmd, mCaptureLayout.handle, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(parameters), &parameters);
    vkCmdDispatch(cmd, (sampleCount + 63) / 64, 1, 1);
    barrierWrittenRanges(compute, storageWrite, vertexInput, vertexRead);

    mProbeInitialized = true;
    mLatestFirst = mNext;
    mLatestCount = sampleCount;
    mNext = (mNext + sampleCount) % Capacity();
    mCount = std::min(Capacity(), mCount + sampleCount);
    if (!gaussian) ++mPhase;
}

} // namespace engine

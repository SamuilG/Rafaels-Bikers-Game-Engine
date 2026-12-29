#include "RestrictedPlayerDepth.hpp"

#include "AntiAliasing.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/synch.hpp"
#include <cassert>
#include <utility>

namespace engine {
namespace {

constexpr auto kDepthAttachment = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
constexpr auto kDepthReadOnly = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
constexpr VkImageSubresourceRange kDepthRange{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
constexpr auto kDepthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
constexpr auto kReadStages = kDepthStages | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
constexpr auto kReadAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
constexpr auto kWriteAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

labut2::Pipeline CreatePlayerDepthPipeline(VkDevice device, VkPipelineLayout layout,
    VkSampleCountFlagBits sampleCount, bool skinned) {
    const auto vert = labut2::load_file_u32(skinned ? cfg::kSkinnedVertShaderPath : cfg::kVertShaderPath);
    const auto frag = labut2::load_file_u32("Assets/Shaders/spirv/restricted_player_depth.frag.spv");
    const VkShaderModuleCreateInfo code[]{
        {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, vert.size() * sizeof(uint32_t), vert.data()},
        {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, frag.size() * sizeof(uint32_t), frag.data()}
    };
    const VkPipelineShaderStageCreateInfo stages[]{
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &code[0], 0, VK_SHADER_STAGE_VERTEX_BIT,
            VK_NULL_HANDLE, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &code[1], 0, VK_SHADER_STAGE_FRAGMENT_BIT,
            VK_NULL_HANDLE, "main"}
    };

    constexpr VkVertexInputBindingDescription bindings[]{
        {0, 3 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX},
        {1, 2 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX},
        {2, 3 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX},
        {3, 4 * sizeof(uint32_t), VK_VERTEX_INPUT_RATE_VERTEX},
        {4, 4 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX}
    };
    constexpr VkVertexInputAttributeDescription attributes[]{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 1, VK_FORMAT_R32G32_SFLOAT, 0},
        {2, 2, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {3, 3, VK_FORMAT_R32G32B32A32_UINT, 0},
        {4, 4, VK_FORMAT_R32G32B32A32_SFLOAT, 0}
    };
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount = input.vertexAttributeDescriptionCount = skinned ? 5u : 3u;
    input.pVertexBindingDescriptions = bindings;
    input.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = skinned ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = sampleCount;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    constexpr VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;

    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.depthAttachmentFormat = cfg::kDepthFormat;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout;

    VkPipeline result{};
    const auto status = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &result);
    if (status != VK_SUCCESS) throw labut2::Error("Restricted player depth pipeline creation failed ({})", int(status));
    return labut2::Pipeline(device, result);
}

} // namespace

bool RestrictedPlayerDepth::NeedsConfigure(VkExtent2D extent, VkSampleCountFlagBits samples) const {
    return !mDepth.image || extent.width != mExtent.width || extent.height != mExtent.height || samples != mSamples;
}

void RestrictedPlayerDepth::Configure(const labut2::VulkanWindow& window, const labut2::Allocator& allocator,
    VkExtent2D extent, VkPipelineLayout rigidLayout, VkPipelineLayout skinnedLayout, VkSampleCountFlagBits samples) {
    assert(extent.width > 0 && extent.height > 0);
    if (!mRigid.handle || mSamples != samples) {
        auto rigid = CreatePlayerDepthPipeline(window.device, rigidLayout, samples, false);
        auto skinned = CreatePlayerDepthPipeline(window.device, skinnedLayout, samples, true);
        mRigid = std::move(rigid);
        mSkinned = std::move(skinned);
        mSamples = samples;
    }
    if (!mDepth.image || extent.width != mExtent.width || extent.height != mExtent.height) {
        mDepth = create_depth_buffer(window, allocator, extent);
        mExtent = extent;
        mHasContents = false;
    }
}

void RestrictedPlayerDepth::Shutdown() {
    mSkinned = {};
    mRigid = {};
    mDepth = {};
    mExtent = {};
    mSamples = VK_SAMPLE_COUNT_1_BIT;
    mHasContents = false;
}

void RestrictedPlayerDepth::Record(VkCommandBuffer cmd, FrameGraph* frameGraph,
    const std::function<void(VkPipeline, VkPipeline)>& drawGeometry, const MsaaTargets* msaa, bool scanner) {
    assert(mDepth.image && mRigid.handle && mSkinned.handle);
    const bool multisampled = msaa && msaa->samples != VK_SAMPLE_COUNT_1_BIT;
    assert(mSamples == (multisampled ? msaa->samples : VK_SAMPLE_COUNT_1_BIT));
    FrameGraphCapture graph(frameGraph);
    graph.Image(mDepth.image, scanner ? "Scanner terrain depth" : "Player-only depth", mExtent, cfg::kDepthFormat);
    graph.Pass(scanner ? "Capture scanner terrain" : "Restricted player depth", "Post process");
    graph.Viewport(mExtent);
    graph.Use(mDepth.image, multisampled ? FrameGraphCapture::Access::Resolve : FrameGraphCapture::Access::Depth);
    if (multisampled) graph.Use(msaa->depth.image, FrameGraphCapture::Access::Depth);

    // The resolved depth is written at color attachment output, including for D32.
    const auto writeStages = multisampled ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : kDepthStages;
    const auto writeAccess = multisampled ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : kWriteAccess;

    labut2::image_barrier(cmd, mDepth.image, mHasContents ? kReadStages : VK_PIPELINE_STAGE_2_NONE,
        mHasContents ? kReadAccess : VK_ACCESS_2_NONE, mHasContents ? kDepthReadOnly : VK_IMAGE_LAYOUT_UNDEFINED,
        writeStages, writeAccess, kDepthAttachment, kDepthRange);

    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = mDepth.view;
    depth.imageLayout = kDepthAttachment;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = {1.0f, 0};
    if (multisampled) msaa->AttachDepth(cmd, depth);
    const VkRect2D scissor{{}, mExtent};
    const VkViewport viewport{0.0f, 0.0f, float(mExtent.width), float(mExtent.height), 0.0f, 1.0f};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = scissor;
    rendering.layerCount = 1;
    rendering.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &rendering);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    drawGeometry(mRigid.handle, mSkinned.handle);
    vkCmdEndRendering(cmd);

    labut2::image_barrier(cmd, mDepth.image, writeStages, writeAccess,
        kDepthAttachment, kReadStages, kReadAccess, kDepthReadOnly, kDepthRange);
    mHasContents = true;
}

} // namespace engine

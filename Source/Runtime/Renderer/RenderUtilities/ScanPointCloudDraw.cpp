#include "ScanPointCloudDraw.hpp"
#include "setup.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/load.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

namespace {

using Shader = labut2::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule>;

constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr float kRestrictedBillboardReferenceRadius = 1.8f;
constexpr float kRestrictedBillboardReferenceScale = 1.2f;

enum class DrawMode : uint32_t {
    Backdrop, Points, Beam, Gaussian, Captured, CapturedRestricted,
    CapturedRound, CapturedRestrictedRound, AccumulateGaussian, AccumulateRestrictedGaussian
};

struct DrawParameters {
    glm::mat4 clipFromWorld;
    glm::vec4 beamOrigin;
    glm::vec2 invExtent;
    uint32_t srgbOutput;
    DrawMode mode;
    float restrictedMinRadiusPixels;
    float restrictedBillboardScale;
};
static_assert(offsetof(DrawParameters, restrictedMinRadiusPixels) == 96);
static_assert(offsetof(DrawParameters, restrictedBillboardScale) == 100);
static_assert(sizeof(DrawParameters) <= 128 && sizeof(DrawParameters) % 4 == 0);

void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw labut2::Error("{} failed ({})", operation, int(result));
}

Shader LoadShader(VkDevice device, const char* path) {
    const auto code = labut2::load_file_u32(path);
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.size() * sizeof(uint32_t);
    info.pCode = code.data();
    VkShaderModule module{};
    Check(vkCreateShaderModule(device, &info, nullptr, &module), "Scan overlay shader");
    return Shader(device, module);
}

void BindScanGeometry(VkCommandBuffer cmd, VkPipeline pipeline, VkBuffer points, VkExtent2D extent) {
    const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &points, &offset);
}

DrawParameters ScanDrawParameters(const glm::mat4& clipFromWorld, VkExtent2D extent, bool srgbOutput,
    const glm::vec3& beamOrigin, DrawMode mode, float restrictedMinRadiusPixels) {
    constexpr auto defaultRadius = engine::SceneScannerSettings::DefaultRestrictedMinRadiusPixels;
    const float radius = std::clamp(std::isfinite(restrictedMinRadiusPixels) ? restrictedMinRadiusPixels : defaultRadius,
        engine::SceneScannerSettings::MinRestrictedMinRadiusPixels, engine::SceneScannerSettings::MaxRestrictedMinRadiusPixels);
    return {clipFromWorld, glm::vec4(beamOrigin, 1.0f),
        {1.0f / float(extent.width), 1.0f / float(extent.height)}, uint32_t(srgbOutput), mode,
        radius, kRestrictedBillboardReferenceScale * (radius / kRestrictedBillboardReferenceRadius)};
}

} // namespace

namespace engine {

void ScanPointCloudDraw::Configure(const labut2::VulkanContext& context, VkFormat colorFormat, bool gaussianAccumulation) {
    if (mSceneDepthPipeline.handle && mUnoccludedPipeline.handle && mColorFormat == colorFormat &&
        (!gaussianAccumulation || mGaussianAccumulationPipeline.handle)) return;
    const VkDevice device = context.device;

    if (!mLayout.handle) {
        const VkPushConstantRange push{kPushStages, 0, sizeof(DrawParameters)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(device, &info, nullptr, &layout), "Scan overlay layout");
        mLayout = labut2::PipelineLayout(device, layout);
    }

    const auto vertex = LoadShader(device, "Assets/Shaders/spirv/scan_overlay.vert.spv");
    const auto fragment = LoadShader(device, "Assets/Shaders/spirv/scan_overlay.frag.spv");
    VkPipelineShaderStageCreateInfo shaders[2]{};
    shaders[0].sType = shaders[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shaders[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    shaders[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    shaders[0].module = vertex.handle;
    shaders[1].module = fragment.handle;
    shaders[0].pName = shaders[1].pName = "main";

    const VkVertexInputBindingDescription binding{0, 2 * sizeof(glm::vec4), VK_VERTEX_INPUT_RATE_INSTANCE};
    const VkVertexInputAttributeDescription attributes[]{
        {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(glm::vec4)},
    };
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount = 1;
    input.pVertexBindingDescriptions = &binding;
    input.vertexAttributeDescriptionCount = uint32_t(std::size(attributes));
    input.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState attachment{};
    attachment.blendEnable = VK_TRUE;
    attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attachment.colorBlendOp = VK_BLEND_OP_ADD;
    attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &attachment;
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = uint32_t(std::size(states));
    dynamic.pDynamicStates = states;

    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &colorFormat;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = uint32_t(std::size(shaders));
    info.pStages = shaders;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = mLayout.handle;
    auto createPipeline = [&](bool useSceneDepth) {
        depth.depthTestEnable = useSceneDepth ? VK_TRUE : VK_FALSE;
        rendering.depthAttachmentFormat = useSceneDepth ? cfg::kDepthFormat : VK_FORMAT_UNDEFINED;
        VkPipeline pipeline{};
        const auto result = vkCreateGraphicsPipelines(device, {}, 1, &info, nullptr, &pipeline);
        labut2::Pipeline owned(device, pipeline);
        Check(result, "Scan overlay pipeline");
        return owned;
    };
    auto sceneDepthPipeline = createPipeline(true);
    auto unoccludedPipeline = createPipeline(false);
    if (gaussianAccumulation && !mGaussianAccumulationPipeline.handle) {
        const auto accumulation = LoadShader(device, "Assets/Shaders/spirv/scan_gaussian_accumulate.frag.spv");
        shaders[1].module = accumulation.handle;
        constexpr auto rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendAttachmentState accumulationBlend{};
        accumulationBlend.blendEnable = VK_TRUE;
        accumulationBlend.srcColorBlendFactor = accumulationBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        accumulationBlend.srcAlphaBlendFactor = accumulationBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        accumulationBlend.colorBlendOp = accumulationBlend.alphaBlendOp = VK_BLEND_OP_ADD;
        accumulationBlend.colorWriteMask = rgba;
        auto guideBlend = accumulationBlend;
        guideBlend.colorBlendOp = guideBlend.alphaBlendOp = VK_BLEND_OP_MIN;
        const std::array accumulationAttachments{accumulationBlend, guideBlend};
        constexpr std::array accumulationFormats{VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT};
        blend.attachmentCount = uint32_t(accumulationAttachments.size());
        blend.pAttachments = accumulationAttachments.data();
        rendering.colorAttachmentCount = uint32_t(accumulationFormats.size());
        rendering.pColorAttachmentFormats = accumulationFormats.data();
        mGaussianAccumulationPipeline = createPipeline(true);
    }
    mSceneDepthPipeline = std::move(sceneDepthPipeline);
    mUnoccludedPipeline = std::move(unoccludedPipeline);
    mColorFormat = colorFormat;
}

void ScanPointCloudDraw::Shutdown() {
    mSceneDepthPipeline = {};
    mUnoccludedPipeline = {};
    mGaussianAccumulationPipeline = {};
    mLayout = {};
    mColorFormat = VK_FORMAT_UNDEFINED;
}

void ScanPointCloudDraw::Draw(VkCommandBuffer cmd, VkBuffer points, uint32_t count,
    const glm::mat4& clipFromWorld, VkExtent2D extent, bool srgbOutput, ScanPointCloudBeam beam, bool backdrop,
    ScanPointCloudDepth depth, ScanPointCloudStyle style, float restrictedMinRadiusPixels, ScanPointCloudSubset subset) const {
    const VkPipeline pipeline = depth == ScanPointCloudDepth::Unoccluded ? mUnoccludedPipeline.handle : mSceneDepthPipeline.handle;
    if (!pipeline || !points || !extent.width || !extent.height) return;

    BindScanGeometry(cmd, pipeline, points, extent);
    auto pc = ScanDrawParameters(clipFromWorld, extent, srgbOutput, beam.origin, DrawMode::Backdrop,
        restrictedMinRadiusPixels);
    if (backdrop) {
        vkCmdPushConstants(cmd, mLayout.handle, kPushStages, 0, sizeof(pc), &pc);
        vkCmdDraw(cmd, 4, 1, 0, 0);
    }

    if (beam.pointCount && beam.firstPoint < count) {
        pc.mode = DrawMode::Beam;
        vkCmdPushConstants(cmd, mLayout.handle, kPushStages, 0, sizeof(pc), &pc);
        const uint32_t beamCount = std::min(beam.pointCount, count);
        const uint32_t tailCount = std::min(beamCount, count - beam.firstPoint);
        vkCmdDraw(cmd, 4, tailCount, 0, beam.firstPoint);
        const uint32_t wrappedCount = beamCount - tailCount;
        if (wrappedCount) vkCmdDraw(cmd, 4, wrappedCount, 0, 0);
    }

    if (count && subset != ScanPointCloudSubset::BeamOnly) {
        pc.mode = DrawMode::Points;
        if (style == ScanPointCloudStyle::Gaussian) pc.mode = DrawMode::Gaussian;
        if (style == ScanPointCloudStyle::Captured)
            pc.mode = subset == ScanPointCloudSubset::RoundOnly ? DrawMode::CapturedRound : DrawMode::Captured;
        if (style == ScanPointCloudStyle::CapturedRestricted)
            pc.mode = subset == ScanPointCloudSubset::RoundOnly ? DrawMode::CapturedRestrictedRound : DrawMode::CapturedRestricted;
        vkCmdPushConstants(cmd, mLayout.handle, kPushStages, 0, sizeof(pc), &pc);
        vkCmdDraw(cmd, 4, count, 0, 0);
    }
}

void ScanPointCloudDraw::DrawGaussianAccumulation(VkCommandBuffer cmd, VkBuffer points, uint32_t count,
    const glm::mat4& clipFromWorld, VkExtent2D extent, bool restricted, float restrictedMinRadiusPixels) const {
    if (!mGaussianAccumulationPipeline.handle || !points || !count || !extent.width || !extent.height) return;
    BindScanGeometry(cmd, mGaussianAccumulationPipeline.handle, points, extent);
    const auto mode = restricted ? DrawMode::AccumulateRestrictedGaussian : DrawMode::AccumulateGaussian;
    const auto pc = ScanDrawParameters(clipFromWorld, extent, true, {}, mode, restrictedMinRadiusPixels);
    vkCmdPushConstants(cmd, mLayout.handle, kPushStages, 0, sizeof(pc), &pc);
    vkCmdDraw(cmd, 4, count, 0, 0);
}

} // namespace engine

#pragma once
#include "../../Rhi/error.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/vkobject.hpp"
#include "../../Rhi/vulkan_context.hpp"
#include <array>

namespace engine {
namespace lut = labut2;
inline lut::Pipeline CreateFullscreenEffectPipeline(const lut::VulkanContext& context, VkPipelineLayout layout,
    const char* fragment, VkFormat format, VkColorComponentFlags writeMask = 15, uint32_t targetCount = 1,
    VkFormat depthFormat = VK_FORMAT_UNDEFINED, const VkPipelineColorBlendAttachmentState* blendOverride = nullptr,
    VkFormat secondFormat = VK_FORMAT_UNDEFINED, const char* vertexPath = "Assets/Shaders/spirv/fullscreen.vert.spv",
    const VkSpecializationInfo* fragmentConstants = nullptr) {
    const auto check = [](VkResult result, const char* what) {
        if (result != VK_SUCCESS) throw lut::Error("{} failed ({})", what, int(result));
    };
    using Shader = lut::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule>;
    std::array<Shader, 2> modules;
    VkPipelineShaderStageCreateInfo stages[2]{};
    const char* paths[]{vertexPath, fragment};
    for (int i = 0; i < 2; ++i) {
        const auto code = lut::load_file_u32(paths[i]);
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; info.codeSize = code.size() * 4; info.pCode = code.data();
        VkShaderModule module{}; check(vkCreateShaderModule(context.device, &info, nullptr, &module), "Fullscreen shader");
        modules[i] = Shader(context.device, module);
        stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = module; stages[i].pName = "main";
    }
    stages[1].pSpecializationInfo = fragmentConstants;
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.polygonMode = VK_POLYGON_MODE_FILL; raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    std::array<VkPipelineColorBlendAttachmentState, 3> attachments{};
    if (targetCount > attachments.size()) throw lut::Error("Invalid fullscreen color target count");
    for (auto& attachment : attachments) {
        if (blendOverride) attachment = *blendOverride;
        attachment.colorWriteMask = writeMask;
    }
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = targetCount;
    blend.pAttachments = attachments.data();
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = states;
    const VkFormat formats[]{format, secondFormat == VK_FORMAT_UNDEFINED ? format : secondFormat, format};
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = targetCount;
    rendering.pColorAttachmentFormats = formats;
    rendering.depthAttachmentFormat = depthFormat;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = depth.depthWriteEnable = depthFormat != VK_FORMAT_UNDEFINED;
    depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; info.pNext = &rendering; info.layout = layout;
    info.stageCount = 2; info.pStages = stages; info.pVertexInputState = &vertex; info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport; info.pRasterizationState = &raster; info.pMultisampleState = &samples;
    info.pColorBlendState = &blend; info.pDynamicState = &dynamic;
    info.pDepthStencilState = depthFormat == VK_FORMAT_UNDEFINED ? nullptr : &depth;
    VkPipeline pipeline{}; check(vkCreateGraphicsPipelines(context.device, {}, 1, &info, nullptr, &pipeline), "Fullscreen graphics pipeline");
    return lut::Pipeline(context.device, pipeline);
}
}

#pragma once
#include <volk/volk.h>
#include <array>

struct TransparencyAttachments {
    std::array<VkFormat, 3> formats{VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8_UNORM};
    std::array<VkPipelineColorBlendAttachmentState, 3> blends{};
    TransparencyAttachments() {
        auto& color = blends[0];
        color.colorWriteMask = 15; color.blendEnable = VK_TRUE;
        color.srcColorBlendFactor = color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        color.dstColorBlendFactor = color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        color.colorBlendOp = color.alphaBlendOp = VK_BLEND_OP_ADD;
        blends[1] = color;
        auto& reactive = blends[2];
        reactive.colorWriteMask = VK_COLOR_COMPONENT_R_BIT; reactive.blendEnable = VK_TRUE;
        reactive.srcColorBlendFactor = reactive.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        reactive.colorBlendOp = reactive.alphaBlendOp = VK_BLEND_OP_MAX;
    }
};

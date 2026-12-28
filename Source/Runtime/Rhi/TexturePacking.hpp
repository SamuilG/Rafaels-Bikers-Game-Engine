#pragma once

#include <volk/volk.h>
#include <cstdint>
#include <span>

namespace labut2
{
    struct MaterialTextureFormats {
        bool r8, rg8, r8Srgb, rg8Srgb;

        static MaterialTextureFormats Query(VkPhysicalDevice device) {
            auto supported = [device](VkFormat format) {
                constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                    VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                    VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
                VkFormatProperties props{};
                vkGetPhysicalDeviceFormatProperties(device, format, &props);
                return (props.optimalTilingFeatures & required) == required;
            };
            return {supported(VK_FORMAT_R8_UNORM), supported(VK_FORMAT_R8G8_UNORM),
                    supported(VK_FORMAT_R8_SRGB), supported(VK_FORMAT_R8G8_SRGB)};
        }
    };

    struct MaterialTextureLayout {
        VkFormat format;
        VkComponentMapping components{};
    };

    // Called only on disposable, tightly packed RGBA8 after CPU ray maps have
    // been extracted. Preserve the dimensions, all mip levels and every channel
    // the shader can read, including channels unused by the current material.
    inline MaterialTextureLayout PackMaterialTexture(std::span<uint8_t> bytes, bool srgb,
                                                    MaterialTextureFormats formats) {
        const MaterialTextureLayout original{srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM};
        const bool allowR = srgb ? formats.r8Srgb : formats.r8;
        const bool allowRG = srgb ? formats.rg8Srgb : formats.rg8;
        if ((!allowR && !allowRG) || bytes.empty() || bytes.size() % 4 != 0) return original;

        VkComponentSwizzle mapping[4]{};
        unsigned source[2]{}, count = 0;
        for (unsigned c = 0; c < 4; ++c) {
            const auto first = bytes[c];
            if (first == 0 || first == 255) {
                size_t i = c + 4;
                while (i < bytes.size() && bytes[i] == first) i += 4;
                if (i >= bytes.size()) {
                    mapping[c] = first ? VK_COMPONENT_SWIZZLE_ONE : VK_COMPONENT_SWIZZLE_ZERO;
                    continue;
                }
            }
            // Alpha is always linear, even on an sRGB image.
            if (srgb && c == 3) return original;
            unsigned slot = 0;
            for (; slot < count; ++slot) {
                size_t i = 0;
                while (i < bytes.size() && bytes[i + c] == bytes[i + source[slot]]) i += 4;
                if (i == bytes.size()) break;
            }
            if (slot == count) {
                if (count == 2 || (count == 1 && !allowRG)) return original;
                source[count++] = c;
            }
            mapping[c] = slot ? VK_COMPONENT_SWIZZLE_G : VK_COMPONENT_SWIZZLE_R;
        }

        // No writes until every texel has been checked. Each output texel
        // precedes its unread source, so even large assets need no extra copy.
        const bool single = count <= 1 && allowR;
        const auto pixels = bytes.size() / 4;
        if (single) {
            for (size_t i = 0; i < pixels; ++i) bytes[i] = bytes[4 * i + source[0]];
        } else {
            for (size_t i = 0; i < pixels; ++i) {
                const auto g = bytes[4 * i + source[1]];
                bytes[2 * i] = bytes[4 * i + source[0]];
                bytes[2 * i + 1] = g;
            }
        }
        const auto r = srgb ? VK_FORMAT_R8_SRGB : VK_FORMAT_R8_UNORM;
        const auto rg = srgb ? VK_FORMAT_R8G8_SRGB : VK_FORMAT_R8G8_UNORM;
        return {single ? r : rg, {mapping[0], mapping[1], mapping[2], mapping[3]}};
    }
}

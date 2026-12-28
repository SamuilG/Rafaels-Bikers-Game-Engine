#include "Runtime/Rhi/TexturePacking.hpp"
#include <array>

static void CheckTexturePacking() {
    using labut2::MaterialTextureFormats;
    constexpr MaterialTextureFormats all{true, true, true, true};
    constexpr MaterialTextureFormats linearOnly{true, true, false, false};
    constexpr std::size_t width = 3, height = 2;
    using Image = std::array<uint8_t, width * height * 4>;

    // Reconstruct every texel from the packed prefix and the actual view swizzle.
    // Odd row widths also catch accidental row padding during in-place packing.
    auto check = [](const Image& original, bool srgb, MaterialTextureFormats available,
                    VkFormat expected, const char* reason) {
        auto bytes = original;
        const auto layout = labut2::PackMaterialTexture(bytes, srgb, available);
        Require(layout.format == expected, reason);
        const auto& m = layout.components;
        const VkComponentSwizzle channels[]{m.r, m.g, m.b, m.a};
        if (expected == VK_FORMAT_R8G8B8A8_SRGB || expected == VK_FORMAT_R8G8B8A8_UNORM) {
            Require(bytes == original, "Fallback modified the original RGBA8 image");
            for (auto c : channels)
                Require(c == VK_COMPONENT_SWIZZLE_IDENTITY, "Fallback retained a packed swizzle");
            return;
        }
        const std::size_t stride = expected == VK_FORMAT_R8_SRGB || expected == VK_FORMAT_R8_UNORM ? 1 : 2;
        for (std::size_t i = 0; i < width * height; ++i) {
            for (std::size_t c = 0; c < 4; ++c) {
                const auto swizzle = channels[c];
                const int value = swizzle == VK_COMPONENT_SWIZZLE_ZERO ? 0 :
                    swizzle == VK_COMPONENT_SWIZZLE_ONE ? 255 :
                    swizzle == VK_COMPONENT_SWIZZLE_R ? bytes[stride * i] :
                    swizzle == VK_COMPONENT_SWIZZLE_G && stride == 2 ? bytes[stride * i + 1] : -1;
                Require(value == original[4 * i + c], reason);
            }
        }
    };

    Image gray{}, alpha{}, reversed{};
    for (std::size_t i = 0; i < width * height; ++i) {
        const auto x = static_cast<uint8_t>(17 + i);
        const auto y = static_cast<uint8_t>(203 - i);
        const auto p = 4 * i;
        gray[p] = gray[p + 1] = gray[p + 2] = x;
        gray[p + 3] = 255;
        alpha[p] = alpha[p + 2] = 255;
        alpha[p + 3] = y;
        reversed[p] = reversed[p + 3] = x;
        reversed[p + 1] = reversed[p + 2] = y;
    }
    check(gray, true, all, VK_FORMAT_R8_SRGB, "Grayscale lost sRGB decoding");
    check(gray, true, linearOnly, VK_FORMAT_R8G8B8A8_SRGB, "Linear formats cannot replace sRGB");
    check(gray, false, {false, true, false, false}, VK_FORMAT_R8G8_UNORM, "RG-only device lost grayscale");
    check(gray, false, {}, VK_FORMAT_R8G8B8A8_UNORM, "No compact formats available");
    gray[1] = 99;
    check(gray, true, all, VK_FORMAT_R8G8_SRGB, "Two color channels lost sRGB decoding");
    gray.back() = 254;
    check(gray, true, all, VK_FORMAT_R8G8B8A8_SRGB, "Last texel has non-opaque alpha");
    check(alpha, false, all, VK_FORMAT_R8_UNORM, "Linear alpha or constant RGB changed");
    check(alpha, true, all, VK_FORMAT_R8G8B8A8_SRGB, "Alpha must stay linear on an sRGB texture");
    check(reversed, false, all, VK_FORMAT_R8G8_UNORM, "RGGR channel order changed");
    check(reversed, false, {true, false, false, false}, VK_FORMAT_R8G8B8A8_UNORM, "RG unavailable");
    reversed.back() = 91;
    check(reversed, false, all, VK_FORMAT_R8G8B8A8_UNORM, "Last texel needs a third independent channel");
}

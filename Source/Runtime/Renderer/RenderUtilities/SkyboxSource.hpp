#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace engine {

struct SkyboxSource {
    std::uint32_t faceSize{};
    bool hdr{};
    // Mip zero, tightly packed Vulkan layers +X, -X, +Y, -Y, +Z, -Z.
    // HDR uses linear RGBA16F. LDR uses RGBA8_SRGB.
    std::vector<std::uint8_t> pixels;
};

// Header-only check for the asset picker. Pixel decoding can still fail.
bool IsSkyboxLayout(const std::filesystem::path& path);

// Horizontal 4x3 cross or 2:1 equirectangular panorama. In panoramas +Y
// is up, +X is at the image center, and +Z is at 3/4 of the image width.
SkyboxSource LoadSkyboxSource(const std::filesystem::path& path);

} // namespace engine

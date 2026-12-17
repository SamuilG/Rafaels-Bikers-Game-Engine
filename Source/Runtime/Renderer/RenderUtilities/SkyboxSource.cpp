#include "SkyboxSource.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <glm/gtc/packing.hpp>

// The model and texture loaders change stb's global flip flag. A private
// decoder keeps sky rows top-down without changing any other loader's state.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_HDR
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include <stb_image.h>

namespace engine {
namespace {

std::unique_ptr<std::FILE, decltype(&std::fclose)> OpenSource(const std::filesystem::path& path) {
#ifdef _WIN32
    return {_wfopen(path.c_str(), L"rb"), std::fclose};
#else
    return {std::fopen(path.c_str(), "rb"), std::fclose};
#endif
}

bool SupportedLayout(int width, int height) {
    return width > 0 && height > 0 && (width == 2LL * height || 3LL * width == 4LL * height);
}

std::runtime_error SourceError(const std::filesystem::path& path, const char* reason) {
    const auto name = path.u8string();
    return std::runtime_error(std::string(reason) + " " + std::string(name.begin(), name.end()));
}

// Same face axes as cubeDirection in ibl_bake.frag. Increasing v goes down.
glm::vec3 CubeDirection(int face, float u, float v) {
    switch (face) {
    case 0: return { 1, -v, -u};
    case 1: return {-1, -v,  u};
    case 2: return { u,  1,  v};
    case 3: return { u, -1, -v};
    case 4: return { u, -v,  1};
    default: return {-u, -v, -1};
    }
}

glm::vec4 LinearPixel(const float* p) {
    return {p[0], p[1], p[2], p[3]};
}

glm::vec4 LinearPixel(const stbi_uc* p) {
    static const auto decode = [] {
        std::array<float, 256> table{};
        for (size_t i = 0; i < table.size(); ++i) {
            const float x = float(i) / 255.f;
            table[i] = x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    return {decode[p[0]], decode[p[1]], decode[p[2]], p[3] / 255.f};
}

void WritePixel(std::uint8_t* dst, glm::vec4 linear, bool hdr) {
    if (hdr) {
        const auto packed = glm::packHalf4x16(glm::clamp(linear, 0.f, 65504.f));
        std::memcpy(dst, &packed, sizeof(packed));
    } else {
        linear = glm::clamp(linear, 0.f, 1.f);
        for (int i = 0; i < 3; ++i) {
            const float x = linear[i];
            const float srgb = x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.f / 2.4f) - 0.055f;
            dst[i] = std::uint8_t(srgb * 255.f + 0.5f);
        }
        dst[3] = std::uint8_t(linear.a * 255.f + 0.5f);
    }
}

template<class T>
glm::vec4 SamplePanorama(const T* data, int width, int height, glm::vec3 dir) {
    // Bilinear in linear space. Longitude wraps across the -X meridian,
    // while latitude stops at the first/last row of texel centers.
    constexpr float pi = std::numbers::pi_v<float>;
    const float longitude = std::atan2(dir.z, dir.x);
    const float latitude = std::atan2(dir.y, std::sqrt(dir.x * dir.x + dir.z * dir.z));
    const float x = (0.5f + longitude / (2 * pi)) * width - 0.5f;
    const float y = std::clamp((0.5f - latitude / pi) * height - 0.5f, 0.f, float(height - 1));
    const int left = int(std::floor(x));
    const int x0 = left < 0 ? width - 1 : left;
    const int x1 = x0 + 1 == width ? 0 : x0 + 1;
    const int y0 = int(y);
    const int y1 = std::min(y0 + 1, height - 1);
    const auto row = [&](int iy) {
        const T* start = data + size_t(iy) * width * 4;
        return glm::mix(LinearPixel(start + x0 * 4), LinearPixel(start + x1 * 4), x - left);
    };
    return glm::mix(row(y0), row(y1), y - y0);
}

template<class T>
SkyboxSource Convert(const T* data, int width, int height, const std::filesystem::path& path) {
    if (!SupportedLayout(width, height))
        throw SourceError(path, "Expected a 4x3 cross or a 2:1 equirectangular skybox in");

    const bool cross = width != 2 * height;
    constexpr bool hdr = std::is_same_v<T, float>;
    constexpr size_t pixelSize = hdr ? 8 : 4;
    const int n = (width + 2) / 4;
    SkyboxSource result{std::uint32_t(n), hdr, {}};
    result.pixels.resize(6 * pixelSize * n * n);
    auto* out = result.pixels.data();
    constexpr int cells[6][2] = {{2, 1}, {0, 1}, {1, 0}, {1, 2}, {1, 1}, {3, 1}};
    for (int face = 0; face < 6; ++face) {
        for (int y = 0; y < n; ++y) {
            if (cross) {
                const T* row = data + (size_t(cells[face][1] * n + y) * width + cells[face][0] * n) * 4;
                if constexpr (hdr) {
                    for (int x = 0; x < n; ++x)
                        WritePixel(out + x * pixelSize, LinearPixel(row + 4 * x), true);
                } else {
                    // Preserve legacy PNGs byte-for-byte, including alpha.
                    std::memcpy(out, row, n * pixelSize);
                }
            } else {
                for (int x = 0; x < n; ++x) {
                    // Four subpixel samples weighted by the cube's solid-angle
                    // Jacobian. Filtering after sRGB encoding would darken edges.
                    glm::vec4 sum(0.f);
                    float weight = 0.f;
                    for (float dy : {0.25f, 0.75f}) for (float dx : {0.25f, 0.75f}) {
                        const float u = 2.f * (x + dx) / n - 1.f;
                        const float v = 2.f * (y + dy) / n - 1.f;
                        const float r2 = 1.f + u * u + v * v;
                        const float w = 1.f / (r2 * std::sqrt(r2));
                        sum += w * SamplePanorama(data, width, height, CubeDirection(face, u, v));
                        weight += w;
                    }
                    WritePixel(out + x * pixelSize, sum / weight, hdr);
                }
            }
            out += n * pixelSize;
        }
    }
    return result;
}

} // namespace

bool IsSkyboxLayout(const std::filesystem::path& path) {
    const auto file = OpenSource(path);
    int w, h, channels;
    return file && stbi_info_from_file(file.get(), &w, &h, &channels) && SupportedLayout(w, h);
}

SkyboxSource LoadSkyboxSource(const std::filesystem::path& path) {
    const auto file = OpenSource(path);
    auto* stream = file.get();
    if (!stream) throw SourceError(path, "Cannot open skybox");
    int width, height, channels;
    if (stbi_is_hdr_from_file(stream)) {
        const std::unique_ptr<float, decltype(&stbi_image_free)> data(
            stbi_loadf_from_file(stream, &width, &height, &channels, STBI_rgb_alpha), stbi_image_free);
        if (!data) throw SourceError(path, "Cannot decode Radiance HDR skybox");
        return Convert(data.get(), width, height, path);
    }
    const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> data(
        stbi_load_from_file(stream, &width, &height, &channels, STBI_rgb_alpha), stbi_image_free);
    if (!data) throw SourceError(path, "Cannot decode PNG, JPEG or Radiance HDR skybox");
    return Convert(data.get(), width, height, path);
}

} // namespace engine

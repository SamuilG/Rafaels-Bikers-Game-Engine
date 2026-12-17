#include "Runtime/Renderer/RenderUtilities/SkyboxSource.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <glm/gtc/packing.hpp>

// Simulate the engine's separate model loader with its own flip setting.
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace {
using engine::LoadSkyboxSource;
using engine::SkyboxSource;

void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

glm::vec4 HdrPixel(const SkyboxSource& image, int face, int x, int y) {
    const size_t i = (face * image.faceSize + y) * image.faceSize + x;
    std::uint64_t pixel;
    std::memcpy(&pixel, image.pixels.data() + i * 8, sizeof(pixel));
    return glm::unpackHalf4x16(pixel);
}

void CheckCross() {
    constexpr int n = 4, width = n * 4, height = n * 3;
    std::vector<unsigned char> rgba(width * height * 4);
    std::vector<float> rgb(width * height * 3);
    for (int i = 0; i < width * height; ++i) {
        rgba[i * 4] = static_cast<unsigned char>(i);
        rgba[i * 4 + 1] = 128;
        rgba[i * 4 + 2] = 200;
        rgba[i * 4 + 3] = 17;
        rgb[i * 3] = float(i);
        rgb[i * 3 + 1] = 2.f;
        rgb[i * 3 + 2] = 0.5f;
    }
    Require(stbi_write_png("cross.png", width, height, 4, rgba.data(), 0), "write PNG fixture");
    Require(stbi_write_hdr("cross.hdr", width, height, 3, rgb.data()), "write HDR fixture");
    Require(engine::IsSkyboxLayout("cross.png") && engine::IsSkyboxLayout("cross.hdr"), "cross layout check");
    stbi_set_flip_vertically_on_load(1);
    const auto png = LoadSkyboxSource("cross.png");
    const auto hdr = LoadSkyboxSource("cross.hdr");
    Require(!png.hdr && png.faceSize == n && png.pixels.size() == 6 * n * n * 4, "PNG cross format");
    Require(hdr.hdr && hdr.faceSize == n && hdr.pixels.size() == 6 * n * n * 8, "HDR cross format");
    constexpr int origins[] = {width * n + 2 * n, width * n, n, 2 * width * n + n, width * n + n, width * n + 3 * n};
    for (int f = 0; f < 6; ++f) for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        const int i = origins[f] + y * width + x;
        const int j = (f * n + y) * n + x;
        Require(std::memcmp(&png.pixels[4 * j], &rgba[4 * i], 4) == 0, "legacy cross order, rows and alpha");
        const auto linear = HdrPixel(hdr, f, x, y);
        Require(linear.r == float(i) && linear.g == 2.f && linear.a == 1.f, "cross HDR radiance and alpha");
    }
    int w, h, channels;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> flipped(
        stbi_load("cross.png", &w, &h, &channels, 4), stbi_image_free);
    Require(flipped && flipped.get()[0] == rgba[(height - 1) * width * 4], "global stb flip changed");
    stbi_set_flip_vertically_on_load(0);
    std::puts("PASS PNG and HDR cross, legacy bytes and independent stb flip");
}

void CheckPanorama() {
    // Encode the direction to each source pixel as RGB radiance. Compare
    // reprojected samples against each face's coordinate frame.
    constexpr int n = 33, width = 4 * n, height = 2 * n;
    constexpr float pi = std::numbers::pi_v<float>;
    std::vector<float> rgb(width * height * 3);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const float lon = ((x + 0.5f) / width - 0.5f) * 2.f * pi;
        const float lat = (0.5f - (y + 0.5f) / height) * pi;
        const glm::vec3 direction{std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon)};
        for (int c = 0; c < 3; ++c) rgb[(y * width + x) * 3 + c] = 3.f * (direction[c] + 1.f);
    }
    Require(stbi_write_hdr("latlong.hdr", width, height, 3, rgb.data()), "write HDR panorama");
    Require(engine::IsSkyboxLayout("latlong.hdr"), "panorama layout check");
    const auto cube = LoadSkyboxSource("latlong.hdr");
    Require(cube.hdr && cube.faceSize == n && cube.pixels.size() == 6 * n * n * 8, "panorama format");
    const glm::vec3 X(1,0,0), Y(0,1,0), Z(0,0,1);
    const glm::vec3 forward[] = {X, -X, Y, -Y, Z, -Z};
    const glm::vec3 right[] = {-Z, Z, X, X, X, -X};
    const glm::vec3 down[] = {-Y, -Y, Z, -Z, -Y, -Y};
    for (int f = 0; f < 6; ++f) for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        const auto dir = glm::normalize(forward[f] * float(n) + right[f] * float(2*x + 1 - n) + down[f] * float(2*y + 1 - n));
        const auto pixel = HdrPixel(cube, f, x, y);
        for (int c = 0; c < 3; ++c)
            Require(std::abs(pixel[c] - 3.f * (dir[c] + 1.f)) < 0.05f, "HDR face projection or brightness");
        Require(pixel.a == 1.f, "HDR panorama alpha");
    }
    std::fill(rgb.begin(), rgb.end(), 100000.f);
    Require(stbi_write_hdr("bright.hdr", width, height, 3, rgb.data()), "write bright panorama");
    const auto bright = LoadSkyboxSource("bright.hdr");
    Require(HdrPixel(bright, 0, 0, 0).r == 65504.f, "half-float overflow");
    std::puts("PASS 2:1 HDR panorama, six face axes, poles, edges and half-float range");
}

void CheckSeam() {
    constexpr int n = 17, width = 4 * n, height = 2 * n;
    std::vector<unsigned char> rgba(width * height * 4);
    for (int y = 0; y < height; ++y)
        std::fill_n(&rgba[y * width * 4], width * 2, 255);
    Require(stbi_write_png("seam.png", width, height, 4, rgba.data(), 0), "write LDR panorama");
    const auto image = LoadSkyboxSource("seam.png");
    Require(!image.hdr && image.faceSize == n, "LDR panorama format");
    const auto* seam = &image.pixels[4 * ((n + n / 2) * n + n / 2)];
    // Midpoint of opaque white and transparent black is sRGB 188, alpha 128.
    Require(std::abs(seam[0] - 188) <= 1 && std::abs(seam[3] - 128) <= 1, "seam wraps in linear light");
    Require(seam[-4] > 250 && seam[4] < 5, "seam orientation");
    std::puts("PASS LDR panorama wrap and linear-light interpolation");
}

void CheckFailures() {
    unsigned char square[4 * 4 * 4]{};
    Require(stbi_write_png("square.png", 4, 4, 4, square, 0), "write square fixture");
    std::ofstream("bad.hdr") << "invalid";
    for (auto name : {"missing.png", "bad.hdr", "square.png"}) {
        Require(!engine::IsSkyboxLayout(name), "accepted invalid skybox header or layout");
        try {
            LoadSkyboxSource(name);
        } catch (const std::runtime_error& error) {
            Require(std::strstr(error.what(), name) != nullptr, "load error lacks source filename");
            continue;
        }
        throw std::runtime_error("Invalid image accepted");
    }
    std::puts("PASS missing file, invalid format and unsupported layout");
}
} // namespace

int main() {
    try {
        CheckCross();
        CheckPanorama();
        CheckSeam();
        CheckFailures();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}

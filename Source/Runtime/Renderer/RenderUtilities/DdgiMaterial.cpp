#include "DdgiMaterial.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace engine {
namespace {
constexpr int kSide = 16; // Keep in sync with ddgi_material.glsl.
constexpr int kTexels = kSide * kSide;

float LinearByte(std::uint8_t component, ETextureSpace space) {
    static const auto srgb = [] {
        std::array<float, 256> table{};
        for (int i = 0; i < 256; ++i) {
            const float x = float(i) / 255.f;
            table[i] = x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    return space == ETextureSpace::srgb ? srgb[component] : float(component) / 255.f;
}

std::uint32_t AppendMap(std::vector<std::uint32_t>& dst, const EngineMaterial& mat,
                        std::span<const DdgiTexture> textures) {
    const auto lookup = [&](int index) -> const std::uint32_t* {
        if (index < 0 || std::size_t(index) >= textures.size() || textures[index].size() != kTexels)
            return nullptr;
        return textures[index].data();
    };
    const auto* base = lookup(mat.baseColorTexture);
    const auto* mr = lookup(mat.metalRoughTexture);
    const auto* emission = lookup(mat.emissiveTexture);
    if (!base && !mr && !emission) return 0;

    // One uvec2 per texel, shared by all instances of this material. Store
    // factors separately so per-entity edits also affect textured surfaces.
    const auto first = dst.size() / 2;
    if (first > UINT32_MAX - kTexels) throw std::length_error("DDGI texture table too large");
    for (int i = 0; i < kTexels; ++i) {
        const std::uint32_t color = base ? base[i] : 0xffffffffu;
        const std::uint32_t metal = mr ? (mr[i] >> 16) & 255u : 255u;
        dst.push_back((color & 0xffffffu) | (metal << 24));
        dst.push_back(emission ? emission[i] : 0xffffffffu);
    }
    return static_cast<std::uint32_t>(first);
}
} // namespace

DdgiTexture DownsampleDdgiTexture(const EngineTexture& texture) {
    const auto width = texture.width, height = texture.height;
    if (width <= 0 || height <= 0 || texture.pixels.size() / 4 < std::size_t(width) * height) return {};
    // Bounded 4x4 stratified box estimate per output texel, in linear space.
    // Even very large imports read at most 4096 source pixels per texture.
    DdgiTexture result(kTexels);
    const int nx = std::clamp(1 + (width - 1) / kSide, 1, 4);
    const int ny = std::clamp(1 + (height - 1) / kSide, 1, 4);
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            glm::vec3 sum(0.f);
            for (int j = 0; j < ny; ++j) {
                const auto v = std::size_t(2 * (y * ny + j) + 1) * height / (2 * kSide * ny);
                for (int i = 0; i < nx; ++i) {
                    const auto u = std::size_t(2 * (x * nx + i) + 1) * width / (2 * kSide * nx);
                    const auto* pixel = texture.pixels.data() + 4 * (v * width + u);
                    for (int c = 0; c < 3; ++c) sum[c] += LinearByte(pixel[c], texture.space);
                }
            }
            result[y * kSide + x] = glm::packUnorm4x8(glm::vec4(sum / float(nx * ny), 1.f));
        }
    }
    return result;
}

DdgiMaterialData BuildDdgiMaterials(std::span<const RenderBatch* const> batches,
    std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures) {
    DdgiMaterialData out;
    out.materials.reserve(batches.size());
    out.texels = {0xffffffffu, 0xffffffffu}; // Untextured scenes also need a valid SSBO.
    std::unordered_map<std::uint32_t, std::uint32_t> maps;
    for (const auto* batch : batches) {
        auto& material = out.materials.emplace_back();
        material.baseMetallic = glm::vec4(1, 1, 1, 0);
        material.emission = glm::vec4(0.f);
        if (batch->materialIndex >= model.materials.size()) continue;
        const auto& source = model.materials[batch->materialIndex];
        const auto& edit = batch->materialInstance;
        const auto factors = edit && edit->Valid() ? *edit : MakeMaterialInstance(source);
        material.baseMetallic = glm::vec4(glm::vec3(factors.baseColorFactor), factors.metallicFactor);
        material.emission = glm::vec4(factors.emissiveFactor * factors.properties.emissiveStrength, 0.f);
        if (batch->meshIndex >= geometry.size()) continue;
        material.texcoords = geometry[batch->meshIndex].texcoords;
        if (!material.texcoords) continue;
        const auto [it, inserted] = maps.try_emplace(batch->materialIndex);
        if (inserted) it->second = AppendMap(out.texels, source, textures);
        material.firstTexel = it->second;
    }
    return out;
}
} // namespace engine

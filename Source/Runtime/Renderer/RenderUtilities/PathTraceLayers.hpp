#pragma once

#include "RayHitMaterials.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine {
// std430 binding 7, separate from the shared ray-hit material layout.
// Map pairs use the same one-based descriptor indices as sampleSurface.
struct alignas(16) PathTraceLayer {
    glm::vec4 factors{0.f}; // coat, coat roughness, anisotropy, rotation
    glm::vec4 sheen{0.f};   // linear color, roughness
    uint32_t coatMaps{}, sheenMaps{}, fiberAndNormal{};
    float coatNormalScale{};
    uint32_t occlusionMap{}, specularMap{}, specularColorMap{};
    float occlusionStrength{};
};
static_assert(sizeof(PathTraceLayer) == 64 && offsetof(PathTraceLayer, coatMaps) == 32 &&
    offsetof(PathTraceLayer, occlusionMap) == 48);

// Only called on a newly built Scene Match table, before any descriptors
// are bound. Keep the slots of all base maps and cutout masks intact.
inline std::vector<PathTraceLayer> BuildPathTraceLayers(std::span<const RenderBatch* const> batches,
    const EngineModel& model, RayHitMaterials& hits, const RayReflections::Inputs& inputs,
    uint32_t textureBudget) {
    std::unordered_map<VkImageView, uint32_t> slots;
    for (uint32_t i = 0; i < hits.textureCount; ++i)
        slots.emplace(hits.textures[i].imageView, i + 1);
    const auto map = [&](int index) -> uint32_t {
        if (!hits.indexing || index < 0 || size_t(index) >= inputs.textures.size()) return 0;
        const auto view = inputs.textures[index].handle;
        if (!view) return 0;
        if (auto it = slots.find(view); it != slots.end()) return it->second;
        // The packed-material path and exhausted descriptor tables retain
        // the authored factors, as do meshes without valid texture coordinates.
        if (hits.textureCount >= textureBudget || hits.textureCount >= 0xffffu) return 0;
        if (hits.textures.empty())
            hits.textures.resize(textureBudget, {{}, inputs.dummyTexture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
        hits.textures[hits.textureCount] = {{}, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const uint32_t slot = ++hits.textureCount;
        slots.emplace(view, slot);
        return slot;
    };

    std::vector<PathTraceLayer> out(batches.empty() ? 1 : batches.size());
    for (size_t i = 0; i < batches.size(); ++i) {
        const auto& batch = *batches[i];
        if (batch.materialIndex >= model.materials.size()) continue;
        const auto& source = model.materials[batch.materialIndex];
        const auto& edit = batch.materialInstance;
        const auto m = edit && edit->Valid() ? *edit : MakeMaterialInstance(source);
        const auto& p = m.properties;
        auto& dst = out[i];
        dst.factors = {p.clearcoatFactor, p.clearcoatRoughness, p.anisotropyStrength, p.anisotropyRotation};
        dst.sheen = glm::vec4(p.sheenColor, p.sheenRoughness);
        dst.occlusionStrength = p.occlusionStrength;
        if (p.occlusionStrength > 0.f) dst.occlusionMap = map(source.occlusionTexture);
        if (p.useSpecularTextures) {
            dst.specularMap = map(source.specularTexture);
            dst.specularColorMap = map(source.specularColorTexture);
        }
        if (!p.useExtensionTextures) continue;
        if (p.clearcoatFactor > 0.f) {
            dst.coatMaps = map(source.clearcoatTexture);
            dst.coatMaps |= map(source.clearcoatRoughnessTexture) << 16;
            dst.fiberAndNormal = map(source.clearcoatNormalTexture) << 16;
            dst.coatNormalScale = p.clearcoatNormalScale;
        }
        if (p.sheenColor != glm::vec3(0.f)) {
            dst.sheenMaps = map(source.sheenColorTexture);
            dst.sheenMaps |= map(source.sheenRoughnessTexture) << 16;
        }
        if (p.anisotropyStrength > 0.f)
            dst.fiberAndNormal |= map(source.anisotropyTexture);
    }
    return out;
}
} // namespace engine

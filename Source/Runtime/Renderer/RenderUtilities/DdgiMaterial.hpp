#pragma once

#include "RayQueryGeometry.hpp"
#include <glm/glm.hpp>
#include <cstddef>
#include <memory>
#include <span>
#include <unordered_set>
#include <vector>

struct EngineModel;
struct EngineTexture;
struct RenderBatch;

namespace engine {

// Small, scene-linear copies of the texture channels used by probes and reflections.
// Empty slots have no pixel allocation. Each index matches the global texture slot.
using DdgiTexture = std::vector<std::uint32_t>;
DdgiTexture DownsampleDdgiTexture(const EngineTexture& texture);

// Matches the std430 layout in ddgi_material.glsl.
struct alignas(16) DdgiMaterial {
    glm::vec4 baseMetallic;
    glm::vec4 emission; // RGB radiance and packed dielectric RGB8 in w.
    VkDeviceAddress texcoords{};
    std::uint32_t firstTexel{};
    float roughness{1.f};
};
static_assert(sizeof(DdgiMaterial) == 48 && offsetof(DdgiMaterial, texcoords) == 32 &&
    offsetof(DdgiMaterial, roughness) == 44);

struct DdgiMaterialCache;

struct DdgiMaterialData {
    std::vector<DdgiMaterial> materials;
    // On a cache hit, keep the previous immutable texel SSBO and replace just
    // the instance records. Otherwise uvec2 zero points to the spatial index.
    std::vector<std::uint32_t> texels;
    std::uint32_t emitterCount{};
    bool reuseEmitters{}, reuseTexels{};
    std::shared_ptr<const DdgiMaterialCache> cache;
};

bool MovedDdgiEmitter(std::span<const RenderBatch* const> moved, const EngineModel& model);

DdgiMaterialData BuildDdgiMaterials(std::span<const RenderBatch* const> batches,
    std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures, bool sampleEmitters = false,
    const DdgiMaterialCache* previous = nullptr, bool cutouts = false, bool guideOnly = false,
    std::unordered_set<std::uint64_t>* independentSources = nullptr, float emitterRangeCeiling = 0.f);

} // namespace engine

#pragma once

#include "RayQueryGeometry.hpp"
#include <glm/glm.hpp>
#include <cstddef>
#include <span>
#include <vector>

struct EngineModel;
struct EngineTexture;
struct RenderBatch;

namespace engine {

// Small, scene-linear copies of just the texture channels used for probe lighting.
// Empty slots have no pixel allocation. Each index matches the global texture slot.
using DdgiTexture = std::vector<std::uint32_t>;
DdgiTexture DownsampleDdgiTexture(const EngineTexture& texture);

// Matches the std430 layout in ddgi_material.glsl.
struct alignas(16) DdgiMaterial {
    glm::vec4 baseMetallic;
    glm::vec4 emission;
    VkDeviceAddress texcoords{};
    std::uint32_t firstTexel{};
    std::uint32_t padding{};
};
static_assert(sizeof(DdgiMaterial) == 48 && offsetof(DdgiMaterial, texcoords) == 32);

struct DdgiMaterialData {
    std::vector<DdgiMaterial> materials;
    // uvec2 zero points to the optional spatial index after the texture maps.
    std::vector<std::uint32_t> texels;
    std::uint32_t emitterCount{};
};

bool MovedDdgiEmitter(std::span<const RenderBatch* const> moved, const EngineModel& model);

DdgiMaterialData BuildDdgiMaterials(std::span<const RenderBatch* const> batches,
    std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures, bool sampleEmitters = false);

} // namespace engine

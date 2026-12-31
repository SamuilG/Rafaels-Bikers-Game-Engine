#pragma once

#include "RayReflections.hpp"
#include "../../Rhi/vkbuffer.hpp"

namespace engine {
// The instance order, material overrides and texture indices must match
// between primary path hits and reflection hits.
struct RayHitMaterials {
    labut2::Buffer entries, texels;
    std::vector<VkDescriptorImageInfo> textures;
    uint32_t textureCount{};
    bool indexing{}, cutouts{};
};

std::shared_ptr<RayHitMaterials> BuildRayHitMaterials(const labut2::Allocator&, VkDeviceSize,
    const RayQueryScene::Inputs&, std::span<const RayQueryGeometry>, const EngineModel&,
    std::span<const DdgiTexture>, const RayReflections::Inputs&, const ReflectionSettings&, uint32_t textureBudget);
} // namespace engine

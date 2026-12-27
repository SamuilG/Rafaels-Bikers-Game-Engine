#pragma once

#include <cstdint>
#include <volk/volk.h>

namespace engine {

// Non-owning BLAS input for one mesh slot. Each address already includes
// the page slice offset. Indices are uint32 and local to the packed float3s.
struct RayQueryGeometry {
    std::uint64_t generation = 0; // Zero is invalid. Slot IDs and GPU addresses can both be reused.
    VkDeviceAddress positions = 0;
    VkDeviceAddress indices = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
    VkDeviceAddress texcoords = 0; // Zero if the UV stream is incomplete.
    VkDeviceAddress normals = 0;   // Packed float3s, optional for reflection hits.
    VkDeviceAddress joints = 0, weights = 0; // Raster uvec4 and vec4 streams, when present.
};

} // namespace engine

#pragma once

#include "MeshletBuilder.hpp"
#include <span>

namespace engine {

// Indices refer to the original vertex page. All parent IDs are local to
// groups. A group can only point forward, so traversal cannot form a cycle.
struct ClusterLod {
    static constexpr uint32_t Root = UINT32_MAX;
    struct Group {
        glm::vec3 center, halfExtent;
        uint32_t firstIndex, indexCount;
        float error; // cumulative error in object space
        uint32_t parent = Root;
    };
    std::vector<Group> groups;
    std::vector<uint32_t> leafParents, indices;
};

// Leaves are contiguous meshlets in the supplied spatial index order.
// Empty leaves request a single full-mesh leaf for compact rigid instances.
ClusterLod BuildClusterLod(const EngineMesh& mesh, std::span<const uint32_t> indices,
    std::span<const Meshlet> leaves = {});

// Upper bound on the largest singular value, exact for orthogonal scaled
// axes. Includes negative scale, shear and nonuniform parent transforms.
inline float ClusterLodScale(const glm::mat4& transform) {
    const glm::mat3 m(transform);
    const auto gram = glm::transpose(m) * m;
    const auto sums = glm::abs(gram[0]) + glm::abs(gram[1]) + glm::abs(gram[2]);
    return std::sqrt(std::max({sums.x, sums.y, sums.z}));
}

} // namespace engine

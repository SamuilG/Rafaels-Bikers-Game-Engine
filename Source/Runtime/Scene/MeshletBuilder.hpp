#pragma once

#include "model_loader/engine_model.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace engine {

struct Meshlet {
    static constexpr uint32_t MaxVertices = 64;
    static constexpr uint32_t MaxTriangles = 126;

    glm::vec3 center{0.f};    // Local-space AABB and sphere share this center.
    uint32_t firstIndex = 0;  // Index units relative to the reordered mesh.
    glm::vec3 halfExtent{0.f};
    uint32_t indexCount = 0;
    glm::vec3 coneAxis{0.f};
    float coneCutoff = -1.f;  // Lower bound on dot(axis, face normal). -1 disables cone culling.
    float radius = 0.f;
    uint32_t firstVertex = 0; // Offset into MeshletTopology::vertices.
    uint32_t vertexCount = 0;
    uint32_t materialIndex = 0;
};

// Optional compact representation. Indexed draws can use reordered directly
// with the original vertex buffer, without keeping either of these arrays.
struct MeshletTopology {
    std::vector<uint32_t> vertices;
    std::vector<uint8_t> indices;
};

namespace meshlet_detail {

inline uint32_t SpreadBits(uint32_t bits) {
    bits = (bits | (bits << 16)) & 0x030000ffu;
    bits = (bits | (bits <<  8)) & 0x0300f00fu;
    bits = (bits | (bits <<  4)) & 0x030c30c3u;
    return (bits | (bits << 2)) & 0x09249249u;
}

inline void OrderTriangles(const EngineMesh& mesh, glm::dvec3 lo, glm::dvec3 hi,
    std::vector<uint64_t>& order) {
    const glm::dvec3 span = hi - lo;
    const double extent = (std::max)({span.x, span.y, span.z});
    if (extent == 0.0) return;
    // Use the same scale on all three axes to preserve spatial proximity.
    // The low bits break ties by original index, including coincident faces.
    const double scale = 1023.0 / (3.0 * extent);
    order.reserve(mesh.indices.size() / 3);
    for (uint32_t i = 0; i < mesh.indices.size(); i += 3) {
        const glm::dvec3 a = mesh.positions[mesh.indices[i]];
        const glm::dvec3 b = mesh.positions[mesh.indices[i + 1]];
        const glm::dvec3 c = mesh.positions[mesh.indices[i + 2]];
        const glm::uvec3 p(glm::clamp((a + b + c - lo * 3.0) * scale, 0.0, 1023.0));
        const uint32_t morton = SpreadBits(p.x) | (SpreadBits(p.y) << 1) | (SpreadBits(p.z) << 2);
        order.push_back((uint64_t(morton) << 32) | i);
    }
    std::sort(order.begin(), order.end());
}

// Compute bounds from referenced positions, independent of cached mesh bounds
// and shading normals. Round extents outwards after rounding the center.
inline bool ComputeBounds(Meshlet& cluster, glm::dvec3 lo, glm::dvec3 hi,
    const glm::dvec3* normals, uint32_t validNormals, glm::dvec3 sum) {
    cluster.center = glm::vec3((lo + hi) * 0.5);
    const glm::dvec3 center(cluster.center);
    const auto extent = glm::max(center - lo, hi - center);
    constexpr float limit = (std::numeric_limits<float>::max)();
    const auto outward = [](double value) {
        const float rounded = static_cast<float>(value);
        return rounded < value ? std::nextafter(rounded, (std::numeric_limits<float>::max)()) : rounded;
    };
    for (int k = 0; k < 3; ++k) {
        if (extent[k] > limit) return false;
        float half = outward(extent[k]);
        // Very different magnitudes can lose the smaller endpoint even in
        // double precision. Verify the exact corner arithmetic used at draw time.
        if (cluster.center[k] - half > lo[k] || cluster.center[k] + half < hi[k])
            half = std::nextafter(half, limit);
        cluster.halfExtent[k] = half;
    }
    const double radius = glm::length(glm::dvec3(cluster.halfExtent));
    if (radius > limit) return false;
    cluster.radius = outward(radius);

    // A degenerate face or a cone wider than a hemisphere must stay visible.
    if (validNormals != cluster.indexCount / 3 || glm::dot(sum, sum) == 0.0) return true;
    const glm::vec3 axis(glm::normalize(sum));
    double cutoff = 1.0;
    for (uint32_t i = 0; i < validNormals; ++i)
        cutoff = (std::min)(cutoff, glm::dot(glm::dvec3(axis), normals[i]));
    constexpr float guard = 8.f * std::numeric_limits<float>::epsilon();
    if (cutoff > guard) {
        cluster.coneAxis = axis;
        cluster.coneCutoff = static_cast<float>(cutoff) - guard;
    }
    return true;
}

} // namespace meshlet_detail

// Partition one triangle-list primitive at upload time. Every input triangle
// keeps its original three indices in winding order, even degenerate faces.
inline bool BuildMeshlets(const EngineMesh& mesh, std::vector<uint32_t>& reordered,
    std::vector<Meshlet>& clusters, MeshletTopology* topology = nullptr) {
    const auto& indices = mesh.indices;
    const auto& positions = mesh.positions;
    const auto clear = [&]() {
        reordered.clear();
        clusters.clear();
        if (topology) {
            topology->vertices.clear();
            topology->indices.clear();
        }
        return false;
    };
    if (indices.empty() || indices.size() % 3 || indices.size() > UINT32_MAX ||
        indices.front() >= positions.size() || (topology && &topology->vertices == &reordered))
        return clear();

    glm::vec3 lo = positions[indices.front()], hi = lo;
    for (uint32_t i : indices) {
        if (i >= positions.size()) return clear();
        const auto p = positions[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return clear();
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    std::vector<uint64_t> order;
    if (indices.size() > Meshlet::MaxTriangles * 3 ||
        (positions.size() > Meshlet::MaxVertices && indices.size() > Meshlet::MaxVertices))
        meshlet_detail::OrderTriangles(mesh, lo, hi, order);

    std::vector<uint32_t> inPlace;
    auto& output = &indices == &reordered ? inPlace : reordered;
    output.resize(indices.size());
    clusters.clear();
    clusters.reserve(indices.size() / (3 * Meshlet::MaxVertices) + 1);
    if (topology) {
        topology->vertices.clear();
        topology->indices.resize(indices.size());
    }

    constexpr uint8_t unused = 0xff;
    std::vector<uint8_t> local(positions.size(), unused);
    std::array<uint32_t, Meshlet::MaxVertices> vertices;
    std::array<glm::dvec3, Meshlet::MaxTriangles> normals;
    uint32_t cursor = 0, vertexOffset = 0;
    while (cursor < indices.size()) {
        Meshlet& cluster = clusters.emplace_back();
        cluster.firstIndex = cursor;
        cluster.firstVertex = vertexOffset;
        cluster.materialIndex = mesh.materialIndex;
        uint32_t validNormals = 0;
        glm::dvec3 sum(0.0);
        while (cursor < indices.size() && cursor - cluster.firstIndex < 3 * Meshlet::MaxTriangles) {
            const uint32_t src = order.empty() ? cursor : uint32_t(order[cursor / 3]);
            const uint32_t a = indices[src], b = indices[src + 1], c = indices[src + 2];
            const uint32_t added = (local[a] == unused) + (local[b] == unused && b != a)
                + (local[c] == unused && c != a && c != b);
            if (cluster.vertexCount + added > Meshlet::MaxVertices) break;

            for (uint32_t v : {a, b, c}) {
                if (local[v] == unused) {
                    local[v] = static_cast<uint8_t>(cluster.vertexCount);
                    vertices[cluster.vertexCount++] = v;
                    lo = cluster.vertexCount == 1 ? positions[v] : glm::min(lo, positions[v]);
                    hi = cluster.vertexCount == 1 ? positions[v] : glm::max(hi, positions[v]);
                }
                if (topology) topology->indices[cursor] = local[v];
                output[cursor++] = v;
            }
            const glm::dvec3 p(positions[a]);
            const auto n = glm::cross(glm::dvec3(positions[b]) - p, glm::dvec3(positions[c]) - p);
            const double length2 = glm::dot(n, n);
            if (length2 > 0) {
                normals[validNormals] = n / std::sqrt(length2);
                sum += normals[validNormals++];
            }
        }
        cluster.indexCount = cursor - cluster.firstIndex;
        if (!meshlet_detail::ComputeBounds(cluster, lo, hi, normals.data(), validNormals, sum))
            return clear();
        if (topology)
            topology->vertices.insert(topology->vertices.end(), vertices.begin(), vertices.begin() + cluster.vertexCount);
        for (uint32_t i = 0; i < cluster.vertexCount; ++i) local[vertices[i]] = unused;
        vertexOffset += cluster.vertexCount;
    }
    if (!inPlace.empty()) reordered.swap(inPlace);
    return true;
}

} // namespace engine

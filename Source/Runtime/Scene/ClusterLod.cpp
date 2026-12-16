#include "ClusterLod.hpp"
#include "../../../ThirdParty/meshoptimizer/src/meshoptimizer.h"
#include <numeric>

namespace engine {
namespace {

struct Attributes {
    glm::vec3 normal;
    glm::vec2 uv;
};
static_assert(sizeof(Attributes) == 5 * sizeof(float));

// Do not let long, thin or degenerate triangles make the error metric
// accept a wholesale loss of surface area (foliage, decals and railings).
struct Surface {
    double area = 0;
    bool front = false, back = false, degenerate = false;
};
Surface Measure(const EngineMesh& mesh, std::span<const uint32_t> indices,
    const Surface& original = {}, std::vector<uint32_t>* unsafe = nullptr) {
    Surface result;
    for (size_t i = 0; i < indices.size(); i += 3) {
        const auto& p = mesh.positions[indices[i]];
        const auto face = glm::cross(mesh.positions[indices[i + 1]] - p, mesh.positions[indices[i + 2]] - p);
        const auto length = glm::length(face);
        result.area += length;
        result.degenerate |= !(length > 0);
        const auto normal = mesh.normals[indices[i]] + mesh.normals[indices[i + 1]] + mesh.normals[indices[i + 2]];
        const float facing = glm::dot(face, normal);
        result.front |= facing > 0.f;
        result.back |= facing < 0.f;
        if (unsafe && (!(length > 0) || (facing < 0 && !original.back) || (facing > 0 && !original.front)))
            unsafe->insert(unsafe->end(), indices.begin() + i, indices.begin() + i + 3);
    }
    return result;
}
} // namespace

ClusterLod BuildClusterLod(const EngineMesh& mesh, std::span<const uint32_t> indices,
    std::span<const Meshlet> leaves) {
    if (mesh.isSkinned || indices.size() < 96 * 3 || indices.size() % 3 ||
        indices.size() > UINT32_MAX / 4 || mesh.positions.empty() || mesh.positions.size() > UINT32_MAX ||
        mesh.positions.size() != mesh.normals.size() || mesh.positions.size() != mesh.texcoords.size()) return {};
    size_t end = 0;
    for (const auto& leaf : leaves) {
        if (!leaf.indexCount || leaf.firstIndex != end || leaf.indexCount % 3) return {};
        end += leaf.indexCount;
    }
    if (!leaves.empty() && end != indices.size()) return {};
    for (uint32_t v : indices) if (v >= mesh.positions.size()) return {};

    std::vector<Attributes> attributes(mesh.positions.size());
    for (size_t v = 0; v < attributes.size(); ++v) {
        const auto p = mesh.positions[v], n = mesh.normals[v];
        const auto uv = mesh.texcoords[v];
        if (!std::isfinite(glm::dot(p,p)) || !std::isfinite(glm::dot(n,n)) || !std::isfinite(glm::dot(uv,uv))) return {};
        attributes[v] = {n, uv};
    }

    ClusterLod result;
    const auto leafCount = std::max(1u, uint32_t(leaves.size()));
    result.leafParents.assign(leafCount, ClusterLod::Root);
    std::vector<uint32_t> current(leafCount), next, source, reduced;
    std::iota(current.begin(), current.end(), 0u);
    std::vector<uint32_t> unsafe;
    std::vector<unsigned char> locks;
    // Keep the topological border fixed at every cut. No vertex attributes
    // are rewritten. The normal and UV terms discourage shortcuts across
    // folds, texture discontinuities and corners.
    constexpr float weights[]{0.1f, 0.1f, 0.1f, 0.05f, 0.05f};
    constexpr unsigned int flags = meshopt_SimplifyLockBorder | meshopt_SimplifyErrorAbsolute |
        meshopt_SimplifyRegularizeLight | meshopt_SimplifySparse | meshopt_SimplifyPermissive;
    for (unsigned level = 0; level < 3; ++level) {
        next.clear();
        const size_t fanout = level == 0 ? 8 : 4;
        for (size_t start = 0; start < current.size(); start += fanout) {
            const auto children = std::span(current).subspan(start, std::min(fanout, current.size() - start));
            source.clear();
            glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
            float childError = 0;
            for (const auto id : children) {
                std::span<const uint32_t> slice;
                if (id < leafCount) {
                    slice = leaves.empty() ? indices : indices.subspan(leaves[id].firstIndex, leaves[id].indexCount);
                    for (uint32_t v : slice) {
                        lo = glm::min(lo, mesh.positions[v]);
                        hi = glm::max(hi, mesh.positions[v]);
                    }
                } else {
                    const auto& child = result.groups[id - leafCount];
                    slice = std::span(result.indices).subspan(child.firstIndex, child.indexCount);
                    lo = glm::min(lo, child.center - child.halfExtent);
                    hi = glm::max(hi, child.center + child.halfExtent);
                    childError = std::max(childError, child.error);
                }
                source.insert(source.end(), slice.begin(), slice.end());
            }
            const float span = glm::length(hi - lo);
            float delta = 0;
            size_t count = 0;
            Surface before, after;
            if (span > 0 && std::isfinite(span) && source.size() >= 48 * 3) {
                reduced.resize(source.size());
                const auto simplify = [&](const unsigned char* locked) {
                    return meshopt_simplifyWithAttributes(reduced.data(), source.data(), source.size(),
                        &mesh.positions[0].x, mesh.positions.size(), sizeof(glm::vec3), &attributes[0].normal.x,
                        sizeof(Attributes), weights, 5, locked, source.size() / 6 * 3, span * 0.08f, flags, &delta);
                };
                count = simplify(nullptr);
                if (count && count * 5 <= source.size() * 4) {
                    // A collapse can become collinear in the original coordinates.
                    // Retry once with the offending vertices fixed. Removing only
                    // the flat faces would leave a different boundary.
                    before = Measure(mesh, source);
                    unsafe.clear();
                    after = Measure(mesh, std::span(reduced).first(count), before, &unsafe);
                    if (!unsafe.empty()) {
                        if (locks.empty()) locks.resize(mesh.positions.size());
                        for (const auto v : unsafe) locks[v] = meshopt_SimplifyVertex_Lock;
                        count = simplify(locks.data());
                        after = Measure(mesh, std::span(reduced).first(count));
                        for (const auto v : unsafe) locks[v] = 0;
                    }
                }
            }
            if (count && count * 5 <= source.size() * 4 && std::isfinite(delta)) {
                reduced.resize(count);
                if (before.area > 0 && !after.degenerate && before.front == after.front &&
                    before.back == after.back && after.area >= 0.85 * before.area && after.area <= 1.15 * before.area) {
                    const auto center = lo * 0.5f + hi * 0.5f;
                    const auto extent = glm::max(hi - center, center - lo);
                    // A planar patch can have a zero quadric error. Give each
                    // level a positive floor and make parent errors monotone.
                    const auto error = childError + std::max(delta, span / 1024.f);
                    const auto parent = uint32_t(result.groups.size());
                    result.groups.push_back({center, extent, uint32_t(result.indices.size()), uint32_t(count), error});
                    result.indices.insert(result.indices.end(), reduced.begin(), reduced.end());
                    for (const auto id : children) {
                        if (id < leafCount) result.leafParents[id] = parent;
                        else result.groups[id - leafCount].parent = parent;
                    }
                    next.push_back(leafCount + parent);
                    continue;
                }
            }
            // An unsimplifiable group retains its entire previous cut.
            next.insert(next.end(), children.begin(), children.end());
        }
        if (current == next) break;
        current.swap(next);
    }
    return result;
}

} // namespace engine

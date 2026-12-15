#include "HlodBuilder.hpp"

#include <algorithm>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <map>
#include <unordered_map>
#include <utility>

namespace engine {
namespace {

// glTF spatial units are metres. The two simplification grids are independent
// of the cell size, which controls how much extra geometry a visible cell draws.
constexpr float LeafSize = 40.0f;
constexpr float DetailStep = 0.075f;
constexpr float LeafStep = 0.20f;
constexpr float ParentStep = 0.50f;
constexpr size_t ProxyBudget = 400ull * 1024 * 1024;
using Tile = std::pair<int, int>;

struct Box {
    glm::vec3 lo{FLT_MAX};
    glm::vec3 hi{-FLT_MAX};

    void Add(glm::vec3 p) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }

    void Add(RenderBounds b) {
        Add(b.center - b.halfExtent);
        Add(b.center + b.halfExtent);
    }

    RenderBounds Bounds() const {
        const glm::vec3 center = (lo + hi) * 0.5f;
        return {center, glm::max(hi - center, center - lo)};
    }
};

struct Cluster {
    Box bounds;
    glm::vec3 position;
};

// Cluster positions only within one source primitive. Splits at hard normals
// and UV seams move together, but surviving indices keep their own attributes.
// The midpoint of each occupied box bounds displacement to half its diagonal.
struct Simplifier {
    std::unordered_map<uint64_t, uint32_t> lookup;
    std::vector<Cluster> clusters;
    std::vector<uint32_t> clusterIds;
    std::vector<uint32_t> remap;
    std::vector<glm::vec3> positions;

    float Append(const EngineMesh& mesh, const glm::mat4& transform, float step,
                 EngineMesh& output) {
        lookup.clear();
        clusters.clear();
        clusterIds.clear();
        positions.clear();
        remap.assign(mesh.positions.size(), UINT32_MAX);
        for (const auto v : mesh.positions) {
            const glm::vec3 p(transform * glm::vec4(v, 1.f));
            // Objects spanning more than two tiles are excluded. Relative
            // coordinates leave ample space for each axis even far from zero.
            const glm::vec3 grid = glm::floor((p - glm::vec3(transform[3])) / step);
            if (!glm::all(glm::lessThan(glm::abs(grid), glm::vec3(1048576.f))))
                return -1.0f;
            const auto xyz = glm::uvec3(grid + 1048576.f);
            const uint64_t key = (uint64_t(xyz.x) << 42) | (uint64_t(xyz.y) << 21) | xyz.z;
            auto [it, inserted] = lookup.emplace(key, static_cast<uint32_t>(clusters.size()));
            if (inserted) clusters.emplace_back();
            clusters[it->second].bounds.Add(p);
            clusterIds.push_back(it->second);
            positions.push_back(p);
        }

        float maxSquaredError = 0.f;
        for (auto& cluster : clusters) {
            const auto b = cluster.bounds.Bounds();
            cluster.position = b.center;
            maxSquaredError = std::max(maxSquaredError, glm::dot(b.halfExtent, b.halfExtent));
        }

        const glm::mat3 linear(transform);
        auto emit = [&](uint32_t i) {
            if (remap[i] == UINT32_MAX) {
                remap[i] = static_cast<uint32_t>(output.positions.size());
                output.positions.push_back(clusters[clusterIds[i]].position);
                output.texcoords.push_back(mesh.texcoords[i]);
                // Match the static vertex shader's transformation.
                const auto normal = linear * mesh.normals[i];
                const float length2 = glm::dot(normal, normal);
                output.normals.push_back(length2 > 0.f && std::isfinite(length2)
                    ? normal / std::sqrt(length2) : glm::vec3(0, 1, 0));
            }
            output.indices.push_back(remap[i]);
        };
        double sourceArea = 0.0, proxyArea = 0.0;
        for (size_t i = 0; i < mesh.indices.size(); i += 3) {
            const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
            const auto u = clusterIds[a], v = clusterIds[b], w = clusterIds[c];
            const auto source = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
            sourceArea += glm::length(source);
            if (u == v || v == w || w == u) continue;
            const auto proxy = glm::cross(clusters[v].position - clusters[u].position,
                                          clusters[w].position - clusters[u].position);
            if (!(glm::dot(source, proxy) > 0.f)) continue;
            proxyArea += glm::length(proxy);
            emit(a);
            emit(b);
            emit(c);
        }
        // Small displacement alone is insufficient for fences, foliage and
        // window frames: many narrow strips can vanish all at once. Retry
        // with a finer grid if too much surface is lost or stretched.
        const double minimum = step == ParentStep ? 0.25 : 0.40;
        if (proxyArea < minimum * sourceArea || proxyArea > 1.5 * sourceArea)
            return -1.f;
        return std::sqrt(maxSquaredError);
    }
};

struct Candidate {
    HlodCell cell;
    Box bounds;
    std::map<uint32_t, EngineMesh> meshes;
    size_t indexCount = 0;

    bool Append(Simplifier& simplifier, const EngineModel& model, uint32_t part,
                const RenderBounds& partBounds, float step) {
        const auto& instance = model.scenes[part];
        const auto& mesh = model.meshes[instance.meshIndex];
        auto& dest = meshes[mesh.materialIndex];
        const size_t vertices = dest.positions.size(), indices = dest.indices.size();
        const auto error = simplifier.Append(mesh, instance.transform, step, dest);
        const size_t added = dest.indices.size() - indices;
        // Sparse geometry stays on the normal instanced path. Never let an
        // isolated small object disappear completely at either level.
        if (error <= 0.f || added == 0 || added * 5 > mesh.indices.size() * 3) {
            dest.positions.resize(vertices);
            dest.normals.resize(vertices);
            dest.texcoords.resize(vertices);
            dest.indices.resize(indices);
            if ((error < 0.f || added == 0) && step == LeafStep)
                return Append(simplifier, model, part, partBounds, DetailStep);
            return false;
        }
        indexCount += added;
        bounds.Add(partBounds);
        cell.parts.push_back(part);
        cell.error = std::max(cell.error, error);
        return true;
    }

    size_t Bytes() const {
        size_t bytes = indexCount * sizeof(uint32_t);
        for (const auto& [material, mesh] : meshes)
            bytes += mesh.positions.size() * (2 * sizeof(glm::vec3) + sizeof(glm::vec2));
        return bytes;
    }

    uint32_t Commit(HlodData& tree, std::vector<EngineMesh>& proxies) {
        cell.bounds = bounds.Bounds();
        for (auto& [material, mesh] : meshes) {
            if (mesh.indices.empty()) continue;
            Box box;
            for (const auto& position : mesh.positions) box.Add(position);
            mesh.localAabbMin = box.lo;
            mesh.localAabbMax = box.hi;
            mesh.materialIndex = material;
            cell.proxies.push_back({static_cast<uint32_t>(proxies.size()), material, box.Bounds()});
            proxies.push_back(std::move(mesh));
        }
        tree.cells.push_back(std::move(cell));
        return static_cast<uint32_t>(tree.cells.size() - 1);
    }
};

bool Eligible(const EngineMesh& mesh, const std::vector<EngineMaterial>& materials) {
    if (mesh.isSkinned || mesh.materialIndex >= materials.size() ||
        mesh.indices.size() < 3 * 48 || mesh.indices.size() % 3 ||
        mesh.positions.empty() || mesh.normals.size() != mesh.positions.size() ||
        mesh.texcoords.size() != mesh.positions.size()) return false;
    const auto& material = materials[mesh.materialIndex];
    if (material.RequiresBlending() || material.alphaMaskTexture >= 0) return false;
    for (auto index : mesh.indices)
        if (index >= mesh.positions.size()) return false;
    return true;
}

// Some city exports contain a single kilometre-wide primitive for every
// tree of a given material. Its AABB always reaches the viewer. Partition
// those faces without simplifying or cutting through a triangle. Use the
// original local coordinates to keep edge pixels and shading unchanged.
void PartitionSpanningPart(const EngineModel& model, uint32_t part, RenderBounds bounds,
    HlodData& tree, std::vector<EngineMesh>& proxies, size_t& bytes) {
    const auto& instance = model.scenes[part];
    const auto& mesh = model.meshes[instance.meshIndex];
    constexpr size_t stride = 2 * sizeof(glm::vec3) + sizeof(glm::vec2);
    const auto indexBytes = mesh.indices.size() * sizeof(uint32_t);
    if (bytes + indexBytes + mesh.positions.size() * stride > ProxyBudget) return;
    // Keep smaller parts in coarser tiles so that the indirect command
    // count stays proportional to the amount of geometry we can reject.
    const float tileSize = mesh.indices.size() >= 3 * 80000 ? 160.f : 320.f;
    std::map<Tile, std::vector<uint32_t>> tiles;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto* face = mesh.indices.data() + i;
        const glm::vec3 center = (mesh.positions[face[0]] + mesh.positions[face[1]] +
            mesh.positions[face[2]]) / 3.f;
        const glm::vec3 point(instance.transform * glm::vec4(center, 1));
        if (!(std::abs(point.x) < 1e7f && std::abs(point.z) < 1e7f)) return;
        auto& bucket = tiles[{int(std::floor(point.x / tileSize)), int(std::floor(point.z / tileSize))}];
        bucket.insert(bucket.end(), face, face + 3);
    }
    if (tiles.size() < 2 || tiles.size() > 256) return;
    HlodCell cell;
    cell.parts.push_back(part);
    cell.bounds = bounds;
    cell.error = 0; // lossless, single-source partitions retain the part transform
    std::vector<uint32_t> remap(mesh.positions.size(), UINT32_MAX);
    const auto first = proxies.size();
    size_t cost = indexBytes;
    for (auto& [tile, indices] : tiles) {
        auto& out = proxies.emplace_back();
        out.materialIndex = mesh.materialIndex;
        out.indices.reserve(indices.size());
        Box box;
        for (auto index : indices) {
            auto& to = remap[index];
            if (to == UINT32_MAX) {
                to = uint32_t(out.positions.size());
                out.positions.push_back(mesh.positions[index]);
                out.normals.push_back(mesh.normals[index]);
                out.texcoords.push_back(mesh.texcoords[index]);
                box.Add(mesh.positions[index]);
            }
            out.indices.push_back(to);
        }
        for (auto index : indices) remap[index] = UINT32_MAX;
        cost += out.positions.size() * stride;
        if (bytes + cost > ProxyBudget) {
            proxies.resize(first);
            return;
        }
        out.localAabbMin = box.lo;
        out.localAabbMax = box.hi;
        cell.proxies.push_back({uint32_t(proxies.size() - 1), mesh.materialIndex, box.Bounds()});
    }
    bytes += cost;
    tree.roots.push_back(uint32_t(tree.cells.size()));
    tree.cells.push_back(std::move(cell));
}

} // namespace

HlodData BuildHlod(const EngineModel& model, std::vector<EngineMesh>& proxies, void (*poll)()) {
    proxies.clear();
    HlodData tree;
    std::vector<bool> eligible;
    for (const auto& mesh : model.meshes) eligible.push_back(Eligible(mesh, model.materials));
    std::vector<RenderBounds> bounds(model.scenes.size());
    std::vector<uint32_t> spanning;
    std::map<Tile, std::vector<uint32_t>> leaves, parents;
    for (uint32_t part = 0; part < model.scenes.size(); ++part) {
        const auto& instance = model.scenes[part];
        if (instance.skinIndex >= 0 || instance.meshIndex >= eligible.size() ||
            !eligible[instance.meshIndex]) continue;
        const auto& mesh = model.meshes[instance.meshIndex];
        const auto b = MakeRenderBounds(mesh.localAabbMin, mesh.localAabbMax, instance.transform);
        if (!b.Valid() || glm::any(glm::greaterThan(glm::abs(b.center), glm::vec3(1e7f)))) continue;
        bounds[part] = b;
        if (glm::any(glm::greaterThan(b.halfExtent, glm::vec3(LeafSize)))) {
            if (std::max(b.halfExtent.x, b.halfExtent.z) >= 160.f && mesh.indices.size() >= 3 * 10000)
                spanning.push_back(part);
            continue;
        }
        leaves[{int(std::floor(b.center.x / LeafSize)), int(std::floor(b.center.z / LeafSize))}].push_back(part);
    }

    using Clock = std::chrono::steady_clock;
    auto lastPoll = Clock::now();
    auto pollEvents = [&] {
        if (poll && Clock::now() - lastPoll >= std::chrono::milliseconds(50)) {
            poll();
            lastPoll = Clock::now();
        }
    };
    size_t bytes = 0;
    Simplifier simplifier;
    for (const auto& [tile, parts] : leaves) {
        Candidate leaf;
        for (auto part : parts) {
            leaf.Append(simplifier, model, part, bounds[part], LeafStep);
            pollEvents();
        }
        if (leaf.cell.parts.empty() || bytes + leaf.Bytes() > ProxyBudget) continue;
        bytes += leaf.Bytes();
        const Tile parent{int(std::floor(tile.first * 0.5)), int(std::floor(tile.second * 0.5))};
        parents[parent].push_back(leaf.Commit(tree, proxies));
    }

    for (const auto& [tile, children] : parents) {
        Candidate parent;
        size_t childIndices = 0, childParts = 0;
        for (auto child : children) {
            const auto& leaf = tree.cells[child];
            childParts += leaf.parts.size();
            for (const auto& proxy : leaf.proxies)
                childIndices += proxies[proxy.meshIndex].indices.size();
            for (auto part : leaf.parts) {
                // Build from originals so errors never accumulate. A part that
                // cannot be simplified further reuses the same finer grid.
                if (!parent.Append(simplifier, model, part, bounds[part], ParentStep))
                    parent.Append(simplifier, model, part, bounds[part], LeafStep);
                pollEvents();
            }
            parent.cell.error = std::max(parent.cell.error, leaf.error);
        }
        if (parent.cell.parts.size() != childParts ||
            parent.indexCount * 5 > childIndices * 4 || bytes + parent.Bytes() > ProxyBudget) {
            tree.roots.insert(tree.roots.end(), children.begin(), children.end());
            continue;
        }
        bytes += parent.Bytes();
        parent.cell.children = children;
        tree.roots.push_back(parent.Commit(tree, proxies));
    }
    for (auto part : spanning) {
        PartitionSpanningPart(model, part, bounds[part], tree, proxies, bytes);
        pollEvents();
    }
    return tree;
}

} // namespace engine

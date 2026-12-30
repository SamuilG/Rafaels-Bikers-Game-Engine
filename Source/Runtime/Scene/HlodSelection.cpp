#include "HlodSelection.hpp"
#include "ModelAsset.hpp"
#include <algorithm>
#include <cmath>

namespace engine {
namespace {
RenderBounds WorldBounds(RenderBounds b, const glm::mat4& transform) {
    return TransformBounds(b.center - b.halfExtent, b.center + b.halfExtent, transform);
}

bool Matches(const glm::mat4& a, const glm::mat4& b) {
    // Allow roundoff when the editor reparents a part under the import root.
    for (int i = 0; i < 4; ++i) {
        if (a[i] != b[i] && !glm::all(glm::lessThanEqual(glm::abs(a[i] - b[i]),
            glm::vec4(i == 3 ? 0.001f : 0.00001f)))) return false;
    }
    return true;
}
} // namespace

void HlodSelection::Add(const std::shared_ptr<const ModelAsset>& asset,
    const glm::mat4& transform, std::vector<uint64_t> entities) {
    if (asset->hlod.roots.empty() || entities.size() != asset->model.scenes.size()) return;
    mRevision = 0;
    mInstances.push_back({asset, transform, std::move(entities),
        std::vector<uint8_t>(asset->hlod.cells.size()), {}, {}});
}

const HlodFrame* HlodSelection::Select(std::span<const RenderBatch> candidates,
    glm::vec3 eye, float focalPixels, float pixelError, std::span<const glm::vec3> portalEyes,
    uint64_t sourceRevision, bool preserveEmitters) {
    if (mInstances.empty() || !(focalPixels > 0 && pixelError > 0)) return nullptr;
    if (std::erase_if(mInstances, [](const auto& group) { return group.asset.expired(); })) mRevision = 0;
    if (mInstances.empty()) return nullptr;
    const bool refresh = !sourceRevision || mRevision != sourceRevision || mPreserveEmitters != preserveEmitters;
    mPreserveEmitters = preserveEmitters;
    bool cacheable = true;
    mSelected.clear();

    // Flecs recycles the lower 32-bit index. Always verify the full ID,
    // including generation, even for entries left over from older frames.
    if (refresh) for (uint32_t i = 0; i < candidates.size(); ++i) {
        const uint32_t slot = uint32_t(candidates[i].entityId);
        if (slot >= (1u << 22)) continue; // Sparse/external IDs keep the original mesh.
        if (slot >= mLookup.size()) mLookup.resize(std::max(size_t(slot) + 1, mLookup.size() * 2), UINT32_MAX);
        mLookup[slot] = i;
    }
    for (size_t instance = 0; instance < mInstances.size(); ++instance) {
        auto& group = mInstances[instance];
        auto asset = group.asset.lock();
        if (!asset) continue;
        const auto& model = asset->model;
        const auto& tree = asset->hlod;
        auto lookup = [&](uint32_t part) {
            const auto id = group.entities[part];
            const auto slot = uint32_t(id);
            const auto i = slot < mLookup.size() ? mLookup[slot] : UINT32_MAX;
            return i < candidates.size() && candidates[i].entityId == id ? i : UINT32_MAX;
        };
        // Reparenting or moving an entire import changes the common transform.
        // Only adopt a new placement if two probes agree. Each replaced part
        // is still validated below, including the probes and all siblings.
        const auto count = uint32_t(group.entities.size());
        auto matchesPlacement = [&](uint32_t part, const glm::mat4& placement) {
            const auto i = lookup(part);
            return i != UINT32_MAX && Matches(candidates[i].transform, placement * model.scenes[part].transform);
        };
        if (refresh && count >= 3 && !matchesPlacement(0, group.transform) && !matchesPlacement(count / 2, group.transform)) {
            for (auto part : {0u, count / 2, count - 1}) {
                const auto i = lookup(part);
                const auto& source = model.scenes[part].transform;
                if (i == UINT32_MAX || !(std::abs(glm::determinant(source)) > 1e-9f)) continue;
                auto placement = candidates[i].transform * glm::inverse(source);
                placement[0].w = placement[1].w = placement[2].w = 0;
                placement[3].w = 1;
                const int votes = int(matchesPlacement(0, placement)) + int(matchesPlacement(count / 2, placement))
                    + int(matchesPlacement(count - 1, placement));
                if (votes >= 2) {
                    group.transform = placement;
                    break;
                }
            }
        }
        const auto& transform = group.transform;
        const glm::mat3 linear(transform);
        // Bound the maximum stretch by the row sum of |A^T A|. This is
        // exact for non-uniform scale + rotation, and conservative for shear.
        const glm::mat3 gram = glm::transpose(linear) * linear;
        const auto sums = glm::abs(gram[0]) + glm::abs(gram[1]) + glm::abs(gram[2]);
        const float scale = std::sqrt(std::max({sums.x, sums.y, sums.z}));
        if (!(scale > 0.0f && std::isfinite(scale))) continue;

        const bool identity = transform == glm::mat4(1);
        if (refresh) {
            group.eligible.assign(tree.cells.size(), -1);
            group.bounds.resize(tree.cells.size());
            for (size_t i = 0; i < tree.cells.size(); ++i)
                group.bounds[i] = WorldBounds(tree.cells[i].bounds, transform);
        }
        auto unchanged = [&](uint32_t part) {
            const auto i = lookup(part);
            if (i == UINT32_MAX) return false;
            const auto& batch = candidates[i];
            const auto& source = model.scenes[part];
            // A member reclassified as dynamic can move or disappear without
            // invalidating the static revision. Revalidate such groups next frame.
            cacheable &= batch.isStatic;
            // A proxy combines original IDs. Keep potential sampled emitters separate
            // until the independent lighting pass can identify the actual sources.
            if (preserveEmitters) {
                const auto material = model.meshes[source.meshIndex].materialIndex;
                if (material < model.materials.size()) {
                    const auto& m = model.materials[material];
                    if (m.emissiveTexture < 0 && glm::vec3(m.emissiveFactor) != glm::vec3(0)) return false;
                }
            }
            return batch.meshIndex == asset->firstMesh + source.meshIndex &&
                batch.materialIndex == asset->firstMaterial + model.meshes[source.meshIndex].materialIndex &&
                !batch.materialInstance && batch.ditherFade == 1.0f && batch.castShadow &&
                !batch.isSkinned && !batch.isPortalClone && !batch.mainViewOnly &&
                batch.clipPlane == glm::vec4(0) &&
                Matches(batch.transform, identity ? source.transform : transform * source.transform);
        };
        auto visit = [&](auto&& self, uint32_t index) -> void {
            const auto& cell = tree.cells[index];
            const auto& box = group.bounds[index];
            // Protect detail at both ends of a crossing without switching the
            // entire city back to source meshes when a portal becomes visible.
            const auto distanceSquared = [&](glm::vec3 position) {
                const auto delta = glm::max(glm::abs(position - box.center) - box.halfExtent, glm::vec3(0));
                return glm::dot(delta, delta);
            };
            float distance2 = distanceSquared(eye);
            for (const auto& position : portalEyes)
                distance2 = std::min(distance2, distanceSquared(position));
            // Keep a near-field guard for thin details that can disappear
            // even when the vertex displacement is small. Use the closest
            // point of the whole cell and different entry/exit thresholds.
            const float error = std::max(cell.error, cell.children.empty() ? 0.25f : 0.6f);
            const float threshold = scale * error * focalPixels / pixelError * (group.active[index] ? 0.90f : 1.0f);
            const bool lossless = cell.error == 0.f;
            const bool distant = lossless || distance2 > threshold * threshold;
            auto& eligible = group.eligible[index];
            if (distant && eligible < 0)
                eligible = std::all_of(cell.parts.begin(), cell.parts.end(), unchanged);
            const bool use = distant && eligible > 0;
            group.active[index] = use;
            if (!use) {
                for (auto child : cell.children) self(self, child);
                return;
            }
            mSelected.push_back({instance, index});
        };
        for (auto root : tree.roots) visit(visit, root);
    }

    // The threshold and portal decisions still run every frame. Only rebuild
    // substitution lists when a cell actually switches or its inputs changed.
    if (!refresh && cacheable && mSelected == mPrevious) {
        // The packed dynamic tail may have shrunk without moving any proxy.
        mFrame.replaced.resize(candidates.size(), 0);
        return mFrame.cells ? &mFrame : nullptr;
    }
    mRevision = cacheable ? sourceRevision : 0;
    mPrevious.swap(mSelected);
    ++mFrame.generation;
    mFrame.cells = uint32_t(mPrevious.size());
    mFrame.parts = 0;
    mFrame.replaced.assign(candidates.size(), 0);
    size_t proxyCount = 0;
    size_t cursor = 0;
    while (cursor < mPrevious.size()) {
        const auto instance = mPrevious[cursor].instance;
        const auto& group = mInstances[instance];
        auto asset = group.asset.lock();
        if (!asset) { mRevision = 0; return nullptr; }
        while (cursor < mPrevious.size() && mPrevious[cursor].instance == instance) {
            const auto& cell = asset->hlod.cells[mPrevious[cursor++].cell];
            // Eligibility checked every full entity ID before selecting this cell.
            const auto lookup = [&](uint32_t part) { return mLookup[uint32_t(group.entities[part])]; };
            mFrame.parts += uint32_t(cell.parts.size());
            for (auto part : cell.parts) mFrame.replaced[lookup(part)] = 1;
            const auto& placement = cell.error == 0.f ? candidates[lookup(cell.parts.front())].transform : group.transform;
            for (const auto& proxy : cell.proxies) {
                // The view list copies these batches before resolving materials
                // or changing temporal state. Keep the immutable bounds for
                // stable cells. The full member ID guards recycled mesh slots.
                const auto mesh = asset->firstProxyMesh + proxy.meshIndex;
                const auto id = group.entities[cell.parts.front()];
                if (proxyCount == mFrame.proxies.size()) mFrame.proxies.emplace_back();
                auto& batch = mFrame.proxies[proxyCount++];
                if (!refresh && batch.entityId == id && batch.meshIndex == mesh && batch.transform == placement) continue;
                batch.meshIndex = mesh;
                // Proxies have immutable geometry. Shadow history also checks
                // their placement and membership every time the cut changes.
                batch.isStatic = true;
                batch.materialIndex = asset->firstMaterial + proxy.materialIndex;
                batch.transform = placement;
                batch.bounds = WorldBounds(proxy.bounds, placement);
                // Temporal keys include the mesh slot. Reusing a member ID
                // distinguishes multiple imports without creating ECS objects.
                batch.entityId = id;
            }
        }
    }
    mFrame.proxies.resize(proxyCount);
    return mFrame.cells ? &mFrame : nullptr;
}
} // namespace engine

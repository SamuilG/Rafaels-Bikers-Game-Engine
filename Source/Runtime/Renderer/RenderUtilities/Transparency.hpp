#pragma once
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <span>

namespace engine {
inline bool IsBlendMaterial(uint32_t index, std::span<const EngineMaterial> materials) {
    return index < materials.size() && materials[index].RequiresBlending();
}
struct TransparentDraw {
    const RenderBatch* batch;
    bool skinned;
    float viewDepth;
};
// Sort rigid and skeletal draws together. Bounds centers provide a stable
// object-level approximation; intersecting transparent meshes still need OIT.
inline std::vector<TransparentDraw> SortTransparency(std::span<const RenderBatch> rigid,
    std::span<const RenderBatch> skinned, std::span<const EngineMaterial> materials,
    std::span<const EngineMesh> meshes, const glm::mat4& camera, bool portal = false) {
    std::vector<TransparentDraw> result;
    auto append = [&](auto batches, bool skin) {
        for (const auto& batch : batches) {
            if (!IsBlendMaterial(batch.materialIndex, materials) || batch.meshIndex >= meshes.size() || (portal && batch.mainViewOnly)) continue;
            const auto& mesh = meshes[batch.meshIndex];
            const auto center = (mesh.localAabbMin + mesh.localAabbMax) * 0.5f;
            result.push_back({&batch, skin, (camera * batch.transform * glm::vec4(center, 1)).z});
        }
    };
    append(rigid, false); append(skinned, true);
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.viewDepth < b.viewDepth; });
    return result;
}
}

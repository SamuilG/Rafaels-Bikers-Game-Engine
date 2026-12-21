#pragma once

#include <cstdint>
#include <optional>
#include <vector>
#include "MaterialInstance.hpp"
#include <glm/glm.hpp>
#include "../Renderer/RenderUtilities/frustum.hpp"

// CPU draw contract shared by scene preparation and GPU recording. It carries
// opaque IDs for grouping/attachment and has no ECS, physics, or game headers.
struct RenderBatch {
    std::uint32_t meshIndex;
    std::uint32_t materialIndex;
    glm::mat4 transform;
    // Camera cutout fade. 1 closes the cutout, 0 opens it to its full radius.
    float ditherFade = 1.0f;
    std::uint64_t entityId = 0;
    std::uint32_t compoundBodyID = UINT32_MAX;
    bool castShadow = true;
    bool isSkinned = false;
    bool isStatic = false;
    std::uint32_t boneBaseIndex = 0;
    std::uint64_t attachedEntityId = 0;
    glm::vec4 clipPlane = glm::vec4(0.0f);
    bool isPortalClone = false;
    // Draw in the viewer's scene, including when portal views reuse its batch list.
    bool mainViewOnly = false;
    engine::RenderBounds bounds;
    std::optional<MaterialInstance> materialInstance;
    std::uint32_t boneCount = 0; // length of this shared palette, independent of draw order
};

namespace engine {
// Delta from the preceding prepared rigid snapshot. Consumers that miss a
// snapshot must refresh their cached slot mappings from the full batch list.
struct RigidBatchChanges {
    std::uint64_t sequence{};
    bool layoutChanged{}, materialsChanged{};
    std::vector<std::uint32_t> moved;
};
}

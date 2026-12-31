#include "MousePicker.hpp"
#include "EditorMeshPicking.hpp"
#include "EditorViewportRouting.hpp"
#include "../Scene/SceneHierarchy.hpp"
#include <limits>
#include <vector>

namespace engine {

    flecs::entity MousePicker::PickEntity(
        float mouseX, float mouseY,
        float screenWidth, float screenHeight,
        const glm::mat4& camera2world,
        const glm::mat4& projection,
        SceneManager* sceneManager)
    {
        if (!sceneManager || screenWidth <= 0.0f || screenHeight <= 0.0f) return flecs::entity::null();

        const auto ndc = editor_viewport::CanvasNdc({mouseX, mouseY}, {screenWidth, screenHeight});
        const auto rayDirWorld = editor_viewport::CanvasRayDirection(ndc, projection, camera2world);
        const glm::vec3 rayOriginWorld(camera2world[3]);

        const editor_mesh_picking::Ray ray{rayOriginWorld, rayDirWorld};
        const auto& meshes = sceneManager->get_model().meshes;
        double closest = std::numeric_limits<double>::infinity();
        auto picked = flecs::entity::null();
        std::vector<glm::vec3> posed;
        // Only evaluate on a viewport click. Rigid draws share the renderer's
        // CPU geometry and bounds. A skinned draw can leave its rest-pose box.
        sceneManager->get_world().each([&](flecs::entity entity, const MeshComponent& component,
                                            const WorldTransform& world) {
            if (component.meshIndex >= meshes.size() || !scene_hierarchy::Visible(entity)) return;
            const auto& mesh = meshes[component.meshIndex];
            std::span<const glm::vec3> positions = mesh.positions;
            auto lo = mesh.localAabbMin, hi = mesh.localAabbMax;
            if (mesh.isSkinned && entity.has<SkinComponent>() &&
                mesh.jointIndices.size() == positions.size() && mesh.jointWeights.size() == positions.size()) {
                const auto& bones = entity.get<SkinComponent>().Palette();
                posed.resize(positions.size());
                lo = glm::vec3(std::numeric_limits<float>::max());
                hi = -lo;
                for (std::size_t i = 0; i < positions.size(); ++i) {
                    glm::vec4 point(0.0f);
                    for (int j = 0; j < 4; ++j) {
                        const auto joint = mesh.jointIndices[i][j];
                        if (joint < bones.size()) point += (bones[joint] * glm::vec4(positions[i], 1)) * mesh.jointWeights[i][j];
                    }
                    posed[i] = point.w > 1e-6f ? glm::vec3(point) / point.w : positions[i];
                    lo = glm::min(lo, posed[i]);
                    hi = glm::max(hi, posed[i]);
                }
                positions = posed;
            }
            if (editor_mesh_picking::PickCloser(ray, world.matrix, lo, hi, positions, mesh.indices, closest)) {
                picked = entity;
            }
        });
        if (IsEntityAlive(picked)) return picked;

        // A compound collider may cover multiple leaves. Prefer an exact surface hit.
        const auto body = sceneManager->raycast_entity(rayOriginWorld, rayDirWorld);
        return IsEntityAlive(body) && scene_hierarchy::Visible(body) ? body : flecs::entity::null();
    }

} // namespace engine

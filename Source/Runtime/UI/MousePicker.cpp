#include "MousePicker.hpp"
#include "EditorViewportRouting.hpp"
#include "../Scene/SceneManager.hpp"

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
        glm::vec3 rayOriginWorld = glm::vec3(camera2world[3]); // 相机的世界坐标就是射线的起点

        //SceneManager 的 Jolt 物理射线检测接口
        return sceneManager->raycast_entity(rayOriginWorld, rayDirWorld);
    }

} // namespace engine
#pragma once

#include "SpaceBikeConfig.hpp"
#include "SpaceBikeController.hpp"
#include "SpaceBikeMath.hpp"

#include "Runtime/Physics/PhysicsSystem.hpp"
#include "Runtime/Scene/GameScene.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/UserState/GameplayState.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>

#include <flecs.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <vector>

namespace engine {
class AnimationSystem;
class AudioSystem;
class EventSystem;
class InputSystem;
class RenderSystem;
}

namespace engine::spacebike {

// Micro-planet + space-bike prototype scene (Docs/SpaceBikeHandoff.md).
// Owns its meshes/materials, Jolt bodies, lights, chase camera and telemetry.
class SpaceBikeScene final : public GameScene {
public:
    SpaceBikeScene();
    explicit SpaceBikeScene(SpaceBikeConfig config);
    ~SpaceBikeScene() override = default;

    void Init(RenderSystem* render, SceneManager* scene, PhysicsSystem* physics,
        InputSystem* input, EventSystem* eventSys, GameplayState* state,
        AnimationSystem* anima, AudioSystem* audio) override;

    void Update(float dt) override;
    void RefreshPlayerMotion(float dt) override;
    void RefreshEditorCameraPreview() override;
    void Shutdown() override;

private:
    VehicleInput SampleInput() const;
    void UpdateChaseCamera(const glm::vec3& position, const glm::quat& attitude, float dt, bool snap);
    void LogTelemetry(float dt, bool teleported);

    SpaceBikeConfig mConfig;
    SpaceBikeController mController;

    RenderSystem* m_render = nullptr;
    SceneManager* m_scene = nullptr;
    PhysicsSystem* m_physics = nullptr;
    InputSystem* m_input = nullptr;
    EventSystem* m_event = nullptr;
    GameplayState* mState = nullptr;
    AnimationSystem* m_anima = nullptr;
    AudioSystem* m_audio = nullptr;

    std::vector<flecs::entity> mBodyEntities;
    std::vector<JPH::BodyID> mBodyIds;
    std::vector<flecs::entity> mMarkerEntities;
    std::vector<flecs::entity> mLightEntities;
    flecs::entity mBikeEntity;
    JPH::BodyID mBikeBodyId;

    // Per-frame scratch, reserved once in Init so Update does not allocate.
    std::vector<glm::vec3> mCurrentCenters;
    BodyCenterScratch mCenterScratch;
    std::vector<BodySnapshot> mSnapshots;

    ChaseCameraState mCameraState;
    double mSimTime = 0.0;
    float mTelemetryLogTimer = 0.0f;
    DrivingState mLastLoggedState = DrivingState::Surface;
    int mLastLoggedTarget = -2; // no log yet; neither a body index nor -1 (no target)
    bool mHasLogged = false;
};

} // namespace engine::spacebike
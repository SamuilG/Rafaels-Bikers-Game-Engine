#pragma once

#include "SpaceBikeConfig.hpp"
#include "SpaceBikeMath.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <vector>

namespace engine::spacebike {

enum class DrivingState {
    Surface,
    TakingOff,
    Flying,
    Landing,
};

const char* DrivingStateName(DrivingState state);

struct VehicleInput {
    float forward = 0.0f;  // +1 = W, -1 = S
    float steer = 0.0f;    // +1 = A (left), -1 = D (right)
    float vertical = 0.0f; // +1 = Space (up), -1 = Ctrl (down)
    bool boost = false;    // Shift
    bool mouseCaptured = false;
    glm::vec2 mouseDelta{0.0f};

    bool SpaceHeld() const { return vertical > 0.5f; }
    bool CtrlHeld() const { return vertical < -0.5f; }
};

struct BodySnapshot {
    glm::vec3 center{0.0f};
    glm::vec3 nextCenter{0.0f};
    float radius = 1.0f;

    glm::vec3 Velocity(float dt) const {
        return dt > 0.0f ? (nextCenter - center) / dt : glm::vec3(0.0f);
    }
};

struct ControlOutput {
    glm::quat orientation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 worldVelocity{0.0f};
    bool teleport = false;
    glm::vec3 teleportPosition{0.0f};
    glm::quat teleportRotation{1.0f, 0.0f, 0.0f, 0.0f};
};

struct SpaceBikeTelemetry {
    DrivingState state = DrivingState::Surface;
    int targetBody = 0;
    float clearance = 0.0f;
    float relativeSpeed = 0.0f;
    float requiredLiftSpeed = 0.0f;
};

class SpaceBikeController {
public:
    SpaceBikeController() = default;

    void Initialize(const SpaceBikeConfig& config, const std::vector<glm::vec3>& initialCenters);

    ControlOutput Update(float dt, const VehicleInput& input, const std::vector<BodySnapshot>& bodies,
        const glm::vec3& position, const glm::vec3& worldVelocity);

    DrivingState State() const { return mState; }
    int TargetBody() const { return mTargetBody; }
    const glm::quat& Orientation() const { return mAttitude; }
    const glm::vec3& Forward() const { return mForward; }
    const glm::vec3& SpawnPosition() const { return mSpawnPosition; }
    const glm::quat& SpawnRotation() const { return mSpawnRotation; }
    const SpaceBikeTelemetry& Telemetry() const { return mTelemetry; }
    float LiftSpeed() const { return mLiftSpeed; }
    float TargetHeight() const { return mTargetHeight; }
    bool AutoLandArmed() const { return mAutoLandArmed; }

private:
    // Result of the per-step surface probe shared by Surface, TakingOff and Landing.
    struct SurfaceProbe {
        glm::vec3 up{0.0f, 1.0f, 0.0f};
        glm::vec3 bodyVelocity{0.0f};
        RelativeKinematics kinematics;
    };

    void ResetDrivingState();
    void EnterFlying(bool suppressReentry);
    SurfaceProbe ProbeTargetSurface(float dt, const VehicleInput& input,
        const std::vector<BodySnapshot>& bodies, const glm::vec3& position,
        const glm::vec3& worldVelocity);
    ControlOutput MakeRespawnOutput();
    void UpdateTelemetry(float dt, const std::vector<BodySnapshot>& bodies,
        const glm::vec3& position, const glm::vec3& worldVelocity);

    bool UpdateSurface(float dt, const VehicleInput& input, const std::vector<BodySnapshot>& bodies,
        const glm::vec3& position, const glm::vec3& worldVelocity, ControlOutput& output);
    bool UpdateTakingOff(float dt, const VehicleInput& input, const std::vector<BodySnapshot>& bodies,
        const glm::vec3& position, const glm::vec3& worldVelocity, ControlOutput& output);
    bool UpdateFlying(float dt, const VehicleInput& input, const std::vector<BodySnapshot>& bodies,
        const glm::vec3& position, const glm::vec3& worldVelocity, ControlOutput& output);
    bool UpdateLanding(float dt, const VehicleInput& input, const std::vector<BodySnapshot>& bodies,
        const glm::vec3& position, const glm::vec3& worldVelocity, ControlOutput& output);

    SpaceBikeConfig mConfig;
    DrivingState mState = DrivingState::Surface;
    int mTargetBody = 0;
    glm::quat mAttitude{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 mForward{1.0f, 0.0f, 0.0f};
    glm::vec3 mLastUp{0.0f, 1.0f, 0.0f};
    float mTargetHeight = 0.5f;
    float mLiftSpeed = 0.0f;
    bool mAutoLandArmed = false;
    float mAutoLandSuppressTimer = 0.0f;
    glm::vec3 mSpawnPosition{0.0f};
    glm::quat mSpawnRotation{1.0f, 0.0f, 0.0f, 0.0f};
    SpaceBikeTelemetry mTelemetry;
};

} // namespace engine::spacebike
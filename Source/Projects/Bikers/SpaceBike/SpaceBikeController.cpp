#include "SpaceBikeController.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace engine::spacebike {

namespace {

constexpr float kDegenerateDistanceSquared = 1.0e-6f;
constexpr float kTakeoffLiftAcceleration = 5.0f; // m/s², handoff §5 mixed takeoff

float ApproachScalar(float current, float target, float maxDelta) {
    const float delta = target - current;
    if (std::abs(delta) <= maxDelta) return target;
    return current + (delta > 0.0f ? maxDelta : -maxDelta);
}

glm::vec3 ApproachVector(const glm::vec3& current, const glm::vec3& target, float maxDelta) {
    const glm::vec3 delta = target - current;
    const float distance = glm::length(delta);
    if (!(distance > 1.0e-6f) || distance <= maxDelta) return target;
    return current + delta * (maxDelta / distance);
}

glm::vec3 ClampLength(const glm::vec3& value, float maxLength) {
    const float length = glm::length(value);
    if (!(length > maxLength) || length <= 1.0e-6f) return value;
    return value * (maxLength / length);
}

glm::quat SlerpShortest(const glm::quat& from, const glm::quat& to, float alpha) {
    glm::quat target = to;
    if (glm::dot(from, target) < 0.0f) target = -target;
    return glm::normalize(glm::slerp(from, target, alpha));
}

bool IsFiniteQuat(const glm::quat& value) {
    return std::isfinite(value.w) && std::isfinite(value.x) &&
        std::isfinite(value.y) && std::isfinite(value.z);
}

VehicleInput SanitizeInput(const VehicleInput& raw) {
    VehicleInput clean = raw;
    const auto axis = [](float value) {
        return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
    };
    clean.forward = axis(raw.forward);
    clean.steer = axis(raw.steer);
    clean.vertical = axis(raw.vertical);
    clean.mouseDelta.x = std::isfinite(raw.mouseDelta.x)
        ? std::clamp(raw.mouseDelta.x, -400.0f, 400.0f) : 0.0f;
    clean.mouseDelta.y = std::isfinite(raw.mouseDelta.y)
        ? std::clamp(raw.mouseDelta.y, -400.0f, 400.0f) : 0.0f;
    return clean;
}

void AdvanceSurfaceForward(glm::vec3& forward, glm::vec3& lastUp, const glm::vec3& newUp,
    float steer, float dt, float turnRate) {
    const glm::quat carry = RotationBetweenVectors(lastUp, newUp);
    glm::vec3 tangent = ProjectOntoTangent(carry * forward, newUp);
    if (glm::dot(tangent, tangent) <= 1.0e-8f) tangent = ChooseTangentReference(newUp);
    tangent = SafeNormalize(tangent, ChooseTangentReference(newUp));
    if (std::abs(steer) > 1.0e-5f) {
        const glm::quat steering = glm::angleAxis(steer * turnRate * dt, newUp);
        tangent = SafeNormalize(steering * tangent, tangent);
    }
    forward = tangent;
    lastUp = newUp;
}

glm::vec3 ComputeDriveTangentCommand(const VehicleConfig& vehicle, const VehicleInput& input,
    const RelativeKinematics& kinematics, const glm::vec3& forward, float dt) {
    const float signedSpeed = glm::dot(kinematics.tangentVelocity, forward);
    float targetSpeed = 0.0f;
    if (input.forward > 0.5f) {
        targetSpeed = input.boost ? vehicle.boostSpeed : vehicle.cruiseSpeed;
    } else if (input.forward < -0.5f) {
        targetSpeed = signedSpeed > 0.5f ? 0.0f : -vehicle.reverseSpeed;
    }
    const bool accelerating = std::abs(signedSpeed) <= 1.0e-4f ||
        (signedSpeed > 0.0f && targetSpeed > signedSpeed) ||
        (signedSpeed < 0.0f && targetSpeed < signedSpeed);
    const float rate = accelerating ? vehicle.driveAcceleration : vehicle.brakeDeceleration;
    const float desiredSpeed = ApproachScalar(signedSpeed, targetSpeed, rate * dt);
    return forward * desiredSpeed;
}

glm::vec3 SurfaceFollowVelocity(const VehicleConfig& vehicle, const glm::vec3& position,
    const BodySnapshot& body, const glm::vec3& bodyVelocity, const glm::vec3& tangentCommand,
    float targetHeight, float dt) {
    const glm::vec3 offset = position - body.center;
    const glm::vec3 radial = SafeNormalize(offset, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec3 predicted = SafeNormalize(offset + tangentCommand * dt, radial);
    const glm::vec3 targetPoint = body.nextCenter +
        predicted * (body.radius + vehicle.collisionRadius + targetHeight);
    const glm::vec3 base = bodyVelocity + tangentCommand;
    glm::vec3 correction = (targetPoint - position) / dt - base;
    const float correctionLength = glm::length(correction);
    if (correctionLength > vehicle.maxCorrectionSpeed && correctionLength > 1.0e-6f)
        correction *= vehicle.maxCorrectionSpeed / correctionLength;
    return base + correction;
}

} // namespace

const char* DrivingStateName(DrivingState state) {
    switch (state) {
    case DrivingState::Surface: return "Surface";
    case DrivingState::TakingOff: return "TakingOff";
    case DrivingState::Flying: return "Flying";
    case DrivingState::Landing: return "Landing";
    }
    return "Unknown";
}

void SpaceBikeController::Initialize(const SpaceBikeConfig& config,
    const std::vector<glm::vec3>& initialCenters) {
    ValidateSpaceBikeConfig(config);
    if (initialCenters.size() != config.bodies.size())
        throw std::runtime_error("SpaceBike controller requires one initial center per celestial body.");
    mConfig = config;
    const auto& spawnBody = config.bodies[config.spawnBodyId];
    const glm::vec3 up = SafeNormalize(config.spawnUp);
    glm::vec3 forward = ProjectOntoTangent(config.spawnForward, up);
    if (glm::dot(forward, forward) <= 1.0e-10f) forward = ChooseTangentReference(up);
    forward = SafeNormalize(forward, ChooseTangentReference(up));
    mSpawnRotation = QuatFromBasis(forward, up);
    mSpawnPosition = initialCenters[config.spawnBodyId] +
        up * (spawnBody.radius + config.vehicle.collisionRadius + config.vehicle.hoverHeight);
    ResetDrivingState();
    mTelemetry = {};
    mTelemetry.state = mState;
    mTelemetry.targetBody = mTargetBody;
    mTelemetry.clearance = config.vehicle.hoverHeight;
    mTelemetry.requiredLiftSpeed = RequiredLiftSpeed(0.0f);
}

void SpaceBikeController::ResetDrivingState() {
    mState = DrivingState::Surface;
    mTargetBody = mConfig.spawnBodyId;
    mAttitude = mSpawnRotation;
    mForward = SafeNormalize(mSpawnRotation * glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    mLastUp = SafeNormalize(mSpawnRotation * glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    mTargetHeight = mConfig.vehicle.hoverHeight;
    mLiftSpeed = 0.0f;
    mAutoLandArmed = false;
    mAutoLandSuppressTimer = 0.0f;
}

void SpaceBikeController::EnterFlying(bool suppressReentry) {
    mState = DrivingState::Flying;
    mAutoLandArmed = false;
    mAutoLandSuppressTimer = suppressReentry ? mConfig.vehicle.autoLandReentryDelay : 0.0f;
}

ControlOutput SpaceBikeController::MakeRespawnOutput() {
    ResetDrivingState();
    ControlOutput output;
    output.orientation = mSpawnRotation;
    output.worldVelocity = glm::vec3(0.0f);
    output.teleport = true;
    output.teleportPosition = mSpawnPosition;
    output.teleportRotation = mSpawnRotation;
    mTelemetry.state = mState;
    mTelemetry.targetBody = mTargetBody;
    mTelemetry.clearance = mConfig.vehicle.hoverHeight;
    mTelemetry.relativeSpeed = 0.0f;
    mTelemetry.requiredLiftSpeed = RequiredLiftSpeed(0.0f);
    return output;
}

ControlOutput SpaceBikeController::Update(float dt, const VehicleInput& input,
    const std::vector<BodySnapshot>& bodies, const glm::vec3& position, const glm::vec3& worldVelocity) {
    ControlOutput output;
    output.orientation = mAttitude;
    output.worldVelocity = worldVelocity;
    if (mConfig.bodies.empty() || bodies.size() != mConfig.bodies.size()) return output;
    if (!(dt > 0.0f) || !std::isfinite(dt)) {
        UpdateTelemetry(0.0f, bodies, position, worldVelocity);
        return output;
    }
    if (!IsFiniteVec3(position) || !IsFiniteVec3(worldVelocity)) return MakeRespawnOutput();
    for (const auto& body : bodies) {
        const glm::vec3 offset = position - body.center;
        if (glm::dot(offset, offset) <= kDegenerateDistanceSquared) return MakeRespawnOutput();
    }
    if (mTargetBody < 0 || mTargetBody >= static_cast<int>(bodies.size()))
        mTargetBody = mConfig.spawnBodyId;

    const VehicleInput clean = SanitizeInput(input);
    for (int guard = 0; guard < 6; ++guard) {
        bool produced = false;
        switch (mState) {
        case DrivingState::Surface:
            produced = UpdateSurface(dt, clean, bodies, position, worldVelocity, output);
            break;
        case DrivingState::TakingOff:
            produced = UpdateTakingOff(dt, clean, bodies, position, worldVelocity, output);
            break;
        case DrivingState::Flying:
            produced = UpdateFlying(dt, clean, bodies, position, worldVelocity, output);
            break;
        case DrivingState::Landing:
            produced = UpdateLanding(dt, clean, bodies, position, worldVelocity, output);
            break;
        }
        if (produced) break;
    }

    if (!IsFiniteVec3(output.worldVelocity) || !IsFiniteQuat(output.orientation))
        return MakeRespawnOutput();
    output.orientation = glm::normalize(output.orientation);
    UpdateTelemetry(dt, bodies, position, worldVelocity);
    return output;
}

bool SpaceBikeController::UpdateSurface(float dt, const VehicleInput& input,
    const std::vector<BodySnapshot>& bodies, const glm::vec3& position,
    const glm::vec3& worldVelocity, ControlOutput& output) {
    const VehicleConfig& vehicle = mConfig.vehicle;
    if (input.SpaceHeld() && vehicle.canFly) {
        mState = DrivingState::TakingOff;
        mLiftSpeed = 0.0f;
        mTargetHeight = vehicle.hoverHeight;
        mAutoLandArmed = false;
        mAutoLandSuppressTimer = 0.0f;
        return false;
    }
    const SurfaceProbe probe = ProbeTargetSurface(dt, input, bodies, position, worldVelocity);
    const BodySnapshot& body = bodies[mTargetBody];
    mAttitude = QuatFromBasis(mForward, probe.up);
    mTargetHeight = vehicle.hoverHeight;
    const glm::vec3 tangentCommand = ComputeDriveTangentCommand(vehicle, input, probe.kinematics,
        mForward, dt);
    output.orientation = mAttitude;
    output.worldVelocity = SurfaceFollowVelocity(vehicle, position, body, probe.bodyVelocity,
        tangentCommand, mTargetHeight, dt);
    return true;
}

bool SpaceBikeController::UpdateTakingOff(float dt, const VehicleInput& input,
    const std::vector<BodySnapshot>& bodies, const glm::vec3& position,
    const glm::vec3& worldVelocity, ControlOutput& output) {
    const VehicleConfig& vehicle = mConfig.vehicle;
    if (!input.SpaceHeld()) {
        mState = DrivingState::Landing;
        mAutoLandArmed = false;
        mAutoLandSuppressTimer = 0.0f;
        return false;
    }
    const SurfaceProbe probe = ProbeTargetSurface(dt, input, bodies, position, worldVelocity);
    const BodySnapshot& body = bodies[mTargetBody];
    mAttitude = QuatFromBasis(mForward, probe.up);

    // Mixed takeoff (handoff §5): liftSpeed = min(20, liftSpeed + 5 * dt).
    mLiftSpeed = std::min(vehicle.verticalSpeedLimit, mLiftSpeed + kTakeoffLiftAcceleration * dt);
    mTargetHeight += mLiftSpeed * dt;
    const glm::vec3 tangentCommand = ComputeDriveTangentCommand(vehicle, input, probe.kinematics,
        mForward, dt);
    output.orientation = mAttitude;
    output.worldVelocity = SurfaceFollowVelocity(vehicle, position, body, probe.bodyVelocity,
        tangentCommand, mTargetHeight, dt);

    const float requiredLiftSpeed = RequiredLiftSpeed(probe.kinematics.forwardSpeed);
    if (mLiftSpeed >= requiredLiftSpeed) {
        EnterFlying(true);
    }
    return true;
}

bool SpaceBikeController::UpdateFlying(float dt, const VehicleInput& input,
    const std::vector<BodySnapshot>& bodies, const glm::vec3& position,
    const glm::vec3& worldVelocity, ControlOutput& output) {
    const VehicleConfig& vehicle = mConfig.vehicle;

    float yawDelta = input.steer * vehicle.turnRate * dt;
    float pitchDelta = 0.0f;
    if (input.mouseCaptured) {
        yawDelta += -input.mouseDelta.x * vehicle.mouseSensitivity;
        pitchDelta += -input.mouseDelta.y * vehicle.mouseSensitivity;
    }
    if (std::abs(yawDelta) > 1.0e-7f) {
        mAttitude = glm::normalize(mAttitude *
            glm::angleAxis(yawDelta, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    if (std::abs(pitchDelta) > 1.0e-7f) {
        mAttitude = glm::normalize(mAttitude *
            glm::angleAxis(pitchDelta, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    const glm::vec3 forward = SafeNormalize(mAttitude * glm::vec3(1.0f, 0.0f, 0.0f),
        glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 up = SafeNormalize(mAttitude * glm::vec3(0.0f, 1.0f, 0.0f),
        glm::vec3(0.0f, 1.0f, 0.0f));
    mForward = forward;
    mLastUp = up;

    int nearestIndex = -1;
    RelativeKinematics nearestKinematics;
    float nearestClearance = std::numeric_limits<float>::max();
    for (int i = 0; i < static_cast<int>(bodies.size()); ++i) {
        const glm::vec3 bodyVelocity = bodies[i].Velocity(dt);
        const RelativeKinematics kinematics = ComputeRelativeKinematics(position, bodies[i].center,
            bodies[i].radius, vehicle.collisionRadius, bodyVelocity, worldVelocity, forward);
        if (kinematics.degenerate) continue;
        if (kinematics.clearance < nearestClearance) {
            nearestClearance = kinematics.clearance;
            nearestIndex = i;
            nearestKinematics = kinematics;
        }
    }
    mTargetBody = nearestIndex;

    if (mAutoLandSuppressTimer > 0.0f)
        mAutoLandSuppressTimer = std::max(0.0f, mAutoLandSuppressTimer - dt);

    if (nearestIndex >= 0) {
        const bool approaching = nearestKinematics.radialSpeed < -vehicle.approachRadialSpeed;
        if (!input.SpaceHeld() && approaching && mAutoLandSuppressTimer <= 0.0f)
            mAutoLandArmed = true;
        const float relativeSpeed = glm::length(nearestKinematics.relativeVelocity);
        const bool autoLand = mAutoLandArmed && !input.SpaceHeld() &&
            nearestKinematics.clearance <= vehicle.autoLandMaxHeight &&
            relativeSpeed <= vehicle.autoLandMaxSpeed && approaching;
        const bool ctrlLand = input.CtrlHeld() && !input.SpaceHeld() &&
            nearestKinematics.clearance <= vehicle.autoLandMaxHeight && approaching;
        if (autoLand || ctrlLand) {
            mState = DrivingState::Landing;
            mTargetBody = nearestIndex;
            mTargetHeight = nearestKinematics.clearance;
            glm::vec3 tangentForward = ProjectOntoTangent(forward, nearestKinematics.up);
            if (glm::dot(tangentForward, tangentForward) <= 1.0e-8f)
                tangentForward = ChooseTangentReference(nearestKinematics.up);
            mForward = SafeNormalize(tangentForward, ChooseTangentReference(nearestKinematics.up));
            mLastUp = nearestKinematics.up;
            mAutoLandArmed = false;
            mAutoLandSuppressTimer = 0.0f;
            return false;
        }
    }

    float forwardTarget = 0.0f;
    if (input.forward > 0.5f) {
        forwardTarget = input.boost ? vehicle.boostSpeed : vehicle.cruiseSpeed;
    } else if (input.forward < -0.5f) {
        forwardTarget = -vehicle.reverseSpeed;
    }
    float verticalTarget = 0.0f;
    if (input.SpaceHeld()) {
        verticalTarget = vehicle.verticalSpeedLimit;
    } else if (input.CtrlHeld()) {
        verticalTarget = -vehicle.verticalSpeedLimit;
    }
    glm::vec3 targetVelocity = forward * forwardTarget + up * verticalTarget;
    if (input.CtrlHeld() && nearestIndex >= 0 && nearestKinematics.radialSpeed < 0.0f) {
        const float maxSafeDescent = ComputeMaxSafeDescentSpeed(nearestKinematics.clearance,
            vehicle.hoverHeight, vehicle.brakeAcceleration);
        const glm::vec3 relativeTarget = targetVelocity - bodies[nearestIndex].Velocity(dt);
        const float radialTarget = glm::dot(relativeTarget, nearestKinematics.up);
        if (radialTarget < -maxSafeDescent)
            targetVelocity += nearestKinematics.up * (-maxSafeDescent - radialTarget);
    }
    const bool hasDriveInput = input.forward > 0.5f || input.forward < -0.5f ||
        input.SpaceHeld() || input.CtrlHeld();
    const float approachRate = hasDriveInput ? vehicle.flightAcceleration : vehicle.flightBrakeDeceleration;
    output.orientation = mAttitude;
    output.worldVelocity = ApproachVector(worldVelocity, targetVelocity, approachRate * dt);
    return true;
}

bool SpaceBikeController::UpdateLanding(float dt, const VehicleInput& input,
    const std::vector<BodySnapshot>& bodies, const glm::vec3& position,
    const glm::vec3& worldVelocity, ControlOutput& output) {
    const VehicleConfig& vehicle = mConfig.vehicle;
    if (input.SpaceHeld()) {
        EnterFlying(true);
        return false;
    }
    const SurfaceProbe probe = ProbeTargetSurface(dt, input, bodies, position, worldVelocity);
    const BodySnapshot& body = bodies[mTargetBody];
    const glm::quat aligned = QuatFromBasis(mForward, probe.up);
    const float alignAlpha = std::clamp(vehicle.landingAlignRate * dt, 0.0f, 1.0f);
    mAttitude = SlerpShortest(mAttitude, aligned, alignAlpha);

    if (std::abs(probe.kinematics.clearance - vehicle.hoverHeight) <= vehicle.landingCompleteHeightError &&
        std::abs(probe.kinematics.radialSpeed) <= vehicle.landingCompleteRadialSpeed) {
        mState = DrivingState::Surface;
        mTargetHeight = vehicle.hoverHeight;
        mLiftSpeed = 0.0f;
        mAttitude = aligned;
        const glm::vec3 tangentCommand = ClampLength(probe.kinematics.tangentVelocity, vehicle.boostSpeed);
        output.orientation = mAttitude;
        output.worldVelocity = SurfaceFollowVelocity(vehicle, position, body, probe.bodyVelocity,
            tangentCommand, mTargetHeight, dt);
        return true;
    }

    const float heightDelta = vehicle.hoverHeight - mTargetHeight;
    const float heightRate = std::clamp(heightDelta * vehicle.landingHeightGain,
        -vehicle.landingHeightRate, vehicle.landingHeightRate);
    const float nextTargetHeight = mTargetHeight + heightRate * dt;
    mTargetHeight = heightDelta >= 0.0f
        ? std::min(nextTargetHeight, vehicle.hoverHeight)
        : std::max(nextTargetHeight, vehicle.hoverHeight);
    const glm::vec3 tangentCommand = ApproachVector(probe.kinematics.tangentVelocity, glm::vec3(0.0f),
        vehicle.landingTangentialBrake * dt);
    output.orientation = mAttitude;
    output.worldVelocity = SurfaceFollowVelocity(vehicle, position, body, probe.bodyVelocity,
        tangentCommand, mTargetHeight, dt);
    return true;
}

SpaceBikeController::SurfaceProbe SpaceBikeController::ProbeTargetSurface(float dt, const VehicleInput& input,
    const std::vector<BodySnapshot>& bodies, const glm::vec3& position,
    const glm::vec3& worldVelocity) {
    // Shared by the surface-bound states: carry the forward frame onto the target's
    // local up, then measure the vehicle's motion relative to that body.
    const BodySnapshot& body = bodies[mTargetBody];
    SurfaceProbe probe;
    probe.up = SafeNormalize(position - body.center, mLastUp);
    AdvanceSurfaceForward(mForward, mLastUp, probe.up, input.steer, dt, mConfig.vehicle.turnRate);
    probe.bodyVelocity = body.Velocity(dt);
    probe.kinematics = ComputeRelativeKinematics(position, body.center, body.radius,
        mConfig.vehicle.collisionRadius, probe.bodyVelocity, worldVelocity, mForward);
    return probe;
}

void SpaceBikeController::UpdateTelemetry(float dt, const std::vector<BodySnapshot>& bodies,
    const glm::vec3& position, const glm::vec3& worldVelocity) {
    mTelemetry.state = mState;
    mTelemetry.targetBody = mTargetBody;
    if (mTargetBody < 0 || mTargetBody >= static_cast<int>(bodies.size()) || !(dt > 0.0f)) {
        mTelemetry.clearance = 0.0f;
        mTelemetry.relativeSpeed = std::isfinite(glm::length(worldVelocity)) ? glm::length(worldVelocity) : 0.0f;
        mTelemetry.requiredLiftSpeed = RequiredLiftSpeed(0.0f);
        return;
    }
    const glm::vec3 forward = mState == DrivingState::Flying
        ? SafeNormalize(mAttitude * glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f))
        : mForward;
    const auto& body = bodies[mTargetBody];
    const RelativeKinematics kinematics = ComputeRelativeKinematics(position, body.center, body.radius,
        mConfig.vehicle.collisionRadius, body.Velocity(dt), worldVelocity, forward);
    mTelemetry.clearance = kinematics.clearance;
    mTelemetry.relativeSpeed = glm::length(kinematics.relativeVelocity);
    mTelemetry.requiredLiftSpeed = RequiredLiftSpeed(kinematics.forwardSpeed);
}

} // namespace engine::spacebike
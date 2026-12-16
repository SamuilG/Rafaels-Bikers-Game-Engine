#pragma once

#include "SpaceBikeConfig.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace engine::spacebike {

inline glm::vec3 SafeNormalize(const glm::vec3& value, const glm::vec3& fallback = glm::vec3(0.0f, 1.0f, 0.0f)) {
    const float lengthSquared = glm::dot(value, value);
    if (!std::isfinite(lengthSquared) || lengthSquared <= 1.0e-12f) return fallback;
    return value / std::sqrt(lengthSquared);
}

inline glm::vec3 OrbitOffset(float orbitRadius, float period, float phase, double time) {
    const double angle = static_cast<double>(phase) +
        glm::two_pi<double>() * time / static_cast<double>(period);
    return glm::vec3(static_cast<float>(std::cos(angle) * orbitRadius), 0.0f,
        static_cast<float>(std::sin(angle) * orbitRadius));
}

// Scratch buffers for ResolveBodyCentersInto. Reusing one instance across frames
// keeps allocation out of the per-frame orbit update.
struct BodyCenterScratch {
    std::vector<glm::vec3> centers;
    std::vector<unsigned char> resolved; // 0 = pending, 1 = in progress, 2 = known
};

namespace detail {
inline glm::vec3 ResolveBodyCenter(const SpaceBikeConfig& config, const std::vector<glm::vec3>& fixedCenters,
    double time, BodyCenterScratch& scratch, int index) {
    const int count = static_cast<int>(config.bodies.size());
    if (index < 0 || index >= count) return glm::vec3(0.0f);
    auto& state = scratch.resolved[static_cast<std::size_t>(index)];
    if (state == 2) return scratch.centers[static_cast<std::size_t>(index)];
    // In progress means the parent chain is cyclic; fall back to the configured position.
    if (state == 1) return config.bodies[static_cast<std::size_t>(index)].position;
    state = 1;
    const auto& body = config.bodies[static_cast<std::size_t>(index)];
    glm::vec3 center = body.position;
    if (body.orbit.IsOrbiting()) {
        center = ResolveBodyCenter(config, fixedCenters, time, scratch, body.orbit.parentId) + OrbitOffset(
            body.orbit.orbitRadius, body.orbit.period, body.orbit.phase, time);
    } else if (index < static_cast<int>(fixedCenters.size())) {
        center = fixedCenters[static_cast<std::size_t>(index)];
    }
    scratch.centers[static_cast<std::size_t>(index)] = center;
    state = 2;
    return center;
}
} // namespace detail

// Fixed bodies keep their supplied world centers (read from physics bodies at runtime);
// orbiting bodies are resolved analytically from their parent's center at `time`.
// Writes into scratch.centers and returns it; allocates only when the body count grows.
inline const std::vector<glm::vec3>& ResolveBodyCentersInto(const SpaceBikeConfig& config,
    const std::vector<glm::vec3>& fixedCenters, double time, BodyCenterScratch& scratch) {
    const int count = static_cast<int>(config.bodies.size());
    scratch.centers.assign(static_cast<std::size_t>(count), glm::vec3(0.0f));
    scratch.resolved.assign(static_cast<std::size_t>(count), static_cast<unsigned char>(0));
    for (int i = 0; i < count; ++i) detail::ResolveBodyCenter(config, fixedCenters, time, scratch, i);
    return scratch.centers;
}

// Convenience wrapper for one-off callers; per-frame code uses ResolveBodyCentersInto.
inline std::vector<glm::vec3> ResolveBodyCenters(const SpaceBikeConfig& config,
    const std::vector<glm::vec3>& fixedCenters, double time) {
    BodyCenterScratch scratch;
    return ResolveBodyCentersInto(config, fixedCenters, time, scratch);
}

struct RelativeKinematics {
    float distance = 0.0f;
    float clearance = 0.0f;
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    glm::vec3 relativeVelocity{0.0f};
    float radialSpeed = 0.0f;
    glm::vec3 tangentVelocity{0.0f};
    float forwardSpeed = 0.0f;
    bool degenerate = false;
};

inline RelativeKinematics ComputeRelativeKinematics(const glm::vec3& position,
    const glm::vec3& bodyCenter, float bodyRadius, float vehicleRadius,
    const glm::vec3& bodyVelocity, const glm::vec3& vehicleVelocity,
    const glm::vec3& tangentForward) {
    RelativeKinematics result;
    const glm::vec3 offset = position - bodyCenter;
    const float distanceSquared = glm::dot(offset, offset);
    result.distance = std::sqrt(std::max(distanceSquared, 0.0f));
    if (!std::isfinite(result.distance) || result.distance <= 1.0e-4f) {
        result.degenerate = true;
        return result;
    }
    result.up = offset / result.distance;
    result.clearance = result.distance - bodyRadius - vehicleRadius;
    result.relativeVelocity = vehicleVelocity - bodyVelocity;
    result.radialSpeed = glm::dot(result.relativeVelocity, result.up);
    result.tangentVelocity = result.relativeVelocity - result.up * result.radialSpeed;
    result.forwardSpeed = std::max(0.0f, glm::dot(result.tangentVelocity, tangentForward));
    return result;
}

// Mixed takeoff threshold from handoff §5: assist = clamp(forwardSpeed / 40, 0, 1),
// requiredLiftSpeed = 10 - 8 * assist.
inline float RequiredLiftSpeed(float forwardSpeed, float assistSpeed = 40.0f) {
    if (!(assistSpeed > 0.0f) || !std::isfinite(assistSpeed)) return 10.0f;
    const float assist = std::clamp(forwardSpeed / assistSpeed, 0.0f, 1.0f);
    return 10.0f - 8.0f * assist;
}

inline glm::vec3 ProjectOntoTangent(const glm::vec3& value, const glm::vec3& up) {
    return value - up * glm::dot(value, up);
}

inline glm::vec3 ChooseTangentReference(const glm::vec3& up) {
    const glm::vec3 reference = std::abs(up.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
    return SafeNormalize(glm::cross(up, reference), glm::vec3(1.0f, 0.0f, 0.0f));
}

inline glm::quat RotationBetweenVectors(const glm::vec3& from, const glm::vec3& to) {
    const glm::vec3 a = SafeNormalize(from, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec3 b = SafeNormalize(to, glm::vec3(0.0f, 1.0f, 0.0f));
    const float dotValue = glm::dot(a, b);
    if (dotValue > 0.999999f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (dotValue < -0.999999f) {
        glm::vec3 axis = glm::cross(a, glm::vec3(0.0f, 0.0f, 1.0f));
        if (glm::dot(axis, axis) < 1.0e-8f) axis = glm::cross(a, glm::vec3(1.0f, 0.0f, 0.0f));
        return glm::angleAxis(glm::pi<float>(), SafeNormalize(axis));
    }
    const glm::vec3 axis = glm::cross(a, b);
    return glm::normalize(glm::quat(1.0f + dotValue, axis.x, axis.y, axis.z));
}

// Local +X is forward, local +Y is up, local +Z is right.
inline glm::quat QuatFromBasis(const glm::vec3& forward, const glm::vec3& up) {
    const glm::vec3 u = SafeNormalize(up, glm::vec3(0.0f, 1.0f, 0.0f));
    glm::vec3 f = ProjectOntoTangent(forward, u);
    if (glm::dot(f, f) <= 1.0e-10f) f = ChooseTangentReference(u);
    f = SafeNormalize(f, glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 r = glm::cross(f, u);
    const glm::mat3 basis(f, u, r);
    return glm::normalize(glm::quat_cast(basis));
}

inline float ComputeMaxSafeDescentSpeed(float clearance, float hoverHeight, float brakeAcceleration) {
    const float heightAboveHover = std::max(clearance - hoverHeight, 0.0f);
    const float accel = std::max(brakeAcceleration, 1.0e-3f);
    return std::sqrt(2.0f * accel * heightAboveHover);
}

struct ChaseCameraState {
    glm::vec3 smoothedUp{0.0f, 1.0f, 0.0f};
    bool initialized = false;
};

struct CameraPose {
    glm::vec3 position{0.0f};
    glm::vec3 target{0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    glm::mat4 cameraToWorld{1.0f};
};

inline CameraPose ComputeChaseCameraPose(ChaseCameraState& state, const glm::vec3& bikePosition,
    const glm::vec3& forward, const glm::vec3& up, float dt, bool snap,
    float distance = 7.0f, float height = 3.0f, float lookAhead = 1.5f, float lookHeight = 1.0f,
    float upSmoothRate = 8.0f) {
    const glm::vec3 targetUp = SafeNormalize(up, state.initialized ? state.smoothedUp : glm::vec3(0.0f, 1.0f, 0.0f));
    if (!state.initialized || snap || !(dt > 0.0f)) {
        state.smoothedUp = targetUp;
    } else {
        const float alpha = std::clamp(upSmoothRate * dt, 0.0f, 1.0f);
        const glm::vec3 blended = state.smoothedUp * (1.0f - alpha) + targetUp * alpha;
        state.smoothedUp = SafeNormalize(blended, targetUp);
    }
    state.initialized = true;

    const glm::vec3 forwardDir = SafeNormalize(forward, glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 position = bikePosition - forwardDir * distance + state.smoothedUp * height;
    const glm::vec3 target = bikePosition + forwardDir * lookAhead + state.smoothedUp * lookHeight;
    const glm::vec3 viewDir = SafeNormalize(target - position, forwardDir);
    glm::vec3 lookUp = state.smoothedUp;
    if (std::abs(glm::dot(viewDir, lookUp)) > 0.95f) {
        const glm::vec3 reference = std::abs(viewDir.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
        const glm::vec3 right = SafeNormalize(glm::cross(viewDir, reference), glm::vec3(1.0f, 0.0f, 0.0f));
        lookUp = SafeNormalize(glm::cross(right, viewDir), glm::vec3(0.0f, 1.0f, 0.0f));
    }
    CameraPose pose;
    pose.position = position;
    pose.target = target;
    pose.up = lookUp;
    pose.cameraToWorld = glm::inverse(glm::lookAt(position, target, lookUp));
    return pose;
}

} // namespace engine::spacebike
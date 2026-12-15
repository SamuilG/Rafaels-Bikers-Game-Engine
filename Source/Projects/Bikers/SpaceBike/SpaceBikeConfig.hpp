#pragma once

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/vec3.hpp>

#include <cmath>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace engine::spacebike {

struct OrbitConfig {
    int parentId = -1; // < 0 means the body is fixed in world space
    float orbitRadius = 0.0f;
    float period = 0.0f;
    float phase = 0.0f;

    bool IsOrbiting() const { return parentId >= 0; }
};

struct CelestialBodyConfig {
    std::string name;
    float radius = 1.0f;
    glm::vec3 position{0.0f}; // Initial world-space center for fixed bodies.
    glm::vec3 color{1.0f};
    OrbitConfig orbit;
};

struct VehicleConfig {
    bool canFly = false;

    float collisionRadius = 0.5f;
    float hoverHeight = 0.5f;

    float cruiseSpeed = 40.0f;
    float boostSpeed = 100.0f;
    float reverseSpeed = 15.0f;
    float verticalSpeedLimit = 20.0f;
    float turnRate = 2.0f;

    float driveAcceleration = 20.0f;
    float brakeDeceleration = 25.0f;
    float flightAcceleration = 25.0f;
    float flightBrakeDeceleration = 12.0f;
    float verticalAcceleration = 20.0f;

    float landingHeightRate = 3.0f;
    float landingHeightGain = 2.0f;
    float landingTangentialBrake = 15.0f;
    float landingAlignRate = 6.0f;

    float autoLandMaxHeight = 8.0f;
    float autoLandMaxSpeed = 12.0f;
    float approachRadialSpeed = 0.2f;
    float landingCompleteHeightError = 0.1f;
    float landingCompleteRadialSpeed = 0.5f;
    float autoLandReentryDelay = 0.5f;

    float mouseSensitivity = 0.0022f;
    float maxCorrectionSpeed = 30.0f;
    float brakeAcceleration = 25.0f;
};

struct SpaceBikeConfig {
    std::vector<CelestialBodyConfig> bodies;
    VehicleConfig vehicle;
    int spawnBodyId = 0;
    glm::vec3 spawnUp{0.0f, 1.0f, 0.0f};
    glm::vec3 spawnForward{1.0f, 0.0f, 0.0f};
};

inline bool IsFiniteVec3(const glm::vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

inline SpaceBikeConfig DefaultSpaceBikeConfig() {
    SpaceBikeConfig config;
    config.bodies = {
        {"Blue A", 100.0f, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.16f, 0.38f, 0.92f), {}},
        {"Gray A1", 15.0f, glm::vec3(220.0f, 0.0f, 0.0f), glm::vec3(0.62f, 0.64f, 0.68f),
            {0, 220.0f, 120.0f, 0.0f}},
        {"Yellow A2", 8.0f, glm::vec3(-300.0f, 0.0f, 0.0f), glm::vec3(0.98f, 0.80f, 0.16f),
            {0, 300.0f, 180.0f, glm::pi<float>()}},
        {"Red B", 60.0f, glm::vec3(0.0f, 0.0f, -500.0f), glm::vec3(0.88f, 0.16f, 0.13f), {}},
    };
    config.vehicle.canFly = true;
    config.spawnBodyId = 0;
    config.spawnUp = glm::vec3(0.0f, 1.0f, 0.0f);
    config.spawnForward = glm::vec3(1.0f, 0.0f, 0.0f);
    return config;
}

inline void ValidateSpaceBikeConfig(const SpaceBikeConfig& config) {
    if (config.bodies.empty())
        throw std::runtime_error("SpaceBike config requires at least one celestial body.");

    const auto requirePositive = [](float value, const std::string& label) {
        if (!std::isfinite(value) || value <= 0.0f)
            throw std::runtime_error("SpaceBike " + label + " must be positive and finite.");
    };
    const auto requireNonNegative = [](float value, const std::string& label) {
        if (!std::isfinite(value) || value < 0.0f)
            throw std::runtime_error("SpaceBike " + label + " must be non-negative and finite.");
    };

    requirePositive(config.vehicle.collisionRadius, "vehicle collision radius");
    requireNonNegative(config.vehicle.hoverHeight, "vehicle hover height");
    requirePositive(config.vehicle.cruiseSpeed, "cruise speed");
    requirePositive(config.vehicle.boostSpeed, "boost speed");
    requirePositive(config.vehicle.reverseSpeed, "reverse speed");
    requirePositive(config.vehicle.verticalSpeedLimit, "vertical speed limit");
    requirePositive(config.vehicle.turnRate, "turn rate");
    requirePositive(config.vehicle.driveAcceleration, "drive acceleration");
    requirePositive(config.vehicle.brakeDeceleration, "brake deceleration");
    requirePositive(config.vehicle.flightAcceleration, "flight acceleration");
    requireNonNegative(config.vehicle.flightBrakeDeceleration, "flight brake deceleration");
    requirePositive(config.vehicle.verticalAcceleration, "vertical acceleration");
    requirePositive(config.vehicle.landingHeightRate, "landing height rate");
    requirePositive(config.vehicle.landingHeightGain, "landing height gain");
    requireNonNegative(config.vehicle.landingTangentialBrake, "landing tangential brake");
    requirePositive(config.vehicle.landingAlignRate, "landing alignment rate");
    requireNonNegative(config.vehicle.autoLandMaxHeight, "auto landing max height");
    requirePositive(config.vehicle.autoLandMaxSpeed, "auto landing max speed");
    requireNonNegative(config.vehicle.approachRadialSpeed, "approach radial speed");
    requireNonNegative(config.vehicle.landingCompleteHeightError, "landing height tolerance");
    requireNonNegative(config.vehicle.landingCompleteRadialSpeed, "landing radial speed tolerance");
    requireNonNegative(config.vehicle.autoLandReentryDelay, "auto landing re-entry delay");
    requireNonNegative(config.vehicle.mouseSensitivity, "mouse sensitivity");
    requirePositive(config.vehicle.maxCorrectionSpeed, "max correction speed");
    requirePositive(config.vehicle.brakeAcceleration, "brake acceleration");

    std::unordered_set<std::string> names;
    const int count = static_cast<int>(config.bodies.size());
    for (int i = 0; i < count; ++i) {
        const auto& body = config.bodies[i];
        const std::string label = body.name.empty() ? ("body #" + std::to_string(i)) : body.name;
        if (body.name.empty())
            throw std::runtime_error("SpaceBike celestial body #" + std::to_string(i) + " requires a name.");
        if (!names.insert(body.name).second)
            throw std::runtime_error("SpaceBike celestial body name is duplicated: " + body.name);
        requirePositive(body.radius, "celestial body '" + label + "' radius");
        if (!IsFiniteVec3(body.position))
            throw std::runtime_error("SpaceBike celestial body '" + label + "' position must be finite.");
        if (!IsFiniteVec3(body.color))
            throw std::runtime_error("SpaceBike celestial body '" + label + "' color must be finite.");
        if (body.orbit.IsOrbiting()) {
            const auto& orbit = body.orbit;
            if (orbit.parentId >= count || orbit.parentId == i)
                throw std::runtime_error("SpaceBike celestial body '" + label + "' orbit parent is invalid.");
            requirePositive(orbit.orbitRadius, "celestial body '" + label + "' orbit radius");
            requirePositive(orbit.period, "celestial body '" + label + "' orbit period");
            if (!std::isfinite(orbit.phase))
                throw std::runtime_error("SpaceBike celestial body '" + label + "' orbit phase must be finite.");
        }
    }

    for (int i = 0; i < count; ++i) {
        int visited = 0;
        int current = i;
        while (current >= 0 && config.bodies[current].orbit.IsOrbiting()) {
            current = config.bodies[current].orbit.parentId;
            if (++visited > count)
                throw std::runtime_error("SpaceBike celestial body '" + config.bodies[i].name +
                    "' orbit parent chain contains a cycle.");
        }
    }

    if (config.spawnBodyId < 0 || config.spawnBodyId >= count)
        throw std::runtime_error("SpaceBike spawn body id is invalid.");
    if (!IsFiniteVec3(config.spawnUp) || glm::dot(config.spawnUp, config.spawnUp) <= 1.0e-8f)
        throw std::runtime_error("SpaceBike spawn up direction must be a non-zero finite vector.");
    if (!IsFiniteVec3(config.spawnForward) || glm::dot(config.spawnForward, config.spawnForward) <= 1.0e-8f)
        throw std::runtime_error("SpaceBike spawn forward direction must be a non-zero finite vector.");
    const glm::vec3 up = glm::normalize(config.spawnUp);
    const glm::vec3 forward = glm::normalize(config.spawnForward);
    if (glm::length(glm::cross(up, forward)) <= 1.0e-4f)
        throw std::runtime_error("SpaceBike spawn forward direction must not be parallel to spawn up.");
}

} // namespace engine::spacebike
#include "Projects/Bikers/SpaceBike/SpaceBikeConfig.hpp"
#include "Projects/Bikers/SpaceBike/SpaceBikeMath.hpp"

#include <glm/gtc/constants.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

using namespace engine::spacebike;

static void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

static bool Near(float a, float b, float epsilon = 1.0e-4f) {
    return std::abs(a - b) <= epsilon;
}

static bool NearVec(const glm::vec3& a, const glm::vec3& b, float epsilon = 1.0e-3f) {
    return glm::length(a - b) <= epsilon;
}

static void ExpectThrow(const std::function<void()>& fn, const char* message) {
    bool threw = false;
    try {
        fn();
    } catch (const std::exception&) {
        threw = true;
    }
    Require(threw, message);
}

static std::vector<glm::vec3> ConfigFixedCenters(const SpaceBikeConfig& config) {
    std::vector<glm::vec3> centers;
    centers.reserve(config.bodies.size());
    for (const auto& body : config.bodies) centers.push_back(body.position);
    return centers;
}

static void TestDefaultConfig() {
    VehicleConfig vehicleDefaults;
    Require(!vehicleDefaults.canFly, "VehicleConfig canFly must default to false");

    const SpaceBikeConfig config = DefaultSpaceBikeConfig();
    Require(config.bodies.size() == 4, "Default config must have four celestial bodies");
    Require(config.bodies[0].name == "Blue A" && Near(config.bodies[0].radius, 100.0f), "Blue A radius");
    Require(config.bodies[1].name == "Gray A1" && Near(config.bodies[1].radius, 15.0f), "Gray A1 radius");
    Require(config.bodies[1].orbit.parentId == 0 && Near(config.bodies[1].orbit.orbitRadius, 220.0f) &&
        Near(config.bodies[1].orbit.period, 120.0f) && Near(config.bodies[1].orbit.phase, 0.0f), "Gray A1 orbit");
    Require(config.bodies[2].name == "Yellow A2" && Near(config.bodies[2].radius, 8.0f), "Yellow A2 radius");
    Require(config.bodies[2].orbit.parentId == 0 && Near(config.bodies[2].orbit.orbitRadius, 300.0f) &&
        Near(config.bodies[2].orbit.period, 180.0f) && Near(config.bodies[2].orbit.phase, glm::pi<float>()), "Yellow A2 orbit");
    Require(config.bodies[3].name == "Red B" && Near(config.bodies[3].radius, 60.0f) &&
        NearVec(config.bodies[3].position, glm::vec3(0.0f, 0.0f, -500.0f)), "Red B body");
    Require(!config.bodies[0].orbit.IsOrbiting() && !config.bodies[3].orbit.IsOrbiting(), "Fixed bodies");
    Require(config.vehicle.canFly, "Space bike vehicle must allow flight");
    Require(Near(config.vehicle.collisionRadius, 0.5f) && Near(config.vehicle.hoverHeight, 0.5f), "Vehicle defaults");
    Require(config.spawnBodyId == 0, "Spawn body id");
    Require(NearVec(config.spawnUp, glm::vec3(0.0f, 1.0f, 0.0f)) &&
        NearVec(config.spawnForward, glm::vec3(1.0f, 0.0f, 0.0f)), "Spawn frame");

    ValidateSpaceBikeConfig(config);
    std::printf("PASS default config matches prototype table\n");
}

static void TestConfigValidation() {
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.bodies[0].radius = 0.0f;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Zero body radius must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.bodies[1].radius = -5.0f;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Negative body radius must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.bodies[1].orbit.period = 0.0f;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Non-positive orbit period must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.bodies[1].orbit.orbitRadius = -1.0f;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Non-positive orbit radius must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.bodies[1].orbit.parentId = 99;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Unknown orbit parent must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.bodies[1].orbit.parentId = 1;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Self orbit parent must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.bodies[0].orbit = {1, 10.0f, 10.0f, 0.0f};
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Orbit cycle must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.spawnBodyId = 42;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Invalid spawn body must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.spawnUp = glm::vec3(0.0f);
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Zero spawn up must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.spawnForward = glm::vec3(0.0f, 1.0f, 0.0f);
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Parallel spawn forward must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.vehicle.collisionRadius = 0.0f;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Non-positive vehicle radius must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.vehicle.brakeAcceleration = 0.0f;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Non-positive brake acceleration must be rejected");
    }
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.bodies[2].name = config.bodies[0].name;
        ExpectThrow([&] { ValidateSpaceBikeConfig(config); }, "Duplicate body names must be rejected");
    }
    std::printf("PASS config validation rejects invalid inputs\n");
}

static void TestOrbitPositions() {
    const SpaceBikeConfig config = DefaultSpaceBikeConfig();
    const auto fixed = ConfigFixedCenters(config);

    Require(NearVec(OrbitOffset(220.0f, 120.0f, 0.0f, 0.0f), glm::vec3(220.0f, 0.0f, 0.0f)), "A1 offset t=0");
    Require(NearVec(OrbitOffset(220.0f, 120.0f, 0.0f, 30.0f), glm::vec3(0.0f, 0.0f, 220.0f)), "A1 offset t=30");
    Require(NearVec(OrbitOffset(220.0f, 120.0f, 0.0f, 120.0f), glm::vec3(220.0f, 0.0f, 0.0f)), "A1 offset t=120");

    const auto at0 = ResolveBodyCenters(config, fixed, 0.0f);
    Require(NearVec(at0[0], glm::vec3(0.0f)), "A center t=0");
    Require(NearVec(at0[1], glm::vec3(220.0f, 0.0f, 0.0f)), "A1 center t=0");
    Require(NearVec(at0[2], glm::vec3(-300.0f, 0.0f, 0.0f)), "A2 center t=0");
    Require(NearVec(at0[3], glm::vec3(0.0f, 0.0f, -500.0f)), "B center t=0");

    const auto at30 = ResolveBodyCenters(config, fixed, 30.0f);
    Require(NearVec(at30[1], glm::vec3(0.0f, 0.0f, 220.0f)), "A1 center t=30");
    Require(NearVec(at30[2], glm::vec3(-150.0f, 0.0f, -259.8076f), 1.0e-2f), "A2 center t=30");

    const auto at120 = ResolveBodyCenters(config, fixed, 120.0f);
    Require(NearVec(at120[1], glm::vec3(220.0f, 0.0f, 0.0f)), "A1 center t=120");
    Require(NearVec(at120[2], glm::vec3(150.0f, 0.0f, 259.8076f), 1.0e-2f), "A2 center t=120");
    std::printf("PASS orbit positions at t=0, 30, 120\n");
}

static void TestRelativeKinematics() {
    const float bodyRadius = 100.0f;
    const float vehicleRadius = 0.5f;
    const glm::vec3 position(0.0f, 101.0f, 0.0f);
    const glm::vec3 center(0.0f);
    const glm::vec3 forward(1.0f, 0.0f, 0.0f);

    auto k = ComputeRelativeKinematics(position, center, bodyRadius, vehicleRadius,
        glm::vec3(0.0f), glm::vec3(10.0f, 2.0f, 0.0f), forward);
    Require(!k.degenerate, "Spawn is not degenerate");
    Require(Near(k.distance, 101.0f) && Near(k.clearance, 0.5f), "Spawn clearance");
    Require(NearVec(k.up, glm::vec3(0.0f, 1.0f, 0.0f)), "Spawn up");
    Require(Near(k.radialSpeed, 2.0f), "Radial speed");
    Require(NearVec(k.tangentVelocity, glm::vec3(10.0f, 0.0f, 0.0f)), "Tangential velocity");
    Require(Near(k.forwardSpeed, 10.0f), "Forward speed along +X");

    k = ComputeRelativeKinematics(position, center, bodyRadius, vehicleRadius,
        glm::vec3(0.0f), glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f));
    Require(Near(k.forwardSpeed, 0.0f), "Backward speed must clamp to zero");

    k = ComputeRelativeKinematics(position, center, bodyRadius, vehicleRadius,
        glm::vec3(0.0f, 0.0f, 11.5f), glm::vec3(0.0f, 0.0f, 11.5f), forward);
    Require(Near(glm::length(k.relativeVelocity), 0.0f), "Relative velocity removes body motion");
    Require(Near(k.forwardSpeed, 0.0f), "Satellite co-moving forward speed is zero");

    k = ComputeRelativeKinematics(center, center, bodyRadius, vehicleRadius,
        glm::vec3(0.0f), glm::vec3(0.0f), forward);
    Require(k.degenerate, "Zero distance marks kinematics degenerate");

    Require(Near(RequiredLiftSpeed(0.0f), 10.0f), "Takeoff threshold at rest");
    Require(Near(RequiredLiftSpeed(10.0f), 8.0f), "Takeoff threshold at 10 m/s");
    Require(Near(RequiredLiftSpeed(20.0f), 6.0f), "Takeoff threshold at 20 m/s");
    Require(Near(RequiredLiftSpeed(40.0f), 2.0f), "Takeoff threshold at 40 m/s");
    Require(Near(RequiredLiftSpeed(100.0f), 2.0f), "Takeoff assist clamps at 40 m/s");
    Require(Near(RequiredLiftSpeed(-5.0f), 10.0f), "Reverse speed gives no takeoff assist");
    std::printf("PASS relative kinematics and mixed takeoff threshold\n");
}

static void TestBasisAndCamera() {
    {
        const glm::quat identity = QuatFromBasis(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        Require(NearVec(identity * glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)), "Identity forward");
        Require(NearVec(identity * glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)), "Identity up");
        Require(NearVec(identity * glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, 1.0f)), "Identity right");
    }
    {
        const glm::quat q = QuatFromBasis(glm::vec3(1.0f, 0.0f, 1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        Require(NearVec(q * glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)), "Basis keeps up");
        Require(Near(glm::length(q * glm::vec3(1.0f, 0.0f, 0.0f)), 1.0f), "Basis keeps unit forward");
        Require(Near(glm::dot(q * glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)), 0.0f), "Forward is tangent");
    }
    {
        ChaseCameraState camera;
        bool reachedBottom = false;
        for (int step = 0; step < 480; ++step) {
            const float angle = static_cast<float>(step) / 480.0f * glm::two_pi<float>();
            const glm::vec3 up(std::sin(angle), std::cos(angle), 0.0f);
            const glm::vec3 forward(std::cos(angle), -std::sin(angle), 0.0f);
            const glm::vec3 position = up * 101.0f;
            const CameraPose pose = ComputeChaseCameraPose(camera, position, forward, up, 1.0f / 60.0f, false);
            Require(std::isfinite(pose.position.x) && std::isfinite(pose.target.x), "Camera pose finite");
            Require(glm::dot(camera.smoothedUp, up) > 0.5f, "Camera up never flips while traversing the sphere");
            if (camera.smoothedUp.y < -0.9f) reachedBottom = true;
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    Require(std::isfinite(pose.cameraToWorld[column][row]), "Camera matrix finite");
        }
        Require(reachedBottom, "Camera reaches the sphere bottom without flipping");
        Require(camera.smoothedUp.y > 0.9f, "Camera returns over the top");
    }
    {
        ChaseCameraState camera;
        const glm::vec3 up(0.0f, 1.0f, 0.0f);
        const glm::vec3 forward(0.0f, 1.0f, 0.0f);
        const CameraPose pose = ComputeChaseCameraPose(camera, glm::vec3(0.0f, 101.0f, 0.0f), forward, up, 0.016f, true);
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                Require(std::isfinite(pose.cameraToWorld[column][row]), "Degenerate view direction stays finite");
    }
    Require(Near(ComputeMaxSafeDescentSpeed(5.0f, 0.5f, 25.0f), 15.0f, 1.0e-3f), "Stopping-distance descent speed");
    Require(Near(ComputeMaxSafeDescentSpeed(0.5f, 0.5f, 25.0f), 0.0f), "At hover height no descent speed is allowed");
    std::printf("PASS basis, chase camera traversal and stopping-distance helper\n");
}

int main() {
    TestDefaultConfig();
    TestConfigValidation();
    TestOrbitPositions();
    TestRelativeKinematics();
    TestBasisAndCamera();
    std::printf("PASS all SpaceBike logic foundation tests\n");
    return 0;
}
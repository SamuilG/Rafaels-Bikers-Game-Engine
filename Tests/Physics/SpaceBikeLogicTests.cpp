#include "Projects/Bikers/SpaceBike/SpaceBikeConfig.hpp"
#include "Projects/Bikers/SpaceBike/SpaceBikeMath.hpp"
#include "Projects/Bikers/SpaceBike/SpaceBikeController.hpp"

#include <glm/gtc/constants.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <memory>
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


// ---------------------------------------------------------------------------
// Controller scenarios. The harness advances the vehicle by applying the
// controller's commanded world velocity directly (perfect free integrator);
// orbiting body centers come from the analytic orbit helper.
// ---------------------------------------------------------------------------
struct SimModel {
    SpaceBikeConfig config;
    SpaceBikeController controller;
    std::vector<glm::vec3> fixedCenters;
    float time = 0.0f;
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    glm::quat orientation{1.0f, 0.0f, 0.0f, 0.0f};

    explicit SimModel(const SpaceBikeConfig& cfg) : config(cfg) {
        fixedCenters = ConfigFixedCenters(config);
        const auto initial = ResolveBodyCenters(config, fixedCenters, 0.0f);
        controller.Initialize(config, initial);
        position = controller.SpawnPosition();
        orientation = controller.SpawnRotation();
    }

    std::vector<BodySnapshot> SnapshotsAt(float nextTime) const {
        const auto current = ResolveBodyCenters(config, fixedCenters, time);
        const auto next = ResolveBodyCenters(config, fixedCenters, nextTime);
        std::vector<BodySnapshot> snapshots;
        snapshots.reserve(config.bodies.size());
        for (std::size_t i = 0; i < config.bodies.size(); ++i)
            snapshots.push_back({current[i], next[i], config.bodies[i].radius});
        return snapshots;
    }

    ControlOutput Step(float dt, const VehicleInput& input, bool applyMotion = true) {
        const float nextTime = time + dt;
        const auto snapshots = SnapshotsAt(nextTime);
        ControlOutput out = controller.Update(dt, input, snapshots, position, velocity);
        if (applyMotion) {
            if (out.teleport) {
                position = out.teleportPosition;
                velocity = glm::vec3(0.0f);
            } else {
                velocity = out.worldVelocity;
                position += velocity * dt;
            }
            orientation = out.orientation;
        }
        time = nextTime;
        return out;
    }

    float ClearanceToBody(int bodyIndex) const {
        const auto centers = ResolveBodyCenters(config, fixedCenters, time);
        return glm::length(position - centers[bodyIndex]) - config.bodies[bodyIndex].radius -
            config.vehicle.collisionRadius;
    }

    glm::vec3 CenterOfBody(int bodyIndex) const {
        const auto centers = ResolveBodyCenters(config, fixedCenters, time);
        return centers[bodyIndex];
    }
};

static void TestTakeoffTiming() {
    const float dt = 1.0f / 60.0f;
    const float speeds[] = {0.0f, 20.0f, 40.0f};
    const float expected[] = {2.0f, 1.2f, 0.4f};
    for (int index = 0; index < 3; ++index) {
        SimModel model(DefaultSpaceBikeConfig());
        const float radius = model.config.bodies[0].radius + model.config.vehicle.collisionRadius +
            model.config.vehicle.hoverHeight;
        float angle = 0.0f;
        float flyingTime = -1.0f;
        for (int step = 0; step < 1000; ++step) {
            const glm::vec3 up(std::sin(angle), std::cos(angle), 0.0f);
            const glm::vec3 tangent(std::cos(angle), -std::sin(angle), 0.0f);
            const glm::vec3 position = up * radius;
            const glm::vec3 velocity = tangent * speeds[index];
            const float nextTime = model.time + dt;
            const auto snapshots = model.SnapshotsAt(nextTime);
            VehicleInput input;
            input.vertical = 1.0f;
            model.controller.Update(dt, input, snapshots, position, velocity);
            model.time = nextTime;
            angle += speeds[index] * dt / radius;
            if (model.controller.State() == DrivingState::Flying) {
                flyingTime = model.time;
                break;
            }
        }
        Require(flyingTime > 0.0f, "Takeoff must reach Flying");
        Require(std::abs(flyingTime - expected[index]) <= dt * 1.05f,
            "Takeoff time must match the mixed takeoff formula at the fixed forward speed");
        std::printf("PASS takeoff at %.0f m/s -> %.4f s (expected %.2f s)\n",
            speeds[index], flyingTime, expected[index]);
    }
}

static void TestCanFlyAndShortPress() {
    const float dt = 1.0f / 60.0f;
    {
        SpaceBikeConfig config = DefaultSpaceBikeConfig();
        config.vehicle.canFly = false;
        SimModel model(config);
        const glm::vec3 spawn = model.position;
        VehicleInput input;
        input.vertical = 1.0f;
        for (int step = 0; step < 300; ++step) {
            model.Step(dt, input);
            Require(model.controller.State() == DrivingState::Surface, "canFly=false must never take off");
            Require(glm::length(model.position - spawn) < 1.0e-3f, "canFly=false stays at spawn while holding Space");
        }
        std::printf("PASS canFly=false blocks takeoff while holding Space\n");
    }
    {
        SimModel model(DefaultSpaceBikeConfig());
        const float hover = model.config.vehicle.hoverHeight;
        VehicleInput input;
        input.vertical = 1.0f;
        float maxClearance = hover;
        bool everFlying = false;
        int steps = 0;
        for (; steps < 30; ++steps) {
            model.Step(dt, input);
            maxClearance = std::max(maxClearance, model.ClearanceToBody(0));
            if (model.controller.State() == DrivingState::Flying) everFlying = true;
        }
        Require(model.controller.State() == DrivingState::TakingOff, "Short press enters TakingOff");
        Require(!everFlying, "Short press must not reach Flying");
        Require(maxClearance > hover + 0.05f, "Short press rises slightly");

        input.vertical = 0.0f;
        bool sawLanding = false;
        bool backToSurface = false;
        for (int step = 0; step < 600; ++step) {
            model.Step(dt, input);
            if (model.controller.State() == DrivingState::Landing) sawLanding = true;
            if (model.controller.State() == DrivingState::Surface) {
                backToSurface = true;
                break;
            }
        }
        Require(sawLanding, "Releasing Space before threshold enters Landing");
        Require(backToSurface, "Landing after short takeoff returns to Surface");
        Require(std::abs(model.ClearanceToBody(0) - hover) <= 0.11f, "Short takeoff lands at hover height");
        std::printf("PASS short takeoff press rises to %.2f m and lands back at hover\n", maxClearance);
    }
    {
        SimModel model(DefaultSpaceBikeConfig());
        const float dt2 = 1.0f / 60.0f;
        VehicleInput space;
        space.vertical = 1.0f;
        int steps = 0;
        for (; steps < 400 && model.controller.State() != DrivingState::Flying; ++steps)
            model.Step(dt2, space);
        Require(model.controller.State() == DrivingState::Flying, "Holding Space reaches Flying");
        VehicleInput none;
        for (int step = 0; step < 300; ++step) model.Step(dt2, none);
        Require(model.controller.State() == DrivingState::Flying, "Releasing Space after takeoff hovers");
        Require(glm::length(model.velocity) < 0.05f, "Releasing inputs brakes to a world-space hover");
        Require(model.ClearanceToBody(0) > 8.0f, "Hover after takeoff stays above the surface");
        std::printf("PASS releasing Space after threshold holds a world-space hover at clearance %.2f m\n",
            model.ClearanceToBody(0));
    }
}

static SimModel* MakeFlyingModel(SpaceBikeConfig* storage) {
    *storage = DefaultSpaceBikeConfig();
    auto* model = new SimModel(*storage);
    const float dt = 1.0f / 60.0f;
    VehicleInput space;
    space.vertical = 1.0f;
    for (int step = 0; step < 400 && model->controller.State() != DrivingState::Flying; ++step)
        model->Step(dt, space);
    Require(model->controller.State() == DrivingState::Flying, "Helper reaches Flying");
    VehicleInput none;
    for (int step = 0; step < 45; ++step) model->Step(dt, none);
    Require(model->controller.State() == DrivingState::Flying, "Helper waits out auto-land suppression");
    return model;
}

static void TestLanding() {
    const float dt = 1.0f / 60.0f;
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        model->position = glm::vec3(0.0f, 105.5f, 0.0f); // clearance 5 m above A
        model->velocity = glm::vec3(0.0f, -6.0f, 0.0f);
        VehicleInput none;
        model->Step(dt, none);
        Require(model->controller.State() == DrivingState::Landing, "h=5 relative 6 m/s down auto lands");
        Require(std::abs(model->controller.TargetHeight() - 5.0f) <= 0.06f, "Landing starts from current clearance");

        float maxDescent = 0.0f;
        bool reachedSurface = false;
        for (int step = 0; step < 600 && !reachedSurface; ++step) {
            const bool wasLanding = model->controller.State() == DrivingState::Landing;
            const float before = model->ClearanceToBody(0);
            const auto out = model->Step(dt, none);
            const float after = model->ClearanceToBody(0);
            if (wasLanding && model->controller.State() == DrivingState::Landing) {
                const float descent = (before - after) / dt;
                maxDescent = std::max(maxDescent, descent);
            }
            if (model->controller.State() == DrivingState::Surface) reachedSurface = true;
            Require(std::isfinite(out.worldVelocity.y), "Landing velocity finite");
        }
        Require(reachedSurface, "Landing reaches Surface");
        Require(maxDescent <= model->config.vehicle.landingHeightRate + 0.05f,
            "Landing clearance converges at no more than 3 m/s");
        Require(std::abs(model->ClearanceToBody(0) - 0.5f) <= 0.11f, "Landing stops near hover height");
        std::printf("PASS auto landing from h=5 m, max descent %.2f m/s\n", maxDescent);
    }
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        model->position = glm::vec3(0.0f, 105.5f, 0.0f);
        model->velocity = glm::vec3(40.0f, 0.0f, 0.0f);
        VehicleInput none;
        for (int step = 0; step < 12; ++step) {
            model->Step(dt, none);
            Require(model->controller.State() == DrivingState::Flying,
                "40 m/s tangential pass must not auto land");
        }
        std::printf("PASS 40 m/s tangential pass keeps Flying\n");
    }
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        model->position = glm::vec3(0.0f, 105.5f, 0.0f);
        model->velocity = glm::vec3(30.0f, -15.0f, 0.0f); // relative speed > 12 m/s
        VehicleInput ctrl;
        ctrl.vertical = -1.0f;
        model->Step(dt, ctrl);
        Require(model->controller.State() == DrivingState::Landing,
            "Ctrl within 8 m requests landing regardless of 12 m/s auto-land limit");
        Require(model->config.vehicle.landingHeightRate > 0.0f, "Landing rate defaults are positive");
        std::printf("PASS Ctrl landing request ignores auto-land speed limit\n");
    }
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        model->position = glm::vec3(0.0f, 120.5f, 0.0f); // clearance 20 m
        model->velocity = glm::vec3(0.0f);
        VehicleInput ctrl;
        ctrl.vertical = -1.0f;
        const auto out = model->Step(dt, ctrl);
        Require(model->controller.State() == DrivingState::Flying, "Ctrl at range does not request landing far away");
        Require(out.worldVelocity.y < -0.1f, "Ctrl at range descends normally");
        std::printf("PASS Ctrl descends at range and only requests landing within 8 m\n");
    }
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        model->position = glm::vec3(0.0f, 105.5f, 0.0f);
        model->velocity = glm::vec3(0.0f, -15.0f, 0.0f);
        VehicleInput ctrl;
        ctrl.vertical = -1.0f;
        model->Step(dt, ctrl);
        Require(model->controller.State() == DrivingState::Landing, "Fast Ctrl approach enters Landing");
        model->Step(dt, VehicleInput{});
        const float radial = glm::dot(model->velocity, glm::vec3(0.0f, 1.0f, 0.0f));
        Require(radial >= -(model->config.vehicle.landingHeightRate + 0.05f),
            "Landing caps the descent radialspeed to 3 m/s even from a fast approach");
        std::printf("PASS landing caps vertical convergence speed\n");
    }
}

static void TestLandingInterruptAndReentry() {
    const float dt = 1.0f / 60.0f;
    SpaceBikeConfig storage;
    std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
    model->position = glm::vec3(0.0f, 105.5f, 0.0f);
    model->velocity = glm::vec3(0.0f, -6.0f, 0.0f);
    VehicleInput none;
    model->Step(dt, none);
    Require(model->controller.State() == DrivingState::Landing, "Setup reaches Landing");

    VehicleInput space;
    space.vertical = 1.0f;
    model->Step(dt, space);
    Require(model->controller.State() == DrivingState::Flying, "Space interrupts Landing and returns to Flying");
    for (int step = 0; step < 120; ++step) {
        model->Step(dt, space);
        Require(model->controller.State() == DrivingState::Flying, "Space held suppresses re-landing");
    }
    Require(model->velocity.y > 1.0f, "Space interrupt ascends");

    // After release and a fresh approach, auto landing is armed again.
    model->position = glm::vec3(0.0f, 105.5f, 0.0f);
    model->velocity = glm::vec3(0.0f, -6.0f, 0.0f);
    model->Step(dt, none);
    Require(model->controller.State() == DrivingState::Landing, "Fresh approach after interrupt lands again");

    // Immediate release after a cancel stays suppressed for the re-entry delay.
    VehicleInput space2;
    space2.vertical = 1.0f;
    model->Step(dt, space2);
    Require(model->controller.State() == DrivingState::Flying, "Second Space interrupt works");
    model->position = glm::vec3(0.0f, 105.5f, 0.0f);
    model->velocity = glm::vec3(0.0f, -3.0f, 0.0f);
    bool landedEarly = false;
    const int suppressedSteps = 12; // 0.2 s < 0.5 s delay
    for (int step = 0; step < suppressedSteps; ++step) {
        model->Step(dt, none);
        if (model->controller.State() == DrivingState::Landing) landedEarly = true;
    }
    Require(!landedEarly, "Cancelled landing is suppressed briefly before auto re-entry");
    std::printf("PASS Space interrupt, suppression and re-approach landing\n");
}

static void TestSurfaceTraversal() {
    const float dt = 1.0f / 60.0f;
    SimModel model(DefaultSpaceBikeConfig());
    VehicleInput drive;
    drive.forward = 1.0f;
    ChaseCameraState camera;
    bool reachedBottom = false;
    float minClearance = 1.0e9f;
    float maxClearance = -1.0e9f;
    for (int step = 0; step < 2160; ++step) {
        const auto out = model.Step(dt, drive);
        Require(model.controller.State() == DrivingState::Surface, "Driving around the planet stays on Surface");
        Require(std::isfinite(model.position.x) && std::isfinite(model.position.y) &&
            std::isfinite(model.position.z), "Surface position stays finite");
        const float clearance = model.ClearanceToBody(0);
        if (step > 300) {
            minClearance = std::min(minClearance, clearance);
            maxClearance = std::max(maxClearance, clearance);
        }
        Require(std::abs(clearance - 0.5f) < 0.01f, "Surface keeps hover clearance near 0.5 m");
        const glm::vec3 up = model.orientation * glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 forward = out.orientation * glm::vec3(1.0f, 0.0f, 0.0f);
        Require(std::abs(glm::dot(forward, up)) < 1.0e-3f, "Forward remains tangent to the planet");
        const glm::vec3 radial = SafeNormalize(model.position);
        Require(glm::dot(up, radial) > 0.999f, "Bike up follows the planet radial");
        if (model.position.y < -50.0f) reachedBottom = true;
        const CameraPose pose = ComputeChaseCameraPose(camera, model.position, forward, up, dt, false);
        Require(glm::dot(camera.smoothedUp, up) > 0.5f, "Chase camera up does not flip over the bottom");
        Require(std::isfinite(pose.cameraToWorld[0][0]), "Chase camera stays finite");
    }
    Require(reachedBottom, "A full traversal passes under the planet");
    std::printf("PASS full surface loop: clearance [%.5f, %.5f] m, no camera flip\n", minClearance, maxClearance);
}

static void TestSatelliteStayAndLeave() {
    const float dt = 1.0f / 60.0f;
    SpaceBikeConfig config = DefaultSpaceBikeConfig();
    config.spawnBodyId = 1; // Gray A1
    SimModel model(config);
    Require(NearVec(model.position, glm::vec3(220.0f, 16.0f, 0.0f)), "Spawn on satellite top");
    VehicleInput none;
    for (int step = 0; step < 1800; ++step) {
        model.Step(dt, none);
        Require(model.controller.State() == DrivingState::Surface, "Stay on satellite stays Surface");
        Require(std::abs(model.ClearanceToBody(1) - 0.5f) < 0.01f, "Satellite clearance stays 0.5 m");
        Require(glm::length(model.position - model.CenterOfBody(1) - glm::vec3(0.0f, 16.0f, 0.0f)) < 0.05f,
            "Relative position on satellite stays stable");
        Require(std::isfinite(model.position.x), "Satellite position finite");
    }
    Require(NearVec(model.position, glm::vec3(0.0f, 16.0f, 220.0f), 0.1f), "After 30 s the bike follows A1 to (0,16,220)");

    // Drive along the satellite surface, then take off.
    VehicleInput drive;
    drive.forward = 1.0f;
    for (int step = 0; step < 90; ++step) {
        model.Step(dt, drive);
        Require(model.controller.State() == DrivingState::Surface, "Driving on satellite stays Surface");
        Require(std::abs(model.ClearanceToBody(1) - 0.5f) < 0.02f, "Satellite driving keeps clearance");
    }
    VehicleInput takeoff;
    takeoff.forward = 1.0f;
    takeoff.vertical = 1.0f;
    int guard = 0;
    while (model.controller.State() != DrivingState::Flying && guard++ < 600) model.Step(dt, takeoff);
    Require(model.controller.State() == DrivingState::Flying, "Takeoff from satellite reaches Flying");
    const glm::vec3 departure = model.position;
    for (int step = 0; step < 240; ++step) model.Step(dt, none);
    Require(model.controller.State() == DrivingState::Flying, "Leaving the satellite stays in Flying");
    Require(glm::length(model.velocity) < 0.2f, "Releasing keys after satellite takeoff brakes in world space");
    Require(glm::length(model.position - model.CenterOfBody(1)) > 30.0f,
        "Satellite moves on without dragging the flying bike");
    Require(glm::length(model.position - departure) > 1.0f, "Bike moves relative to the satellite after departing");
    std::printf("PASS satellite stay (30 s), drive, takeoff and independent flight\n");
}

static void TestRespawnAndGuards() {
    const float dt = 1.0f / 60.0f;
    {
        SimModel model(DefaultSpaceBikeConfig());
        const glm::vec3 spawnPosition = model.controller.SpawnPosition();
        model.position = glm::vec3(0.0f, 0.0f, 0.0f);
        model.velocity = glm::vec3(10.0f, 0.0f, 0.0f);
        const auto out = model.Step(dt, VehicleInput{});
        Require(out.teleport, "Center proximity triggers respawn teleport");
        Require(NearVec(out.teleportPosition, spawnPosition), "Respawn uses A-top spawn");
        Require(NearVec(out.teleportRotation * glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)),
            "Respawn faces +X");
        Require(model.controller.State() == DrivingState::Surface && model.controller.TargetBody() == 0,
            "Respawn returns to Surface on spawn body");
        Require(glm::length(model.velocity) < 1.0e-6f, "Respawn zeroes velocity");
        Require(std::abs(model.ClearanceToBody(0) - 0.5f) < 0.01f, "Respawn clearance is hover height");
    }
    {
        SimModel model(DefaultSpaceBikeConfig());
        const glm::vec3 position = model.position;
        const glm::vec3 velocity = glm::vec3(1.0f, 2.0f, 3.0f);
        const auto snapshots = model.SnapshotsAt(model.time);
        const auto out = model.controller.Update(0.0f, VehicleInput{}, snapshots, position, velocity);
        Require(!out.teleport && out.worldVelocity == velocity, "dt=0 does not advance the controller");
        Require(model.controller.State() == DrivingState::Surface, "dt=0 keeps state");
    }
    {
        SimModel model(DefaultSpaceBikeConfig());
        VehicleInput bad;
        bad.forward = std::nanf("");
        bad.steer = std::nanf("");
        bad.vertical = std::nanf("");
        bad.mouseDelta = glm::vec2(std::nanf(""), std::numeric_limits<float>::infinity());
        const auto out = model.Step(dt, bad);
        Require(std::isfinite(out.worldVelocity.x) && std::isfinite(out.worldVelocity.y) &&
            std::isfinite(out.worldVelocity.z), "Non-finite input is sanitized");
        Require(std::isfinite(out.orientation.w), "Orientation finite after bad input");
    }
    {
        SimModel model(DefaultSpaceBikeConfig());
        model.velocity = glm::vec3(std::nanf(""), 0.0f, 0.0f);
        const auto snapshots = model.SnapshotsAt(model.time + dt);
        const auto out = model.controller.Update(dt, VehicleInput{}, snapshots, glm::vec3(0.0f, 101.0f, 0.0f), model.velocity);
        Require(out.teleport, "Non-finite vehicle velocity triggers safe respawn");
        Require(std::isfinite(out.teleportPosition.y), "Respawn teleport position finite");
    }
    std::printf("PASS respawn, dt=0, and non-finite guards\n");
}


static void TestFlightControlsAndLandingAlignment() {
    const float dt = 1.0f / 60.0f;
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        model->position = glm::vec3(0.0f, 200.0f, 0.0f);
        model->velocity = glm::vec3(0.0f);

        VehicleInput mouseRight;
        mouseRight.mouseCaptured = true;
        mouseRight.mouseDelta = glm::vec2(10.0f, 0.0f);
        model->Step(dt, mouseRight);
        const glm::vec3 forward = model->controller.Orientation() * glm::vec3(1.0f, 0.0f, 0.0f);
        const glm::vec3 up = model->controller.Orientation() * glm::vec3(0.0f, 1.0f, 0.0f);
        Require(forward.z > 0.0f, "Captured mouse right yaws right in Flying");
        Require(up.y > 0.99f, "Mouse yaw keeps local up");

        VehicleInput uncaptured;
        uncaptured.mouseCaptured = false;
        uncaptured.mouseDelta = glm::vec2(100.0f, 0.0f);
        const glm::vec3 before = model->controller.Orientation() * glm::vec3(1.0f, 0.0f, 0.0f);
        model->Step(dt, uncaptured);
        const glm::vec3 after = model->controller.Orientation() * glm::vec3(1.0f, 0.0f, 0.0f);
        Require(glm::dot(before, after) > 0.9999f, "Uncaptured mouse delta is ignored");
        std::printf("PASS flight mouse look requires cursor capture and yaws right\n");
    }
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        model->position = glm::vec3(0.0f, 200.0f, 0.0f);
        model->velocity = glm::vec3(0.0f);
        VehicleInput mouseLeft;
        mouseLeft.mouseCaptured = true;
        mouseLeft.mouseDelta = glm::vec2(-10.0f, 0.0f);
        model->Step(dt, mouseLeft);
        const glm::vec3 forward = model->controller.Orientation() * glm::vec3(1.0f, 0.0f, 0.0f);
        Require(forward.z < 0.0f, "A/D steer left rotates forward toward -Z");
    }
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        model->position = glm::vec3(0.0f, 200.0f, 0.0f);
        model->velocity = glm::vec3(0.0f);
        VehicleInput mouseUp;
        mouseUp.mouseCaptured = true;
        mouseUp.mouseDelta = glm::vec2(0.0f, -10.0f);
        model->Step(dt, mouseUp);
        const glm::vec3 forward = model->controller.Orientation() * glm::vec3(1.0f, 0.0f, 0.0f);
        Require(forward.y > 0.0f, "Captured mouse up pitches the nose up");
    }
    {
        SpaceBikeConfig storage;
        std::unique_ptr<SimModel> model(MakeFlyingModel(&storage));
        VehicleInput pitch;
        pitch.mouseCaptured = true;
        pitch.mouseDelta = glm::vec2(0.0f, -20.0f);
        for (int step = 0; step < 10; ++step) model->Step(dt, pitch);
        const glm::vec3 tiltedUp = model->controller.Orientation() * glm::vec3(0.0f, 1.0f, 0.0f);
        Require(glm::dot(tiltedUp, glm::vec3(0.0f, 1.0f, 0.0f)) < 0.99f, "Pitch tilts the local up");

        model->position = glm::vec3(0.0f, 105.5f, 0.0f); // clearance 5 m
        model->velocity = glm::vec3(0.0f, -6.0f, 0.0f);
        VehicleInput ctrl;
        ctrl.vertical = -1.0f;
        model->Step(dt, ctrl);
        Require(model->controller.State() == DrivingState::Landing, "Tilted flight can enter Landing");
        const glm::vec3 entryUp = model->controller.Orientation() * glm::vec3(0.0f, 1.0f, 0.0f);
        Require(glm::dot(entryUp, glm::vec3(0.0f, 1.0f, 0.0f)) < 0.999f,
            "Landing aligns local up smoothly rather than snapping in one step");
        VehicleInput none;
        for (int step = 0; step < 600 && model->controller.State() != DrivingState::Surface; ++step)
            model->Step(dt, none);
        Require(model->controller.State() == DrivingState::Surface, "Tilted landing reaches Surface");
        const glm::vec3 finalUp = model->controller.Orientation() * glm::vec3(0.0f, 1.0f, 0.0f);
        Require(glm::dot(finalUp, glm::vec3(0.0f, 1.0f, 0.0f)) > 0.999f,
            "Landing finishes aligned to the radial up");
        std::printf("PASS flight controls and smooth landing alignment\n");
    }
}

static void TestSurfaceSteerReverseBoost() {
    const float dt = 1.0f / 60.0f;
    const SpaceBikeConfig config = DefaultSpaceBikeConfig();
    const auto forwardOf = [](const SimModel& model) {
        return model.orientation * glm::vec3(1.0f, 0.0f, 0.0f);
    };
    {
        // A (+1 steer) turns the forward vector around the local up by turnRate per second.
        SimModel model(config);
        VehicleInput drive;
        drive.forward = 1.0f;
        for (int step = 0; step < 120; ++step) model.Step(dt, drive);
        const glm::vec3 before = forwardOf(model);
        const glm::vec3 turnAxis = SafeNormalize(model.position);
        drive.steer = 1.0f;
        constexpr int kSteps = 30;
        for (int step = 0; step < kSteps; ++step) {
            model.Step(dt, drive);
            Require(model.controller.State() == DrivingState::Surface, "Steering while driving stays on Surface");
        }
        const glm::vec3 after = forwardOf(model);
        const float expectedAngle = config.vehicle.turnRate * dt * static_cast<float>(kSteps);
        Require(std::abs(std::acos(std::clamp(glm::dot(before, after), -1.0f, 1.0f)) - expectedAngle) < 0.02f,
            "A turns forward by turnRate * dt per step");
        Require(glm::dot(glm::cross(before, after), turnAxis) > 0.0f, "A turns left around the local up");
        Require(std::abs(model.ClearanceToBody(0) - 0.5f) < 0.05f, "Steering keeps the hover clearance");
    }
    {
        // S brakes first and then reverses; speed never drops faster than the brake deceleration.
        SimModel model(config);
        VehicleInput drive;
        drive.forward = 1.0f;
        for (int step = 0; step < 120; ++step) model.Step(dt, drive);
        float previousSpeed = glm::dot(model.velocity, forwardOf(model));
        Require(previousSpeed > 20.0f, "Setup reaches driving speed");
        drive.forward = -1.0f;
        for (int step = 0; step < 600; ++step) {
            model.Step(dt, drive);
            const float speed = glm::dot(model.velocity, forwardOf(model));
            Require(speed >= previousSpeed - config.vehicle.brakeDeceleration * dt - 0.05f, // 0.05 = surface-follow jitter
                "S brakes smoothly instead of jumping to reverse speed");
            previousSpeed = std::min(previousSpeed, speed);
            Require(model.controller.State() == DrivingState::Surface, "Reversing stays on Surface");
        }
        Require(std::abs(previousSpeed + config.vehicle.reverseSpeed) < 0.05f,
            "S eventually reverses at reverseSpeed");
        Require(std::abs(model.ClearanceToBody(0) - 0.5f) < 0.05f, "Reversing keeps the hover clearance");
    }
    {
        // Shift raises the cruise limit; releasing it returns to cruise speed.
        SimModel model(config);
        VehicleInput boost;
        boost.forward = 1.0f;
        boost.boost = true;
        for (int step = 0; step < 600; ++step) model.Step(dt, boost);
        Require(glm::dot(model.velocity, forwardOf(model)) > config.vehicle.boostSpeed - 0.5f,
            "Shift accelerates up to boostSpeed");
        Require(std::abs(model.ClearanceToBody(0) - 0.5f) < 0.05f, "Boosting keeps the hover clearance");
        boost.boost = false;
        for (int step = 0; step < 300; ++step) model.Step(dt, boost);
        Require(std::abs(glm::dot(model.velocity, forwardOf(model)) - config.vehicle.cruiseSpeed) < 0.5f,
            "Releasing Shift settles back to cruiseSpeed");
    }
    std::printf("PASS surface steering, brake-then-reverse and boost\n");
}

static void TestSurfaceTraversalLowFrameRate() {
    // Handoff step 8: low frame rate (engine dt cap, Application.cpp kMaxDt) at boost speed.
    const float dt = 0.05f;
    SimModel model(DefaultSpaceBikeConfig());
    VehicleInput drive;
    drive.forward = 1.0f;
    drive.boost = true;
    ChaseCameraState camera;
    float minClearance = 1.0e9f;
    float maxClearance = -1.0e9f;
    bool reachedBottom = false;
    for (int step = 0; step < 260; ++step) {
        const auto out = model.Step(dt, drive);
        Require(model.controller.State() == DrivingState::Surface, "Low frame rate boost stays on Surface");
        Require(IsFiniteVec3(model.position) && IsFiniteVec3(model.velocity), "Low frame rate stays finite");
        Require(std::isfinite(out.orientation.w) && std::isfinite(out.orientation.x), "Low frame rate orientation finite");
        Require(glm::length(model.velocity) > 0.5f, "Low frame rate keeps driving");
        const float clearance = model.ClearanceToBody(0);
        Require(clearance > 0.2f, "Low frame rate boost does not sink into the planet");
        if (step > 20) {
            minClearance = std::min(minClearance, clearance);
            maxClearance = std::max(maxClearance, clearance);
        }
        const glm::vec3 up = model.orientation * glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 forward = out.orientation * glm::vec3(1.0f, 0.0f, 0.0f);
        Require(glm::dot(up, SafeNormalize(model.position)) > 0.99f, "Low frame rate keeps up radial");
        Require(std::abs(glm::dot(forward, up)) < 1.0e-2f, "Low frame rate keeps forward tangent");
        if (model.position.y < -50.0f) reachedBottom = true;
        ComputeChaseCameraPose(camera, model.position, forward, up, dt, false);
        Require(glm::dot(camera.smoothedUp, up) > 0.5f, "Low frame rate camera up does not flip");
    }
    Require(reachedBottom, "Low frame rate boost passes under the planet");
    Require(maxClearance - 0.5f < 0.25f, "Low frame rate boost does not lift off the surface");
    std::printf("PASS surface loop at dt=0.05 s and boost speed: clearance [%.4f, %.4f] m\n",
        minClearance, maxClearance);
}

int main() {
    TestDefaultConfig();
    TestConfigValidation();
    TestOrbitPositions();
    TestRelativeKinematics();
    TestBasisAndCamera();
    TestTakeoffTiming();
    TestCanFlyAndShortPress();
    TestLanding();
    TestLandingInterruptAndReentry();
    TestSurfaceTraversal();
    TestSurfaceSteerReverseBoost();
    TestSurfaceTraversalLowFrameRate();
    TestSatelliteStayAndLeave();
    TestRespawnAndGuards();
    TestFlightControlsAndLandingAlignment();
    std::printf("PASS all SpaceBike logic foundation tests\n");
    return 0;
}
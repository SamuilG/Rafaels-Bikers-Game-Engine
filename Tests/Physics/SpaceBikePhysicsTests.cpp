#include "Projects/Bikers/SpaceBike/SpaceBikeConfig.hpp"
#include "Projects/Bikers/SpaceBike/SpaceBikeMath.hpp"
#include "Runtime/Core/FrameScheduler.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace JPH;
using namespace engine::spacebike;

static void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

#ifdef JPH_ENABLE_ASSERTS
static bool AssertImpl(const char* expression, const char* message, const char* file, uint line) {
    std::fprintf(stderr, "Jolt assert: %s:%u %s %s\n", file, line, expression, message ? message : "");
    std::abort();
}
#endif

namespace {
constexpr ObjectLayer kNonMovingLayer = 0;
constexpr ObjectLayer kMovingLayer = 1;
constexpr BroadPhaseLayer kNonMovingBroadPhase(0);
constexpr BroadPhaseLayer kMovingBroadPhase(1);

class TestLayers final : public BroadPhaseLayerInterface {
public:
    uint GetNumBroadPhaseLayers() const override { return 2; }
    BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer layer) const override {
        return layer == kNonMovingLayer ? kNonMovingBroadPhase : kMovingBroadPhase;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(BroadPhaseLayer layer) const override {
        return layer == kNonMovingBroadPhase ? "NON_MOVING" : "MOVING";
    }
#endif
};

class TestBroadPhaseFilter final : public ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(ObjectLayer layer, BroadPhaseLayer broadPhase) const override {
        if (layer == kNonMovingLayer) return broadPhase == kMovingBroadPhase;
        return true;
    }
};

class TestPairFilter final : public ObjectLayerPairFilter {
public:
    bool ShouldCollide(ObjectLayer first, ObjectLayer second) const override {
        if (first == kNonMovingLayer) return second == kMovingLayer;
        return true;
    }
};

class SpaceBikeTestWorld {
public:
    SpaceBikeTestWorld() : allocator(10 * 1024 * 1024), jobs(1024) {
        physics.Init(64, 0, 64, 64, layers, broadPhaseFilter, pairFilter);
        // Mirror the engine: global gravity stays at Jolt's default; vehicles opt out per body.
    }

    ~SpaceBikeTestWorld() {
        for (const auto& body : bodies) {
            if (interface().IsAdded(body)) interface().RemoveBody(body);
            interface().DestroyBody(body);
        }
    }

    BodyInterface& interface() { return physics.GetBodyInterface(); }

    BodyID CreateSphere(EMotionType motion, ObjectLayer layer, const glm::vec3& position, float radius,
        float mass = 100.0f, float gravityFactor = 0.0f, bool linearCast = false, bool allowSleeping = false) {
        SphereShapeSettings shapeSettings(radius);
        shapeSettings.mDensity = 1000.0f;
        ShapeRefC shape = shapeSettings.Create().Get();
        Require(shape != nullptr, "sphere shape created");
        BodyCreationSettings settings(shape, RVec3(position.x, position.y, position.z), Quat::sIdentity(), motion, layer);
        if (motion == EMotionType::Dynamic) {
            settings.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = mass;
            settings.mGravityFactor = gravityFactor;
            settings.mMotionQuality = linearCast ? EMotionQuality::LinearCast : EMotionQuality::Discrete;
            settings.mLinearDamping = 0.0f;
            settings.mAngularDamping = 0.0f;
        }
        settings.mAllowSleeping = allowSleeping;
        Body* body = interface().CreateBody(settings);
        Require(body != nullptr, "sphere body created");
        const BodyID id = body->GetID();
        interface().AddBody(id, motion == EMotionType::Static ? EActivation::DontActivate : EActivation::Activate);
        bodies.push_back(id);
        return id;
    }

    void Update(float dt) {
        Require(physics.Update(dt, 1, &allocator, &jobs) == EPhysicsUpdateError::None, "Jolt update succeeds");
    }

    glm::vec3 Position(BodyID id) {
        const RVec3 value = interface().GetPosition(id);
        return glm::vec3(static_cast<float>(value.GetX()), static_cast<float>(value.GetY()),
            static_cast<float>(value.GetZ()));
    }

    PhysicsSystem physics;

private:
    TestLayers layers;
    TestBroadPhaseFilter broadPhaseFilter;
    TestPairFilter pairFilter;
    TempAllocatorImpl allocator;
    JobSystemSingleThreaded jobs;
    std::vector<BodyID> bodies;
};

bool NearVec3(const glm::vec3& a, const glm::vec3& b, float epsilon) {
    return glm::length(a - b) <= epsilon;
}

void MoveTo(SpaceBikeTestWorld& world, BodyID id, const glm::vec3& target, float dt) {
    world.interface().MoveKinematic(id, RVec3(target.x, target.y, target.z), Quat::sIdentity(), dt);
}

} // namespace

static void TestOrbitKinematicAndPause() {
    SpaceBikeTestWorld world;
    const SpaceBikeConfig config = DefaultSpaceBikeConfig();
    std::vector<glm::vec3> fixedCenters;
    for (const auto& body : config.bodies) fixedCenters.push_back(body.position);
    const auto initial = ResolveBodyCenters(config, fixedCenters, 0.0f);

    const BodyID planetA = world.CreateSphere(EMotionType::Static, kNonMovingLayer, initial[0], config.bodies[0].radius);
    const BodyID satelliteA1 = world.CreateSphere(EMotionType::Kinematic, kMovingLayer, initial[1], config.bodies[1].radius);
    const BodyID satelliteA2 = world.CreateSphere(EMotionType::Kinematic, kMovingLayer, initial[2], config.bodies[2].radius);
    (void)planetA;

    const float dt = 1.0f / 60.0f;
    double time = 0.0;
    bool checked30 = false;
    bool checked120 = false;
    for (int step = 0; step < 120 * 60; ++step) {
        const double nextTime = time + static_cast<double>(dt);
        const auto next = ResolveBodyCenters(config, fixedCenters, nextTime);
        MoveTo(world, satelliteA1, next[1], dt);
        MoveTo(world, satelliteA2, next[2], dt);
        world.Update(dt);
        time = nextTime;

        if (!checked30 && step == 1800 - 1) {
            const glm::vec3 a1 = world.Position(satelliteA1);
            const glm::vec3 a2 = world.Position(satelliteA2);
            Require(NearVec3(a1, glm::vec3(0.0f, 0.0f, 220.0f), 0.05f),
                "A1 body reaches (0,0,220) at 30 s");
            Require(NearVec3(a2, glm::vec3(-150.0f, 0.0f, -259.8076f), 0.05f),
                "A2 body reaches its t=30 orbit position");
            checked30 = true;
        }
        if (!checked120 && step == 7200 - 1) {
            Require(NearVec3(world.Position(satelliteA1), glm::vec3(220.0f, 0.0f, 0.0f), 0.05f),
                "A1 body returns to (220,0,0) at 120 s");
            Require(NearVec3(world.Position(satelliteA2), glm::vec3(150.0f, 0.0f, 259.8076f), 0.05f),
                "A2 body reaches its t=120 orbit position");
            checked120 = true;
        }
    }
    Require(checked30 && checked120, "Orbit positions at 30 s and 120 s were checked");

    // Pause and resume run through the engine's real frame gates, as Application does:
    // scene Update (MoveKinematic) is gameplay, the Jolt step is physics.
    engine::GameFlowController flow;
    const engine::FrameSteps steps{
        .gameplay = [&](float) {
            const double nextTime = time + static_cast<double>(dt);
            const auto next = ResolveBodyCenters(config, fixedCenters, nextTime);
            MoveTo(world, satelliteA1, next[1], dt);
            MoveTo(world, satelliteA2, next[2], dt);
            time = nextTime;
        },
        .physics = [&](float) { world.Update(dt); },
    };
    const auto runFrame = [&] {
        engine::FrameScheduler::Execute(engine::FrameScheduler::BeginFrame(flow, [] { return true; }), dt, steps);
    };

    flow.Request(engine::GameFlowCommand::Start);
    const glm::vec3 beforePlay = world.Position(satelliteA1);
    runFrame();
    Require(glm::length(world.Position(satelliteA1) - beforePlay) > 0.1f, "Playing frame advances the orbit");

    flow.Request(engine::GameFlowCommand::Pause);
    const glm::vec3 frozen = world.Position(satelliteA1);
    const glm::vec3 frozenA2 = world.Position(satelliteA2);
    const double frozenTime = time;
    for (int frame = 0; frame < 60; ++frame) runFrame();
    Require(time == frozenTime, "Paused frames do not advance simulation time");
    Require(NearVec3(world.Position(satelliteA1), frozen, 1.0e-4f), "Paused satellite does not move");
    Require(NearVec3(world.Position(satelliteA2), frozenA2, 1.0e-4f), "Second satellite also stays put while paused");

    flow.Request(engine::GameFlowCommand::Resume);
    runFrame();
    const glm::vec3 afterResume = world.Position(satelliteA1);
    const auto resumed = ResolveBodyCenters(config, fixedCenters, time);
    Require(NearVec3(afterResume, resumed[1], 0.05f), "Resume continues from the frozen simulation time");
    Require(glm::length(afterResume - frozen) < 1.0f, "Resume does not jump forward over paused time");
    std::printf("PASS Jolt kinematic orbit positions at 0/30/120 s, pause freeze and resume\n");
}

static void TestGravityZeroAndStaticCollision() {
    SpaceBikeTestWorld world;
    const BodyID planetA = world.CreateSphere(EMotionType::Static, kNonMovingLayer, glm::vec3(0.0f), 100.0f);
    (void)planetA;
    const glm::vec3 spawn(0.0f, 101.0f, 0.0f);
    const BodyID bike = world.CreateSphere(EMotionType::Dynamic, kMovingLayer, spawn, 0.5f, 100.0f, 0.0f, true);
    const BodyID control = world.CreateSphere(EMotionType::Dynamic, kMovingLayer,
        glm::vec3(0.0f, 250.0f, 0.0f), 0.5f, 100.0f, 1.0f, false);

    const float dt = 1.0f / 60.0f;
    for (int step = 0; step < 60; ++step) world.Update(dt);
    Require(NearVec3(world.Position(bike), spawn, 1.0e-3f), "Vehicle with gravity factor 0 does not fall");
    Require(world.Position(control).y < 249.0f, "Global gravity still affects ordinary dynamic bodies");

    world.interface().SetLinearVelocity(bike, Vec3(0.0f, -10.0f, 0.0f));
    for (int step = 0; step < 60; ++step) world.Update(dt);
    const glm::vec3 landed = world.Position(bike);
    const float distance = glm::length(landed);
    Require(std::isfinite(landed.y) && landed.y > 100.0f, "Vehicle does not tunnel through the static planet");
    Require(distance >= 100.0f + 0.5f - 0.05f, "Vehicle is pushed back to the planet surface");
    std::printf("PASS gravity factor 0 and static sphere collision (center distance %.4f)\n", distance);
}

static void TestKinematicCollisionAndHighSpeed() {
    {
        SpaceBikeTestWorld world;
        const BodyID satellite = world.CreateSphere(EMotionType::Kinematic, kMovingLayer,
            glm::vec3(220.0f, 0.0f, 0.0f), 15.0f);
        const glm::vec3 bikeStart(220.0f, 0.0f, 16.0f);
        const BodyID bike = world.CreateSphere(EMotionType::Dynamic, kMovingLayer, bikeStart, 0.5f, 100.0f, 0.0f, true);
        const float dt = 1.0f / 60.0f;
        const float satelliteSpeed = 10.0f;
        glm::vec3 satelliteCenter(220.0f, 0.0f, 0.0f);
        for (int step = 0; step < 30; ++step) {
            satelliteCenter.z += satelliteSpeed * dt;
            MoveTo(world, satellite, satelliteCenter, dt);
            world.Update(dt);
        }
        const glm::vec3 bikePosition = world.Position(bike);
        const float separation = glm::length(bikePosition - satelliteCenter);
        Require(bikePosition.z > bikeStart.z + 0.5f, "Kinematic satellite pushes the dynamic vehicle");
        Require(separation >= 15.0f + 0.5f - 0.1f, "Kinematic collision keeps the vehicle outside the satellite");
        Require(std::isfinite(bikePosition.x) && std::isfinite(bikePosition.z), "Kinematic collision stays finite");
        std::printf("PASS kinematic sphere collision moves the vehicle (separation %.3f)\n", separation);
    }
    {
        SpaceBikeTestWorld world;
        world.CreateSphere(EMotionType::Static, kNonMovingLayer, glm::vec3(0.0f), 100.0f);
        const BodyID bike = world.CreateSphere(EMotionType::Dynamic, kMovingLayer,
            glm::vec3(0.0f, 101.0f, 0.0f), 0.5f, 100.0f, 0.0f, true);
        world.interface().SetLinearVelocity(bike, Vec3(0.0f, -100.0f, 0.0f));
        // 1/60 s and the engine's dt cap (Application.cpp kMaxDt) at 100 m/s downward.
        for (const float dt : {1.0f / 60.0f, 0.05f}) {
            for (int step = 0; step < 60; ++step) {
                world.Update(dt);
                const glm::vec3 position = world.Position(bike);
                Require(std::isfinite(position.y), "High-speed LinearCast position stays finite");
                Require(glm::length(position) >= 100.5f - 0.15f, "High-speed vehicle does not penetrate the planet");
            }
        }
        std::printf("PASS high-speed sphere collision with LinearCast at dt=1/60 s and dt=0.05 s\n");
    }
}

int main() {
    RegisterDefaultAllocator();
    JPH_IF_ENABLE_ASSERTS(AssertFailed = AssertImpl;)
    Factory::sInstance = new Factory();
    RegisterTypes();

    TestOrbitKinematicAndPause();
    TestGravityZeroAndStaticCollision();
    TestKinematicCollisionAndHighSpeed();

    UnregisterTypes();
    delete Factory::sInstance;
    Factory::sInstance = nullptr;
    std::puts("PASS all SpaceBike Jolt physics tests");
    return 0;
}
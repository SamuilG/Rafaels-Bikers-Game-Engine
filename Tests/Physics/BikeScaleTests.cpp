#include "AudioSystem/AudioSystem.hpp"
#include "Input/InputSystem.hpp"
#include "Physics/PhysicsSystem.hpp"
#include "Physics/bikeController.hpp"
#include "UserState/PlayerController.hpp"
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

// Drive the real input mappings without a window, GPU or audio device.
struct GLFWwindow {
    int pedal = -1;
    int steer = -1;
    bool reverse = false;
    bool jump = false;
};
extern "C" {
int glfwInit() { return GLFW_TRUE; }
int glfwUpdateGamepadMappings(const char*) { return GLFW_TRUE; }
void glfwPollEvents() {}
int glfwGetWindowAttrib(GLFWwindow*, int) { return GLFW_TRUE; }
int glfwJoystickPresent(int) { return GLFW_FALSE; }
int glfwJoystickIsGamepad(int) { return GLFW_FALSE; }
int glfwGetGamepadState(int, GLFWgamepadstate*) { return GLFW_FALSE; }
GLFWscrollfun glfwSetScrollCallback(GLFWwindow*, GLFWscrollfun) { return nullptr; }
void glfwGetCursorPos(GLFWwindow*, double* x, double* y) { *x = *y = 0; }
void glfwSetInputMode(GLFWwindow*, int, int) {}
int glfwGetInputMode(GLFWwindow*, int) { return GLFW_CURSOR_DISABLED; }
int glfwGetMouseButton(GLFWwindow* window, int button) { return button == window->pedal; }
int glfwGetKey(GLFWwindow* window, int key) {
    return key == window->steer || (key == GLFW_KEY_S && window->reverse) ||
        (key == GLFW_KEY_SPACE && window->jump);
}
}
void engine::AudioSystem::PlayOneShot(const std::string&) {}

namespace {
constexpr float kDt = 1.0f / 60.0f;
constexpr float kScale = 0.75f;

void Require(bool condition, const char* message, int frame = -1) {
    if (condition) return;
    if (frame >= 0) std::fprintf(stderr, "Frame %d: ", frame);
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(1);
}

struct TestBike {
    engine::PhysicsSystem& physics;
    engine::PlayerController player;
    engine::BikeController controller;
    JPH::BodyID id;

    TestBike(engine::PhysicsSystem& world, engine::InputSystem& input, float scale, float mass, float height)
        : physics(world), controller(world.GetJoltSystem(), &input, &player) {
        JPH::BodyCreationSettings settings(new JPH::BoxShape(JPH::Vec3(0.25f, 0.5f, 1.0f) * scale),
            JPH::RVec3(0, height, 0), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, Layers::MOVING);
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = mass;
        settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
        id = physics.get_body_interface().CreateAndAddBody(settings, JPH::EActivation::Activate);
        Require(!id.IsInvalid(), "create bike body");
        if (scale == 1.0f) controller.Init(id.GetIndexAndSequenceNumber());
        else controller.Init(id.GetIndexAndSequenceNumber(), scale);
        Require(player.State().bikeScale == scale, "publish the requested bike scale");
        Require(physics.get_body_interface().GetGravityFactor(id) == 1.5f * scale, "scale gravity");
    }

    ~TestBike() {
        physics.get_body_interface().RemoveBody(id);
        physics.get_body_interface().DestroyBody(id);
    }
};

void TestRide(engine::PhysicsSystem& physics, engine::InputSystem& input, GLFWwindow& window, float mass) {
    // Drop the bikes in separate vertical lanes so contacts cannot change the
    // comparison. The smaller bike falls more slowly and starts above the other.
    TestBike full(physics, input, 1.0f, mass, 0.0f);
    TestBike small(physics, input, kScale, mass, 5.0f);
    const auto offset = small.player.State().position;
    float peakSpeed = 0.0f, peakScaledSpeed = 0.0f;
    bool turned = false, reachedExtremeSpeed = false;
    for (int frame = 0; frame < 600; ++frame) {
        window = {};
        if (frame < 300 && frame % 6 == 0)
            window.pedal = frame % 12 == 0 ? GLFW_MOUSE_BUTTON_LEFT : GLFW_MOUSE_BUTTON_RIGHT;
        if (frame >= 90 && frame < 120) window.steer = GLFW_KEY_A;
        if (frame >= 180 && frame < 222) window.steer = GLFW_KEY_D;
        window.reverse = frame >= 320;
        input.Update(kDt);
        full.controller.Update(kDt);
        small.controller.Update(kDt);
        physics.Update(kDt);
        full.controller.SampleMotion();
        small.controller.SampleMotion();

        const auto& a = full.player.State();
        const auto& b = small.player.State();
        peakSpeed = std::max(peakSpeed, a.bikeSpeed);
        peakScaledSpeed = std::max(peakScaledSpeed, b.bikeSpeed);
        turned |= std::abs(a.bikeLeanAngle) > 0.1f;
        reachedExtremeSpeed |= a.isExtremeSpeed;
        Require(std::abs(a.bikeSpeed * kScale - b.bikeSpeed) < 1e-3f, "scaled speed", frame);
        Require(glm::length(a.position * kScale - (b.position - offset)) < 1e-3f, "scaled displacement", frame);
        Require(std::abs(a.bikeSteerAngle - b.bikeSteerAngle) < 1e-4f, "same steering", frame);
        Require(std::abs(a.bikeLeanAngle - b.bikeLeanAngle) < 1e-4f, "same lean", frame);
        Require(std::abs(a.bikeYaw - b.bikeYaw) < 1e-4f, "same heading", frame);
        Require(a.isExtremeSpeed == b.isExtremeSpeed, "same high-speed portal timing", frame);
    }
    Require(turned && reachedExtremeSpeed, "replay exercises steering and high speed");
    Require(full.controller.get_speed() < -1 && small.controller.get_speed() < -1, "both bikes reverse");
    std::printf("PASS 600 frames at %.0f kg, peak speeds %.5f and %.5f m/s\n", mass, peakSpeed, peakScaledSpeed);
}

void TestJump(engine::PhysicsSystem& physics, engine::InputSystem& input, GLFWwindow& window,
    float scale, float height, float expectedSpeed) {
    TestBike bike(physics, input, scale, 90.0f, height);
    bike.player.UnlockJump();
    window = {};
    input.Update(kDt);
    window.jump = true;
    input.Update(kDt);
    bike.controller.Update(kDt);
    Require(physics.get_body_interface().GetLinearVelocity(bike.id).GetY() == expectedSpeed,
        "scale both ground detection and jump velocity");
}
} // namespace

int main() {
    engine::PhysicsSystem physics;
    physics.Init();
    GLFWwindow window;
    engine::InputSystem input;
    input.Init();
    input.SetWindow(&window);
    input.Update(kDt);
    TestRide(physics, input, window, 90.0f);
    TestRide(physics, input, window, 45.0f);

    physics.create_ground_plane(0.0f);
    TestJump(physics, input, window, 1.0f, 1.7f, 16.0f);
    TestJump(physics, input, window, kScale, 1.7f, 0.0f);
    TestJump(physics, input, window, kScale, 1.25f, 12.0f);
    input.Shutdown();
    std::puts("PASS jump velocity and ground detection");
}

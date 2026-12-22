#include "Runtime/Input/InputSystem.hpp"
#include <iostream>
#include <stdexcept>
#include <unordered_map>

namespace {
int middle = GLFW_RELEASE;
int mode = GLFW_CURSOR_NORMAL;
int changes = 0;
int left = GLFW_RELEASE;
int right = GLFW_RELEASE;
bool focused = true;
GLFWscrollfun scroll = nullptr;
std::unordered_map<int, int> keys;
double cursor = 0;
void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
}
extern "C" {
int glfwInit() { return GLFW_TRUE; }
int glfwUpdateGamepadMappings(const char*) { return GLFW_TRUE; }
void glfwPollEvents() {}
int glfwGetKey(GLFWwindow*, int key) { return keys[key]; }
int glfwGetWindowAttrib(GLFWwindow*, int) { return focused ? GLFW_TRUE : GLFW_FALSE; }
int glfwJoystickPresent(int) { return GLFW_FALSE; }
int glfwJoystickIsGamepad(int) { return GLFW_FALSE; }
int glfwGetGamepadState(int, GLFWgamepadstate*) { return GLFW_FALSE; }
GLFWscrollfun glfwSetScrollCallback(GLFWwindow*, GLFWscrollfun callback) { scroll = callback; return nullptr; }
void glfwGetCursorPos(GLFWwindow*, double* x, double* y) { *x = cursor; *y = cursor; }
int glfwGetMouseButton(GLFWwindow*, int button) {
    switch (button) {
        case GLFW_MOUSE_BUTTON_LEFT: return left;
        case GLFW_MOUSE_BUTTON_RIGHT: return right;
        case GLFW_MOUSE_BUTTON_MIDDLE: return middle;
        default: return GLFW_RELEASE;
    }
}
void glfwSetInputMode(GLFWwindow*, int, int value) { mode = value; ++changes; cursor += 100; }
int glfwGetInputMode(GLFWwindow*, int) { return mode; }
}
int main() {
    try {
        engine::InputSystem input;
        input.Init();
        input.SetWindow(reinterpret_cast<GLFWwindow*>(1));
        input.Update(0.016f);
        input.UnmapKeyboardAction("MoveForward", GLFW_KEY_UP);
        input.UnmapKeyboardAction("MoveBackward", GLFW_KEY_DOWN);
        input.UnmapKeyboardAction("MissingAction", GLFW_KEY_UP);
        input.MapKeyboardAction("DebugAddFuel", GLFW_KEY_UP);
        input.MapKeyboardAction("DebugRemoveFuel", GLFW_KEY_DOWN);
        keys[GLFW_KEY_UP] = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsGameplayActionPressed("DebugAddFuel") && !input.IsActionHeld("MoveForward"),
            "Up triggers fuel addition without driving the bike");
        input.Update(0.016f);
        Require(!input.IsGameplayActionPressed("DebugAddFuel"), "Holding Up must not add another tank");
        keys.clear(); input.Update(0.016f);
        keys[GLFW_KEY_DOWN] = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsGameplayActionPressed("DebugRemoveFuel") && !input.IsActionHeld("MoveBackward"),
            "Down triggers fuel removal without braking");
        input.Update(0.016f);
        Require(!input.IsGameplayActionPressed("DebugRemoveFuel"), "Holding Down must not remove another tank");
        keys.clear(); input.Update(0.016f);
        input.SetGameplayInputEnabled(false);
        keys[GLFW_KEY_UP] = GLFW_PRESS; input.Update(0.016f);
        Require(!input.IsGameplayActionPressed("DebugAddFuel"), "Disabled gameplay must block fuel testing");
        keys.clear(); input.Update(0.016f);
        input.SetGameplayInputEnabled(true);
        keys[GLFW_KEY_W] = keys[GLFW_KEY_S] = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsGameplayActionHeld("MoveForward") && input.IsGameplayActionHeld("MoveBackward"),
            "Reassigning arrow keys preserves W/S movement");
        keys.clear(); input.Update(0.016f);
        std::cout << "PASS fuel shortcut edges, gameplay gating and independent W/S controls\n";
        Require(!input.IsMouseCaptured() && changes == 0, "Idle must not capture");
        middle = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsMouseCaptured() && changes == 1, "First press must capture exactly once");
        Require(input.GetMouseDelta() == glm::vec2(0), "Capture frame must discard cursor warp");
        input.Update(0.016f);
        Require(input.GetMouseDelta() == glm::vec2(0), "Next frame must discard cursor warp");
        input.SetGameplayInputEnabled(false);
        input.ResetForNewSession();
        for (int i = 0; i < 5; ++i) input.Update(0.016f);
        Require(input.IsMouseCaptured() && changes == 1, "Holding, gameplay gating and session reset must preserve capture");
        middle = GLFW_RELEASE;
        input.Update(0.016f);
        Require(input.IsMouseCaptured() && changes == 1, "Button release must preserve capture");
        middle = GLFW_PRESS;
        input.Update(0.016f);
        Require(!input.IsMouseCaptured() && changes == 2, "Second press must release even when gameplay input is disabled");
        input.Update(0.016f);
        Require(!input.IsMouseCaptured() && changes == 2, "Holding second press must not recapture");
        std::cout << "PASS middle-button edges, capture persistence and cursor warp suppression\n";

        using Owner = engine::InputSystem::MouseCaptureOwner;
        const engine::InputSystem::MouseCaptureRegion game{100, 100, 200, 200};
        middle = GLFW_RELEASE; input.Update(0.016f);
        cursor = 150;
        input.ConfigureMouseCapture(false, game, Owner::GameViewport);
        middle = GLFW_PRESS; input.Update(0.016f);
        Require(!input.IsMouseCaptured(), "Menus and paused/stopped sessions cannot capture");
        middle = GLFW_RELEASE; input.Update(0.016f);
        input.ConfigureMouseCapture(true, game, Owner::GameViewport);
        cursor = 50;
        middle = GLFW_PRESS; input.Update(0.016f);
        Require(!input.IsMouseCaptured(), "Middle clicks outside the active viewport cannot capture");
        middle = GLFW_RELEASE; input.Update(0.016f);
        cursor = 150; input.SetMouseCaptured(true);
        Require(input.IsMouseCaptured(), "A Game canvas click can request real disabled-cursor capture");
        input.Update(0.016f);
        cursor = 10000; input.Update(0.016f);
        Require(input.IsMouseCaptured() && input.GetMouseDelta().x > 0,
            "Unbounded relative coordinates remain game input instead of releasing capture");
        input.ConfigureMouseCapture(true, game, Owner::GameViewport);
        Require(input.IsMouseCaptured(), "The same viewport retains capture despite virtual coordinates leaving its bounds");
        std::cout << "PASS host/viewport capture scope and unlimited relative mouse input\n";

        keys[GLFW_KEY_LEFT_SHIFT] = keys[GLFW_KEY_F1] = GLFW_PRESS;
        input.Update(0.016f);
        Require(!input.IsMouseCaptured() && input.GetMouseDelta() == glm::vec2(0),
            "Shift+F1 releases capture and suppresses the cursor warp");
        input.Update(0.016f);
        Require(!input.IsMouseCaptured(), "Holding the release shortcut does not recapture");
        keys.clear(); input.Update(0.016f);
        cursor = 150; input.SetMouseCaptured(true);
        input.ConfigureMouseCapture(true, game, Owner::SceneViewport);
        Require(!input.IsMouseCaptured(), "Switching viewport owners releases the old owner's mouse");
        cursor = 150; input.SetMouseCaptured(true);
        input.ConfigureMouseCapture(false);
        Require(!input.IsMouseCaptured(), "Pause/Stop or a focus-taking editor panel releases capture");
        input.ConfigureMouseCapture(true, game, Owner::GameViewport);
        cursor = 150; input.SetMouseCaptured(true);
        keys[GLFW_KEY_ESCAPE] = GLFW_PRESS; input.Update(0.016f);
        Require(!input.IsMouseCaptured() && input.IsActionPressed("MenuBack"),
            "Escape releases the cursor without swallowing the game pause command");
        keys.clear(); input.Update(0.016f);
        std::cout << "PASS explicit release, viewport owner change, Pause/Stop and Escape\n";

        // A captured game can opt in to middle-button actions. Input is
        // sampled before the host evaluates this frame's gameplay gate.
        input.MapMouseButtonAction("AimShot", GLFW_MOUSE_BUTTON_MIDDLE);
        input.SetGameplayUsesMiddleMouse(true);
        cursor = 150; middle = GLFW_PRESS; input.Update(0.016f);
        input.SetGameplayInputEnabled(true);
        Require(input.IsMouseCaptured() && !input.IsGameplayActionPressed("AimShot"),
            "A middle press used to recapture cannot also fire a shot");
        input.Update(0.016f);
        Require(!input.IsGameplayActionPressed("AimShot"), "Holding after recapture cannot fire a delayed shot");
        middle = GLFW_RELEASE; input.Update(0.016f);
        scroll(nullptr, 0, 2.0);
        scroll(nullptr, 0, -0.5);
        middle = GLFW_PRESS; input.Update(0.016f);
        Require(input.IsMouseCaptured() && input.IsGameplayActionPressed("AimShot") &&
            input.GetScrollY() == 1.5f, "Captured game receives both middle press and accumulated wheel delta");
        input.SetGameplayUsesMiddleMouse(false);
        input.Update(0.016f);
        Require(input.IsMouseCaptured() && !input.IsGameplayActionPressed("AimShot") && input.GetScrollY() == 0,
            "A held shot does not release capture when aiming ends and the wheel delta lasts one frame");
        middle = GLFW_RELEASE; input.Update(0.016f);
        middle = GLFW_PRESS; input.Update(0.016f);
        Require(!input.IsMouseCaptured(), "Ordinary gameplay recovers the middle-button release");
        middle = GLFW_RELEASE; input.Update(0.016f);
        input.SetGameplayUsesMiddleMouse(true);
        input.ConfigureMouseCapture(true, game, Owner::SceneViewport);
        cursor = 150; input.SetMouseCaptured(true);
        middle = GLFW_PRESS; input.Update(0.016f);
        Require(!input.IsMouseCaptured(), "An active gameplay binding cannot block Scene viewport release");
        middle = GLFW_RELEASE; input.Update(0.016f);
        input.ConfigureMouseCapture(true, game, Owner::GameViewport);
        cursor = 150; input.SetMouseCaptured(true);
        keys[GLFW_KEY_RIGHT_SHIFT] = keys[GLFW_KEY_F1] = GLFW_PRESS;
        input.Update(0.016f);
        Require(!input.IsMouseCaptured(), "Shift+F1 still releases while gameplay uses the middle button");
        keys.clear(); input.Update(0.016f);
        input.SetGameplayUsesMiddleMouse(false);
        input.UnmapMouseButtonAction("AimShot", GLFW_MOUSE_BUTTON_MIDDLE);
        std::cout << "PASS gameplay middle-button capture, recapture, release and frame wheel delta\n";

        cursor = 150; input.SetMouseCaptured(true);
        input.SetGameplayInputEnabled(true);
        keys[GLFW_KEY_W] = left = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsGameplayActionHeld("MoveForward") && input.IsGameplayActionHeld("pedal0"),
            "Focused gameplay receives held keys and pedal buttons");
        Require(input.IsActionPressed("CameraScan") && input.IsActionHeld("CameraScan") &&
            !input.IsActionHeld("CameraScanGaussian"), "Left click only starts the round scan");
        right = GLFW_PRESS; input.Update(0.016f);
        Require(input.IsGameplayActionPressed("CameraScanGaussian") && input.IsGameplayActionHeld("CameraScanGaussian") &&
            input.IsActionHeld("CameraScan") && !input.IsActionPressed("CameraScan") && input.IsGameplayActionPressed("pedal1"),
            "Right click starts Gaussian scanning independently and preserves the pedal binding");
        left = GLFW_RELEASE; input.Update(0.016f);
        Require(input.IsActionHeld("CameraScanGaussian") && !input.IsActionPressed("CameraScanGaussian") &&
            !input.IsActionHeld("CameraScan"), "Releasing left click leaves a held right scan without a new press");
        right = GLFW_RELEASE; input.Update(0.016f);
        Require(!input.IsActionHeld("CameraScanGaussian"), "Releasing right click stops the Gaussian scan");
        input.SetGameplayInputEnabled(false);
        right = GLFW_PRESS; input.Update(0.016f);
        Require(input.IsActionPressed("CameraScanGaussian") && !input.IsGameplayActionPressed("CameraScanGaussian") &&
            !input.IsGameplayActionHeld("CameraScanGaussian"), "Disabled gameplay blocks Gaussian scan forwarding");
        input.SetGameplayInputEnabled(true);
        left = GLFW_PRESS; input.Update(0.016f);
        std::cout << "PASS independent left and right scan bindings and gameplay gating\n";

        focused = false; input.Update(0.016f);
        Require(!input.IsMouseCaptured() && !input.IsGameplayInputEnabled() &&
            !input.IsActionHeld("MoveForward") && !input.IsActionHeld("pedal0") && !input.IsActionHeld("CameraScan") &&
            !input.IsActionHeld("CameraScanGaussian") && input.GetMouseDelta() == glm::vec2(0),
            "Alt+Tab clears capture, held controls, gameplay forwarding and look delta");
        focused = true; middle = GLFW_PRESS; input.Update(0.016f);
        Require(!input.IsMouseCaptured() && !input.IsActionPressed("CaptureMouse") &&
            !input.IsActionPressed("MoveForward") && !input.IsActionPressed("pedal0") &&
            !input.IsActionPressed("CameraScan") && !input.IsActionPressed("CameraScanGaussian"),
            "Focus return does not turn physically held controls into new presses/capture");
        keys.clear(); middle = left = right = GLFW_RELEASE; input.Update(0.016f);
        keys[GLFW_KEY_APOSTROPHE] = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsActionPressed("CameraScanClear") && !input.IsActionHeld("CameraScan") &&
            !input.IsActionHeld("CameraScanGaussian"),
            "Apostrophe clears the scan without starting one");
        input.Update(0.016f);
        Require(!input.IsActionPressed("CameraScanClear"), "Holding apostrophe does not repeat the clear action");
        keys.clear(); input.Update(0.016f);
        keys[GLFW_KEY_0] = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsActionPressed("ToggleRestrictedPlayerView") && input.IsActionHeld("ZoomOut"),
            "Top-row zero exposes a restricted-view toggle and preserves the zoom binding for other cameras");
        input.Update(0.016f);
        Require(!input.IsActionPressed("ToggleRestrictedPlayerView"), "Holding zero does not repeat the toggle");
        keys.clear(); input.Update(0.016f);
        keys[GLFW_KEY_KP_0] = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsActionPressed("ToggleRestrictedPlayerView"), "Keypad zero also toggles the restricted view");
        keys.clear(); input.Update(0.016f);

        for (int key : {GLFW_KEY_8, GLFW_KEY_KP_8}) {
            keys[key] = GLFW_PRESS;
            input.Update(0.016f);
            Require(input.IsActionPressed("ToggleDayNightCycle") && input.IsActionHeld("ToggleDayNightCycle"),
                "Top-row and keypad eight each expose the day/night cycle toggle");
            for (const char* action : {"Default", "DebugMipmap", "DebugDepth", "DebugDerivatives", "DebugMosaic",
                                      "DebugOverdraw", "DebugOvershading", "ZoomIn", "ZoomOut", "ToggleRestrictedPlayerView"})
                Require(!input.IsActionHeld(action), "Eight must not trigger another numeric debug or camera action");
            input.Update(0.016f);
            Require(input.IsActionHeld("ToggleDayNightCycle") && !input.IsActionPressed("ToggleDayNightCycle"),
                "Holding eight must not repeatedly toggle the day/night cycle");
            keys.clear(); input.Update(0.016f);
            Require(!input.IsActionHeld("ToggleDayNightCycle") && !input.IsActionPressed("ToggleDayNightCycle"),
                "Releasing eight resets the day/night toggle action");
            keys[key] = GLFW_PRESS;
            input.Update(0.016f);
            Require(input.IsActionPressed("ToggleDayNightCycle"), "Repressing eight must toggle the day/night cycle again");
            keys.clear(); input.Update(0.016f);
        }
        std::cout << "PASS top-row/keypad eight day-night binding, press edges and independent numeric controls\n";

        input.SetGameplayInputEnabled(true);
        keys[GLFW_KEY_Y] = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsGameplayActionPressed("CaptureRestrictedViewFrustum") &&
            !input.IsActionPressed("CameraThirdPersonToggle") && !input.IsActionPressed("ToggleRestrictedPlayerView"),
            "Keyboard Y captures the restricted view frustum independently of camera and restricted view toggles");
        input.Update(0.016f);
        Require(input.IsGameplayActionHeld("CaptureRestrictedViewFrustum") &&
            !input.IsGameplayActionPressed("CaptureRestrictedViewFrustum"), "Holding Y does not capture another frustum");
        keys.clear(); input.Update(0.016f);
        Require(!input.IsActionHeld("CaptureRestrictedViewFrustum"), "Releasing Y resets the frustum capture action");
        input.SetGameplayInputEnabled(false);
        keys[GLFW_KEY_Y] = GLFW_PRESS;
        input.Update(0.016f);
        Require(input.IsActionPressed("CaptureRestrictedViewFrustum") &&
            !input.IsGameplayActionPressed("CaptureRestrictedViewFrustum"),
            "Disabled gameplay blocks forwarding a frustum capture on a new Y press");
        keys.clear(); input.Update(0.016f);
        std::cout << "PASS Y frustum capture binding, press edge and gameplay gating\n";

        cursor = 150; input.SetMouseCaptured(true);
        input.Shutdown();
        Require(!input.IsMouseCaptured(), "Shutdown releases cursor confinement");
        std::cout << "PASS focus loss, neutralized controls, focus return and capture teardown\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

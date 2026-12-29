#include "InputSystem.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

namespace engine {
    // =======================================================
    // 【新增】：用于回调函数的全局指针和旧回调存储
    static InputSystem* g_InputSystem = nullptr;
    static GLFWscrollfun s_PrevScrollCallback = nullptr;

    // GLFW 滚轮回调函数
    static void ScrollCallback(GLFWwindow* window, double xoffset, double yoffset) {
        // 1. The scroll wheel event is only sent to ImGui if the mouse is not captured by the game
        if (g_InputSystem && !g_InputSystem->IsMouseCaptured()) {
            if (s_PrevScrollCallback) {
                s_PrevScrollCallback(window, xoffset, yoffset);
            }
        }

        // 2. 将滚轮数据传递给我们的输入系统
        if (g_InputSystem) {
            g_InputSystem->AddScrollY(static_cast<float>(yoffset));
        }
    }
        // =======================================================
    void InputSystem::Init() {
        // ==========================================
  
        g_InputSystem = this;
        // ==========================================
        // MUST initialize GLFW so its joystick subsystem is active before we poll or map!
        if (glfwInit() != GLFW_TRUE) {
            printf("[InputSystem] ERROR: glfwInit() failed!\n");
        }

        // Load extensive community SDL mappings for missing Xbox/Linux controller layouts
        std::ifstream file("gamecontrollerdb.txt");
        if (file.is_open()) {
            std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            if (!content.empty()) {
                if (glfwUpdateGamepadMappings(content.c_str())) {
                    printf("[InputSystem] Successfully updated GLFW gamepad mappings from db.\n");
                }
            }
        } else {
            printf("[InputSystem] WARNING: gamecontrollerdb.txt not found!\n");
        }

        // Enumerate all joysticks for debugging
        //printf("--- Debugging GLFW Joysticks ---\n");
        //for (int i = 0; i <= GLFW_JOYSTICK_LAST; ++i) {
        //    if (glfwJoystickPresent(i)) {
        //        const char* name = glfwGetJoystickName(i);
        //        bool isGamepad = glfwJoystickIsGamepad(i);
        //        const char* guid = glfwGetJoystickGUID(i);
        //        printf("Joystick %d: Name='%s', GUID='%s', IsGamepad=%s\n", 
        //               i, name ? name : "Unknown", guid ? guid : "Unknown", isGamepad ? "TRUE" : "FALSE");
        //        
        //        if (isGamepad) {
        //            const char* gpName = glfwGetGamepadName(i);
        //            printf("  Gamepad Name: '%s'\n", gpName ? gpName : "Unknown");
        //        }
        //    }
        //}
        //printf("--------------------------------\n");

        // Action Mappings


        // --- Movement & Navigation ---
        // Forward/Backward
        MapKeyboardAction("MoveForward", GLFW_KEY_W);
        MapKeyboardAction("MoveForward", GLFW_KEY_UP);
        MapGamepadAxisAction("MoveForward", GLFW_GAMEPAD_AXIS_LEFT_Y, -1.0f);
        
        MapKeyboardAction("MoveBackward", GLFW_KEY_S);
        MapKeyboardAction("MoveBackward", GLFW_KEY_DOWN);
        MapGamepadAxisAction("MoveBackward", GLFW_GAMEPAD_AXIS_LEFT_Y, 1.0f);
      

        // Strafing (Left/Right)
        MapKeyboardAction("StrafeLeft", GLFW_KEY_A);
        MapKeyboardAction("StrafeLeft", GLFW_KEY_LEFT);
        MapGamepadAxisAction("StrafeLeft", GLFW_GAMEPAD_AXIS_LEFT_X, -1.0f);

        MapKeyboardAction("StrafeRight", GLFW_KEY_D);
        MapKeyboardAction("StrafeRight", GLFW_KEY_RIGHT);
        MapGamepadAxisAction("StrafeRight", GLFW_GAMEPAD_AXIS_LEFT_X, 1.0f);
        
        // Vertical Movement (Up/Down)
        MapKeyboardAction("Upward", GLFW_KEY_E);
        MapGamepadButtonAction("Upward", GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER);

        MapKeyboardAction("Downward", GLFW_KEY_Q);
        MapGamepadButtonAction("Downward", GLFW_GAMEPAD_BUTTON_LEFT_BUMPER);

        // Jumping
        MapKeyboardAction("Jump", GLFW_KEY_SPACE);
        MapGamepadButtonAction("Jump", GLFW_GAMEPAD_BUTTON_A);


        // Movement Modifiers (Fast/Slow)
        MapKeyboardAction("Fast", GLFW_KEY_LEFT_SHIFT);
        MapKeyboardAction("Fast", GLFW_KEY_RIGHT_SHIFT);
        MapGamepadAxisAction("Fast", GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER, 1.0f, -0.5f);

        MapKeyboardAction("Slow", GLFW_KEY_LEFT_CONTROL);
        MapKeyboardAction("Slow", GLFW_KEY_RIGHT_CONTROL);
        MapGamepadAxisAction("Slow", GLFW_GAMEPAD_AXIS_LEFT_TRIGGER, 1.0f, -0.5f);
        

        // --- Camera & View ---
#ifndef STEER_PLAYER_ONLY
        MapKeyboardAction("CameraThirdPersonToggle", GLFW_KEY_T);
        MapGamepadButtonAction("CameraThirdPersonToggle", GLFW_GAMEPAD_BUTTON_Y);
        MapMouseButtonAction("CameraScan", GLFW_MOUSE_BUTTON_LEFT);
        MapMouseButtonAction("CameraScanGaussian", GLFW_MOUSE_BUTTON_RIGHT);
        MapKeyboardAction("CameraScanClear", GLFW_KEY_APOSTROPHE);
        MapKeyboardAction("ToggleRestrictedPlayerView", GLFW_KEY_0);
        MapKeyboardAction("ToggleRestrictedPlayerView", GLFW_KEY_KP_0);
        MapKeyboardAction("CaptureRestrictedViewFrustum", GLFW_KEY_Y);
#endif

        MapMouseButtonAction("CaptureMouse", GLFW_MOUSE_BUTTON_MIDDLE);
        MapKeyboardAction("ReleaseMouse", GLFW_KEY_F1);
        MapKeyboardAction("ReleaseMouseModifier", GLFW_KEY_LEFT_SHIFT);
        MapKeyboardAction("ReleaseMouseModifier", GLFW_KEY_RIGHT_SHIFT);
        
        MapMouseButtonAction("pedal0" , GLFW_MOUSE_BUTTON_LEFT);
        MapMouseButtonAction("pedal1" , GLFW_MOUSE_BUTTON_RIGHT);

        // --- Game Systems & Effects ---
        MapKeyboardAction("DEPLOY", GLFW_KEY_R);
        MapKeyboardAction("ToggleDayNightCycle", GLFW_KEY_8);
        MapKeyboardAction("ToggleDayNightCycle", GLFW_KEY_KP_8);
        
        // MapGamepadButtonAction("ToggleParticles", GLFW_GAMEPAD_BUTTON_X);

#ifndef STEER_PLAYER_ONLY
        // --- Debug Toggles ---
        MapKeyboardAction("Default", GLFW_KEY_1); // Default
        MapKeyboardAction("DebugMipmap", GLFW_KEY_2); // Mipmap
        MapKeyboardAction("DebugDepth", GLFW_KEY_3); // Depth
        MapKeyboardAction("DebugDerivatives", GLFW_KEY_4); // Derivatives
        MapKeyboardAction("DebugMosaic", GLFW_KEY_5); // Mosaic Toggle
        MapKeyboardAction("DebugOverdraw", GLFW_KEY_6); // Overdraw
        MapKeyboardAction("DebugOvershading", GLFW_KEY_7); // Overshading
        MapKeyboardAction("PrintCameraPos", GLFW_KEY_P); // Print Camera Position


        // ==========================================
        // FOV 
        MapKeyboardAction("ZoomIn", GLFW_KEY_9);  // 9键：放大 (FOV变小)
        MapKeyboardAction("ZoomOut", GLFW_KEY_0); // 0键：缩小 (FOV变大)
        // ==========================================

        MapKeyboardAction("BloomToggle", GLFW_KEY_B);
        MapKeyboardAction("IBLToggle", GLFW_KEY_I);
        MapKeyboardAction("SSRToggle", GLFW_KEY_O);
        
        MapKeyboardAction("SSAOToggle", GLFW_KEY_P);
        
		MapKeyboardAction("ToggleEngineUi", GLFW_KEY_F1);// F1键：切换引擎UI显示//f1： switch engine UI

#endif
        // --- Application Control ---
        MapKeyboardAction("MenuBack", GLFW_KEY_ESCAPE);
        MapKeyboardAction("Quit", GLFW_KEY_F4);
        MapGamepadButtonAction("Quit", GLFW_GAMEPAD_BUTTON_BACK);
    }

    void InputSystem::Update(float dt) {

        if (!mWindow) return;
        // Poll once at the start of the application input phase. Gameplay
        // then consumes this frame's state instead of the previous frame's.
        glfwPollEvents();
        if (!IsWindowFocused()) {
            SetMouseCaptured(false);
            for (auto& [name, binding] : mActionBindings) {
                binding.isHeld = binding.wasHeld = false;
                binding.value = 0.0f;
            }
            ResetForNewSession();
            mGameplayInputEnabled = false;
            mWindowWasFocused = false;
            return;
        }
        const bool focusRegained = !mWindowWasFocused;
        mWindowWasFocused = true;
        // ==========================================
        // 提取这一帧的滚轮数据，并清零累加器
        mScrollDeltaY = mScrollAccumulatorY;
        mScrollAccumulatorY = 0.0f;
        // ==========================================
        // for update window needs to be set

        // Shift current states to previous
        for (auto& pair : mActionBindings) {
            pair.second.wasHeld = pair.second.isHeld;
            pair.second.isHeld = false;
            pair.second.value = 0.0f;
        }

        UpdateKeyboardStates();
        UpdateGamepadStates();
        UpdateMouseStates();
        if (focusRegained) {
            // Held buttons on return from Alt+Tab are not fresh capture/pedal presses.
            ResetForNewSession();
            return;
        }
        const bool releaseMouse = IsActionPressed("MenuBack") ||
            (IsActionPressed("ReleaseMouse") && IsActionHeld("ReleaseMouseModifier"));
        if (releaseMouse && IsMouseCaptured()) {
            SetMouseCaptured(false);
        } else if (IsActionPressed("CaptureMouse")) {
            const bool reserved = mGameplayUsesMiddleMouse && mGameplayInputEnabled &&
                mMouseCaptureOwner != MouseCaptureOwner::SceneViewport;
            if (!IsMouseCaptured()) SetMouseCaptured(true);
            else if (!reserved) SetMouseCaptured(false);
        }
    }

    void InputSystem::ResetForNewSession() {
        for (auto& pair : mActionBindings) {
            pair.second.wasHeld = pair.second.isHeld;
        }
        mMouseDeltaX = 0.0;
        mMouseDeltaY = 0.0;
        mScrollDeltaY = 0.0f;
        mScrollAccumulatorY = 0.0f;
        mGamepadRightX = 0.0;
        mGamepadRightY = 0.0;
        mFirstMouseUpdate = true;
    }

    void InputSystem::Shutdown() {
        SetMouseCaptured(false);
        mGameplayUsesMiddleMouse = false;
        if (g_InputSystem == this) g_InputSystem = nullptr;
        mActionBindings.clear();
    }

    void InputSystem::UpdateKeyboardStates() {
        for (auto& pair : mActionBindings) {
            auto& binding = pair.second;
            
            for (int key : binding.keyboardKeys) {
                if (glfwGetKey(mWindow, key) == GLFW_PRESS) {
                    binding.isHeld = true;
                    binding.value = 1.0f;
                    break;
                }
            }
        }
    }

    void InputSystem::UpdateGamepadStates() {
        mGamepadRightX = 0.0;
        mGamepadRightY = 0.0;
        
        int activeGamepad = -1;
        for (int i = 0; i <= GLFW_JOYSTICK_LAST; ++i) {
            if (glfwJoystickPresent(i) && glfwJoystickIsGamepad(i)) {
                activeGamepad = i;
                break;
            }
        }

        if (activeGamepad != -1) {
            GLFWgamepadstate state;
            if (glfwGetGamepadState(activeGamepad, &state)) {
                for (auto& pair : mActionBindings) {
                    auto& binding = pair.second;

                    // Buttons
                    for (int btn : binding.gamepadButtons) {
                        if (state.buttons[btn] == GLFW_PRESS) {
                            binding.isHeld = true;
                            binding.value = 1.0f;
                        }
                    }

                    // Axes
                    for (const auto& axisInfo : binding.gamepadAxes) {
                        float val = state.axes[axisInfo.axis];
                        
                        // Multiply the axis value with our desired direction (-1.0 or 1.0)
                        float directionalValue = val * axisInfo.direction;
                        
                        if (directionalValue > axisInfo.deadzone) {
                            binding.isHeld = true;
                            // Only replace value if this directional magnitude is higher
                            if (directionalValue > binding.value) {
                                binding.value = directionalValue;
                            }
                        }
                    }
                }
                
                // Camera Free Look Extension
                float rawRx = state.axes[GLFW_GAMEPAD_AXIS_RIGHT_X];
                float rawRy = state.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y];
                if (std::abs(rawRx) > 0.1f) mGamepadRightX = rawRx; 
                if (std::abs(rawRy) > 0.1f) mGamepadRightY = rawRy; 
            
            }
        }
    }


    void InputSystem::SetWindow(GLFWwindow* window) {
        mWindow = window;
        if (mWindow) {
            // 设置新的回调，并接管旧的回调（通常是 ImGui 注册的）
            s_PrevScrollCallback = glfwSetScrollCallback(mWindow, ScrollCallback);
        }
    }

    bool InputSystem::IsActionPressed(const std::string& actionName) const {
        auto it = mActionBindings.find(actionName);
        if (it != mActionBindings.end()) {
            return it->second.isHeld && !it->second.wasHeld;
        }
        return false;
    }

    bool InputSystem::IsActionHeld(const std::string& actionName) const {
        auto it = mActionBindings.find(actionName);
        if (it != mActionBindings.end()) {
            return it->second.isHeld;
        }
        return false;
    }

    float InputSystem::GetActionValue(const std::string& actionName) const {
        auto it = mActionBindings.find(actionName);
        if (it != mActionBindings.end()) {
            return it->second.value;
        }
        return 0.0f;
    }

    void InputSystem::UnmapKeyboardAction(const std::string& actionName, int glfwKeyCode) {
        auto binding = mActionBindings.find(actionName);
        if (binding != mActionBindings.end()) {
            std::erase(binding->second.keyboardKeys, glfwKeyCode);
        }
    }

    void InputSystem::MapKeyboardAction(const std::string& actionName, int glfwKeyCode) {
        mActionBindings[actionName].keyboardKeys.push_back(glfwKeyCode);
    }

    void InputSystem::MapGamepadButtonAction(const std::string& actionName, int glfwGamepadButton) {
        mActionBindings[actionName].gamepadButtons.push_back(glfwGamepadButton);
    }

    void InputSystem::MapGamepadAxisAction(const std::string& actionName, int glfwGamepadAxis, float direction, float deadzone) {
        mActionBindings[actionName].gamepadAxes.push_back({glfwGamepadAxis, direction, deadzone});
    }

    void InputSystem::MapMouseButtonAction(const std::string& actionName, int glfwMouseButton) {
        mActionBindings[actionName].mouseButtons.push_back(glfwMouseButton);
    }

    void InputSystem::UnmapMouseButtonAction(const std::string& actionName, int glfwMouseButton) {
        auto binding = mActionBindings.find(actionName);
        if (binding != mActionBindings.end())
            std::erase(binding->second.mouseButtons, glfwMouseButton);
    }

    void InputSystem::UpdateMouseStates() {
        
        double nx, ny;
        glfwGetCursorPos(mWindow, &nx, &ny);
        
        if (mFirstMouseUpdate) {
            mMouseX = nx; mMouseY = ny;
            mFirstMouseUpdate = false;

        }

        mMouseDeltaX = nx - mMouseX;
        mMouseDeltaY = ny - mMouseY;
        mMouseX = nx;
        mMouseY = ny;

        for (auto& pair : mActionBindings) {
            auto& binding = pair.second;
            for (int btn : binding.mouseButtons) {
                if (glfwGetMouseButton(mWindow, btn) == GLFW_PRESS) {
                    // Recapturing the game viewport must not also fire a
                    // gameplay press when input is enabled later this frame.
                    if (btn == GLFW_MOUSE_BUTTON_MIDDLE && mGameplayUsesMiddleMouse &&
                        pair.first != "CaptureMouse" && !IsMouseCaptured() && !binding.isHeld)
                        binding.wasHeld = true;
                    binding.isHeld = true;
                    binding.value = 1.0f;
                    break;
                }
            }
        }



    }

    void InputSystem::SetMouseCaptured(bool captured) {
        if (!mWindow) return;
        if (captured && (!mMouseCaptureAllowed || !IsWindowFocused() ||
            (mMouseCaptureRegion && !IsCursorInside(*mMouseCaptureRegion)))) return;
        if (captured == IsMouseCaptured()) return;
        glfwSetInputMode(mWindow, GLFW_CURSOR, captured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
        // Cursor mode changes can reposition the cursor. Do not turn that warp
        // into a camera rotation, including in the current input snapshot.
        mFirstMouseUpdate = true;
        mMouseDeltaX = 0.0;
        mMouseDeltaY = 0.0;
    }

    void InputSystem::ConfigureMouseCapture(bool allowed, std::optional<MouseCaptureRegion> region,
        MouseCaptureOwner owner) {
        if (!allowed || owner != mMouseCaptureOwner) SetMouseCaptured(false);
        mMouseCaptureAllowed = allowed;
        mMouseCaptureRegion = region;
        mMouseCaptureOwner = owner;
    }

    bool InputSystem::IsWindowFocused() const {
#ifdef _WIN32
        // GLFW checks the active window of this thread. Two processes can
        // both pass that test during launch, but only one owns real input.
        if (GetForegroundWindow()!=GetActiveWindow()) return false;
#endif
        return mWindow && glfwGetWindowAttrib(mWindow, GLFW_FOCUSED) == GLFW_TRUE;
    }

    bool InputSystem::IsCursorInside(const MouseCaptureRegion& region) const {
        if (!mWindow || !(region.width > 0.0f) || !(region.height > 0.0f)) return false;
        double x, y;
        glfwGetCursorPos(mWindow, &x, &y);
        return x >= region.x && x < region.x + region.width &&
            y >= region.y && y < region.y + region.height;
    }

    bool InputSystem::IsMouseCaptured() const {
        if (!mWindow) return false;
        return glfwGetInputMode(mWindow, GLFW_CURSOR) == GLFW_CURSOR_DISABLED;
    }

} // namespace engine

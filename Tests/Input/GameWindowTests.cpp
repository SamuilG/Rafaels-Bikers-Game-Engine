#include "Runtime/Window/GameWindow.hpp"

#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void CheckSize(GLFWwindow* window, int width, int height) {
    const auto actual = engine::game_window::Query(window);
    Require(actual.width == width && actual.height == height && !actual.fullscreen,
        "Native window content size must match the requested windowed resolution");
    Require(glfwGetWindowAttrib(window, GLFW_VISIBLE) == GLFW_FALSE, "Test window must stay hidden");
}
}

int main() {
    namespace display = engine::game_window;
    if (glfwInit() != GLFW_TRUE) {
        std::cerr << "GLFW initialization failed\n";
        return 1;
    }
    struct Terminate { ~Terminate() { glfwTerminate(); } } terminate;
    try {
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        std::unique_ptr<GLFWwindow, decltype(&glfwDestroyWindow)> window(
            glfwCreateWindow(640, 360, "Game resolution hidden window test", nullptr, nullptr), glfwDestroyWindow);
        Require(window != nullptr, "A hidden native GLFW window must be created");
        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        Require(monitor != nullptr, "A monitor is required for native window tests");
        int workX = 0, workY = 0, workWidth = 0, workHeight = 0;
        glfwGetMonitorWorkarea(monitor, &workX, &workY, &workWidth, &workHeight);
        glfwSetWindowPos(window.get(), workX + 40, workY + 60);
        CheckSize(window.get(), 640, 360);

        const auto empty = display::Query(nullptr);
        Require(empty.width == 0 && empty.height == 0 && !empty.fullscreen, "Null query must have no usable size");
        Require(!display::Apply(nullptr, {800, 450, false}), "Null window must reject display changes");
        for (const display::WindowDisplaySettings invalid : {
            display::WindowDisplaySettings{0, 0, false}, {-1, 720, false}, {639, 360, false},
            {1280, 359, false}, {7681, 1080, false}, {1280, 4321, false}}) {
            Require(!display::Apply(window.get(), invalid), "Invalid resolutions must be rejected before native mutation");
            CheckSize(window.get(), 640, 360);
        }
        std::cout << "PASS invalid and automatic standalone dimensions do not change the native window\n";

        int originalX = 0, originalY = 0;
        glfwGetWindowPos(window.get(), &originalX, &originalY);
        Require(display::Apply(window.get(), {800, 450, false}), "Native resize to 800x450 must succeed");
        CheckSize(window.get(), 800, 450);
        int x = 0, y = 0;
        glfwGetWindowPos(window.get(), &x, &y);
        if (workWidth >= 1000 && workHeight >= 600)
            Require(x == originalX && y == originalY, "A resize that fits must preserve placement");
        Require(display::Apply(window.get(), {1280, 720, false}), "Native resize to 1280x720 must succeed");
        CheckSize(window.get(), 1280, 720);
        Require(display::Apply(window.get(), {640, 360, false}), "Native resize back to 640x360 must succeed");
        CheckSize(window.get(), 640, 360);
        Require(display::Apply(window.get(), {640, 360, false}), "Repeated settings must be idempotent");
        std::cout << "PASS real GLFW hidden-window resizing, placement and repeated application\n";

        glfwWindowHint(-123, 0); // Introduce an unrelated old GLFW error.
        Require(display::Apply(window.get(), {800, 450, false}), "An old GLFW error must not reject a new valid request");
        CheckSize(window.get(), 800, 450);
        Require(display::detail::FullscreenRefreshRate(monitor, 641, 361) == 0,
            "Unsupported fullscreen dimensions must be rejected without switching video mode");
        Require(!display::Apply(window.get(), {641, 361, true}),
            "Unsupported fullscreen requests must fail instead of silently choosing another mode");
        CheckSize(window.get(), 800, 450);
        glfwSetWindowSizeLimits(window.get(), 640, 360, 700, 400);
        Require(!display::Apply(window.get(), {1280, 720, false}),
            "A platform-constrained size must not be reported as successful");
        glfwSetWindowSizeLimits(window.get(), GLFW_DONT_CARE, GLFW_DONT_CARE, GLFW_DONT_CARE, GLFW_DONT_CARE);
        glfwSetWindowPos(window.get(), workX + workWidth + 10000, workY + workHeight + 10000);
        Require(display::Apply(window.get(), {640, 360, false}), "Offscreen window must be recovered during resize");
        glfwGetWindowPos(window.get(), &x, &y);
        Require(x >= workX && x < workX + workWidth && y >= workY && y < workY + workHeight,
            "Offscreen window must return to the monitor workarea");
        CheckSize(window.get(), 640, 360);
        std::cout << "PASS old error isolation, fullscreen mode validation and offscreen recovery\n";

        int monitorCount = 0;
        GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);
        for (int i = 0; i < monitorCount; ++i) {
            glfwGetMonitorWorkarea(monitors[i], &workX, &workY, &workWidth, &workHeight);
            if (workWidth < 800 || workHeight < 550) continue;
            glfwSetWindowPos(window.get(), workX + (workWidth - 640) / 2, workY + (workHeight - 360) / 2);
            Require(display::detail::ActiveMonitor(window.get()) == monitors[i], "Monitor selection must follow window overlap");
            Require(display::Apply(window.get(), {700, 400, false}), "Resize on the window's monitor must succeed");
            CheckSize(window.get(), 700, 400);
            Require(display::detail::ActiveMonitor(window.get()) == monitors[i], "Resizing must not move the window to the primary monitor");
        }
        std::cout << "PASS active monitor selection on " << monitorCount << " connected monitor(s)\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

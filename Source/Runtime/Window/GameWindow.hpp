#pragma once

#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>

#include "../UserState/GameResolution.hpp"

namespace engine::game_window {

struct WindowDisplaySettings {
    int width = 0;
    int height = 0;
    bool fullscreen = false;
};

inline WindowDisplaySettings Query(GLFWwindow* window) {
    WindowDisplaySettings settings;
    if (window) {
        glfwGetWindowSize(window, &settings.width, &settings.height);
        settings.fullscreen = glfwGetWindowMonitor(window) != nullptr;
    }
    return settings;
}

namespace detail {

// Keep display changes on the monitor the user is using, including windows
// spanning multiple monitors. A detached/offscreen window falls back to primary.
inline GLFWmonitor* ActiveMonitor(GLFWwindow* window) {
    if (GLFWmonitor* monitor = glfwGetWindowMonitor(window)) return monitor;
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    if (!monitors || count <= 0) return nullptr;
    int x = 0, y = 0, width = 0, height = 0;
    glfwGetWindowPos(window, &x, &y);
    glfwGetWindowSize(window, &width, &height);
    GLFWmonitor* best = glfwGetPrimaryMonitor();
    std::int64_t greatestOverlap = 0;
    for (int i = 0; i < count; ++i) {
        int mx = 0, my = 0;
        glfwGetMonitorPos(monitors[i], &mx, &my);
        const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
        if (!mode) continue;
        const auto overlapWidth = std::max<std::int64_t>(0,
            std::min<std::int64_t>(std::int64_t(x) + width, std::int64_t(mx) + mode->width) - std::max(x, mx));
        const auto overlapHeight = std::max<std::int64_t>(0,
            std::min<std::int64_t>(std::int64_t(y) + height, std::int64_t(my) + mode->height) - std::max(y, my));
        if (const auto overlap = overlapWidth * overlapHeight; overlap > greatestOverlap) {
            greatestOverlap = overlap;
            best = monitors[i];
        }
    }
    return best ? best : monitors[0];
}

inline int FullscreenRefreshRate(GLFWmonitor* monitor, int width, int height) {
    const GLFWvidmode* current = glfwGetVideoMode(monitor);
    if (!current) return 0;
    int count = 0;
    const GLFWvidmode* modes = glfwGetVideoModes(monitor, &count);
    int result = 0;
    int smallestDifference = std::numeric_limits<int>::max();
    for (int i = 0; modes && i < count; ++i) {
        if (modes[i].width != width || modes[i].height != height) continue;
        const int difference = std::abs(modes[i].refreshRate - current->refreshRate);
        if (difference < smallestDifference) {
            smallestDifference = difference;
            result = modes[i].refreshRate;
        }
    }
    return result;
}

} // namespace detail

// GLFW window and monitor APIs must be called on the application's main thread.
// Sizes are window content dimensions, not framebuffer pixels on high-DPI displays.
inline bool Apply(GLFWwindow* window, const WindowDisplaySettings& settings) {
    const GameResolution resolution{settings.width, settings.height};
    if (!window || !resolution.IsValid() || resolution.IsAutomatic()) return false;

    // Do not mistake an older unrelated GLFW error for a failed display change.
    glfwGetError(nullptr);
    GLFWmonitor* monitor = detail::ActiveMonitor(window);
    if (!monitor) return false;
    const auto previous = Query(window);
    if (glfwGetError(nullptr) != GLFW_NO_ERROR) return false;
    if (previous.width == settings.width && previous.height == settings.height &&
        previous.fullscreen == settings.fullscreen) return true;

    if (settings.fullscreen) {
        // GLFW otherwise chooses a nearby mode silently. Reject unsupported
        // resolutions before changing the user's display instead of reporting
        // success for dimensions the monitor cannot display.
        const int refreshRate = detail::FullscreenRefreshRate(monitor, settings.width, settings.height);
        if (refreshRate == 0 || glfwGetError(nullptr) != GLFW_NO_ERROR) return false;
        glfwSetWindowMonitor(window, monitor, 0, 0, settings.width, settings.height, refreshRate);
    } else {
        if (glfwGetWindowAttrib(window, GLFW_MAXIMIZED)) glfwRestoreWindow(window);
        int x = 0, y = 0, workX = 0, workY = 0, workWidth = 0, workHeight = 0;
        int left = 0, top = 0, right = 0, bottom = 0;
        glfwGetWindowPos(window, &x, &y);
        glfwGetMonitorWorkarea(monitor, &workX, &workY, &workWidth, &workHeight);
        glfwGetWindowFrameSize(window, &left, &top, &right, &bottom);
        if (workWidth <= 0 || workHeight <= 0 || glfwGetError(nullptr) != GLFW_NO_ERROR) return false;
        const int outerWidth = settings.width + left + right;
        const int outerHeight = settings.height + top + bottom;
        const bool fits = x - left >= workX && y - top >= workY &&
            std::int64_t(x) + settings.width + right <= std::int64_t(workX) + workWidth &&
            std::int64_t(y) + settings.height + bottom <= std::int64_t(workY) + workHeight;
        if (previous.fullscreen || !fits) {
            x = workX + std::max(0, (workWidth - outerWidth) / 2) + left;
            y = workY + std::max(0, (workHeight - outerHeight) / 2) + top;
        }
        if (previous.fullscreen) {
            glfwSetWindowMonitor(window, nullptr, x, y, settings.width, settings.height, GLFW_DONT_CARE);
        } else {
            // Resizing a window does not require a monitor transition and should
            // preserve its placement whenever the requested size remains visible.
            glfwSetWindowSize(window, settings.width, settings.height);
            if (!fits) glfwSetWindowPos(window, x, y);
        }
    }

    if (glfwGetError(nullptr) != GLFW_NO_ERROR) return false;
    const auto actual = Query(window);
    return glfwGetError(nullptr) == GLFW_NO_ERROR && actual.width == settings.width &&
        actual.height == settings.height && actual.fullscreen == settings.fullscreen;
}

} // namespace engine::game_window

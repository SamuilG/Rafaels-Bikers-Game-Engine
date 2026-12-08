#pragma once

#include "../UserState/EditorState.hpp"
#include "../Renderer/RenderUtilities/ViewMode.hpp"
#include <imgui.h>
#include <glm/ext/matrix_clip_space.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace engine::editor_viewport {

inline glm::uvec2 CanvasPixelSize(const ImVec2& logicalSize, const ImVec2& framebufferScale) {
    const auto pixels = [](float logical, float scale) -> uint32_t {
        if (!std::isfinite(logical) || !std::isfinite(scale) || logical <= 0.0f || scale <= 0.0f) return 0;
        return static_cast<uint32_t>(std::min(std::round(double(logical) * scale),
            double(std::numeric_limits<uint32_t>::max())));
    };
    const glm::uvec2 extent(pixels(logicalSize.x, framebufferScale.x), pixels(logicalSize.y, framebufferScale.y));
    return extent.x && extent.y ? extent : glm::uvec2{};
}

inline glm::mat4 CanvasProjection(const CameraState& camera, glm::uvec2 pixelExtent) {
    // The canvas determines projection even when the rendering target uses a bucketed extent.
    return glm::perspectiveRH_ZO(glm::radians(camera.cameraFov), float(pixelExtent.x) / float(pixelExtent.y),
        camera.nearPlane, camera.farPlane);
}

inline glm::vec2 CanvasNdc(const ImVec2& local, const ImVec2& logicalSize) {
    return {2.0f * local.x / logicalSize.x - 1.0f, 1.0f - 2.0f * local.y / logicalSize.y};
}

inline glm::vec3 CanvasRayDirection(glm::vec2 ndc, const glm::mat4& projection, const glm::mat4& camera2world) {
    const glm::vec4 eye = glm::inverse(projection) * glm::vec4(ndc, 1.0f, 1.0f);
    return glm::normalize(glm::mat3(camera2world) * glm::vec3(eye));
}

// Scene and Game share one render target. Selecting a Scene diagnostic must
// also select its tab, otherwise the Game route deliberately forces Default.
inline void SelectSceneViewMode(EditorState& editor, int mode) {
    editor.renderMode = std::clamp(mode, int(view_mode::Default), int(view_mode::Count) - 1);
    editor.focusGameViewport = false;
    editor.focusSceneViewport = true;
}

inline bool RenderGameViewport(const EditorState& editor) {
    if (!editor.showEngineUi) return true;
    if (editor.isSceneViewportVisible) return false;
    if (editor.isGameViewportVisible) return true;
    return editor.lastRenderedGameViewport;
}

inline bool UpdateRenderViewport(EditorState& editor) {
    const bool game = RenderGameViewport(editor);
    editor.lastRenderedGameViewport = game;
    return game;
}

inline bool FreeCameraPreview(const EditorState& editor, bool playing, CameraMode mode) {
    return editor.showEngineUi && !playing && mode == CameraMode::Free;
}

inline bool FreeCameraPreviewAcceptsInput(const EditorState& editor, bool playing,
    CameraMode mode, bool pointerInside, bool mouseCaptured) {
    return FreeCameraPreview(editor, playing, mode) && editor.isGameViewportVisible &&
        editor.isGameViewportFocused && !editor.inputCapturesKeyboard && (pointerInside || mouseCaptured);
}

inline int ActiveRenderMode(const EditorState& editor, bool renderingGame) {
    return editor.showEngineUi && !renderingGame
        ? std::clamp(editor.renderMode, int(view_mode::Default), int(view_mode::Count) - 1)
        : view_mode::Default;
}

inline bool PortalsEnabled(const EditorState& editor, bool renderingGame, bool configured) {
    // A hidden Scene diagnostic cannot remove portal surfaces/passes from Game.
    return configured && ActiveRenderMode(editor, renderingGame) == view_mode::Default;
}

} // namespace engine::editor_viewport

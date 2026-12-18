#pragma once

#include "CameraController.hpp"
#include "EditorGizmoSettings.hpp"
#include "RayQuerySettings.hpp"
#include "GameResolution.hpp"

namespace engine {
struct EditorState {
    RayQueryView rayQueryView = RayQueryView::Off;
    std::uint32_t ddgiResetSequence{};
    std::uint32_t skyboxReloadSequence{};
    CameraController sceneCamera;
    EditorGizmoSettings gizmos;
    int renderMode = 0; // Stable IDs are defined in Renderer/RenderUtilities/ViewMode.hpp.
    bool editorViewportBackdrop = true; // Neutral editor background; disable to preview scene sky.
    bool editorViewportSkybox = false;  // Render the scene skybox in the editor viewport.
    bool editorViewportGrid = true;     // Depth-tested reference grid on the XZ plane.
    bool showPlayerCameraIcon = true;
    bool showPlayerCameraFrustum = true;
    bool playerCameraFrustumUseFarClip = false;
    float playerCameraFrustumPreviewDistance = 5.0f; // Editor guide only; never changes the game lens.
    bool showEngineUi = false;//engine UI toggle with key F1
    bool showRenderSettings = true;
    bool showContentBrowser = true;
    bool showSceneHierarchy = true;
    bool showEntityInspector = true;
    bool showConsole = true;
    bool showLightPanel = false;
    bool showCameraPanel = false;
    bool showDebugPanel = false;
    bool showFrameGraph = false;
    bool freezeFrameGraph = false;
    bool showAudioPanel = false;
    bool showParticlePanel = false;
    bool showRuntimeUiDebugPanel = false;
    bool showGameUiEditor = false;
    // Published after the ImGui frame and consumed by the next simulation
    // phase. This keeps editor text entry from reaching gameplay controls.
    bool inputCapturesKeyboard = false;
    bool inputCapturesMouse = false;
    bool debugSelectionBounds = false;
    bool debugCollisionShapes = true;
    int activeParticleIndex = -1;
    bool isSceneViewportHovered = false;
    bool isSceneViewportFocused = false;
    bool isSceneViewportVisible = false;
    bool isGameViewportHovered = false;
    bool isGameViewportFocused = false;
    bool isGameViewportVisible = false;
    bool lastRenderedGameViewport = false; // Keep the camera route while an inspection tab hides both viewports.
    GameResolution gameResolution; // Zero dimensions follow the Game panel's framebuffer size.
    bool focusGameViewport = false;
    bool focusSceneViewport = false;
};
}

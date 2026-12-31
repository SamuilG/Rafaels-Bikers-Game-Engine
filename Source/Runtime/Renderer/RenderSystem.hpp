#pragma once
#include "FrameGraphCapture.hpp"

#if !defined(GLM_ENABLE_EXPERIMENTAL)
#   define GLM_ENABLE_EXPERIMENTAL   
#endif

#if !defined(GLM_FORCE_RADIANS)
#   define GLM_FORCE_RADIANS
#endif

#include "../Core/System.h"
#include "../Core/EditorPlayController.hpp"
#include "RenderUtilities/CheckpointWave.hpp"
#include "RenderUtilities/DeferredRendering.hpp"
#include "RenderUtilities/RestrictedPlayerDepth.hpp"
#include "RenderUtilities/ScanPointCloudDraw.hpp"
#include "RenderUtilities/SceneScanCapture.hpp"
#include "RenderUtilities/SceneScanSmoothing.hpp"
#include "RenderUtilities/ScreenSpaceGi.hpp"
#include "RenderUtilities/RtgiTrace.hpp"
#include "RenderUtilities/RayQueryScene.hpp"
#include "RenderUtilities/RayReflections.hpp"
#include "RenderUtilities/PathTracer.hpp"
#include "RenderUtilities/DdgiRenderer.hpp"
#include "RenderUtilities/SkyEnvironment.hpp"
#include "RenderUtilities/AtmosphereLighting.hpp"
#include "RenderUtilities/SsrDepthHierarchy.hpp"
#include "RenderUtilities/DlssPass.hpp"
#include "RenderUtilities/SceneComposition.hpp"
#include "RenderUtilities/Bloom.hpp"
#include "RenderUtilities/EyeAdaptationMeter.hpp"
#include "RenderUtilities/EyeExposureController.hpp"
#include "RenderUtilities/FullscreenEffectPipeline.hpp"
#include "RenderUtilities/VolumetricLighting.hpp"
#include "RenderUtilities/Transparency.hpp"
#include "FrameGraphProfiling.hpp"
#include <utility>

#include <volk/volk.h>

#include <print>
#include <chrono>
#include <limits>
#include <iterator>
#include <vector>
#include <stdexcept>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <chrono>
#include <functional>
#include <string_view>
#include <array>
#define GLFW_INCLUDE_NONE

#include <GLFW/glfw3.h>


#include <glm/glm.hpp>
#include <glm/gtx/transform.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "../Rhi/angle.hpp"
using namespace labut2::literals;

#include "../Rhi/load.hpp"
#include "../Rhi/error.hpp"
#include "../Rhi/synch.hpp"
#include "../Rhi/vkimage.hpp"
#include "../Rhi/commands.hpp"
#include "../Rhi/textures.hpp"
#include "../Rhi/TexturePacking.hpp"
#include "../Rhi/vkbuffer.hpp"
#include "../Rhi/vkobject.hpp"
#include "../Rhi/to_string.hpp"
#include "../Rhi/descriptors.hpp"
#include "../Rhi/vulkan_window.hpp"
#include "../Rhi/GpuFrameTimer.hpp"
#include "../Scene/model_loader/stb_image.h"


#include "../Particle/ParticleSystem.hpp"

namespace lut = labut2;

#include "RenderUtilities/camera.hpp"
#include "RenderUtilities/setup.hpp"
#include "RenderUtilities/light.hpp"
#include "RenderUtilities/rendering.hpp"
#include "RenderUtilities/DirectionalShadowCulling.hpp"
#include "RenderUtilities/RenderWorker.hpp"
#include <cstdlib>
#include "RenderUtilities/RigidDrawStream.hpp"
#include "RenderUtilities/GpuStaticDraw.hpp"
#include "RenderUtilities/SunGpuDraw.hpp"
#include "RenderUtilities/DirectionalShadowReceivers.hpp"
#include "RenderUtilities/MaterialTable.hpp"
#include "RenderUtilities/MaterialUniform.hpp"
#include "RenderUtilities/PortalGroundSlabs.hpp"
#include "RenderUtilities/ViewMode.hpp"

#include "../Input/InputSystem.hpp"
#include "../Window/GameWindow.hpp"


// ================= UI System =================
#include "../UI/ui.hpp"
#include "../UI/EngineUi.hpp"
#include "../UI/NumericFields.hpp"
#include "../UI/EditorTheme.hpp"
#include "../UI/SceneViewport.hpp"
#include "../UI/EditorViewportRouting.hpp"
#include "../Project/EditorProjectActions.hpp"
#include <imgui.h>
#include <backends/imgui_impl_vulkan.h>
#include "../../ThirdParty/imgui/ImGuizmo/ImGuizmo.h"
#include "../Physics/PhysicsSystem.hpp"
#include "../Scene/SceneRenderSource.hpp"
#include "../Scene/EditorSceneAdapter.hpp"
#include "../Scene/SceneHierarchy.hpp"
#include "../Scene/SceneRenderer.hpp"
#include "../UserState/StateViews.hpp"
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtc/quaternion.hpp>
#include <filesystem>
#include <cstdio>
#include <algorithm>
#include <flecs.h>
#include "../UI/RenderSystemUiEditor.hpp"
#include "../UI/VisualUIEditor/RuntimeUiController.hpp"
// ================= debug =================
#include "../Debug/DebugRenderer.hpp"
#include "../UI/GameHudBindings.hpp"
#include "../Debug/PhysicsDebugDraw.hpp"
#include "../Animation/AnimationSystem.hpp"
#include <unordered_map>
#include "ModelAssetSlots.hpp"
#include "../Scene/ModelAsset.hpp"
#include "../Scene/HlodCache.hpp"
#include "RenderUtilities/frustum.hpp"
#include "../UI/CameraGizmoGeometry.hpp"
namespace glsl {
    struct MosaicUniform {
        int   mosaicOn;
        float pad[3];
    };
}

namespace engine {

    class AudioSystem;

    class RenderSystem final : public System
    {
        friend struct RayQueryTestAccess;
 
    public:
        using InitProgressCallback = std::function<void(float, std::string_view)>;

		//==============camera follow =======================
		// name of the entity to follow in the scene
		//TODO 把这个做到ui里面，允许用户输入想要跟随的实体名字，或者在场景视口直接点击选中一个实体进行跟随



        explicit RenderSystem(bool& appRunning, SceneManager* sceneManager = nullptr)
            : mAppRunning(appRunning), mSceneManager(sceneManager),
              mEditorScene(sceneManager) {
            mSceneRenderer.SetSource(sceneManager);
        }

        void SetInitProgressCallback(InitProgressCallback callback) {
            mInitProgressCallback = std::move(callback);
        }

    private:
        bool& mAppRunning;
        SceneManager* mSceneManager;
        SceneRenderer mSceneRenderer;
        std::vector<RenderBatch> mVisibleBatches, mShadowBatches;
        MainShadowCasters mMainShadowCasters;
        engine::AnimationSystem* mAnimationSystem = nullptr;
        engine::AudioSystem* mAudioSystem = nullptr;
        InitProgressCallback mInitProgressCallback;

        lut::VulkanWindow  mWindow;
        lut::Allocator     mAllocator;

        void ReportInitProgress(float progress, std::string_view stage)
        {
            if (!mInitProgressCallback) {
                return;
            }

            if (mWindow.window) {
                glfwPollEvents();
            }

            mInitProgressCallback(progress, stage);
        }

    public:



        GLFWwindow* GetGLFWWindow() const {
            if (mWindow.window) return mWindow.window;
            return nullptr;
        }
       
        void ShowMainWindow() const {
            if (!mWindow.window) {
                return;
            }

            glfwShowWindow(mWindow.window);
            glfwFocusWindow(mWindow.window);
        }

        bool UsesEmbeddedGameWindow() const { return mEditorPlayController != nullptr; }

        RuntimeDisplaySettings GetDisplaySettings() const {
            RuntimeDisplaySettings settings{};
            if (UsesEmbeddedGameWindow() && mState) {
                const auto resolution = mState->editor.gameResolution;
                const auto pixels = EngineUi::GetGameViewportPixelExtent();
                settings.width = resolution.IsAutomatic() ? (pixels.width ? int(pixels.width) : 1280) : resolution.width;
                settings.height = resolution.IsAutomatic() ? (pixels.height ? int(pixels.height) : 720) : resolution.height;
                return settings;
            }
            if (!mWindow.window) {
                return settings;
            }

            const auto actual = game_window::Query(mWindow.window);
            settings.width = actual.width;
            settings.height = actual.height;
            settings.fullscreen = actual.fullscreen;
            return settings;
        }

        bool ApplyDisplaySettings(const RuntimeDisplaySettings& settings) {
            const GameResolution resolution{settings.width, settings.height};
            if (!resolution.IsValid() || resolution.IsAutomatic()) return false;
            // Embedded settings resize the render target, never the editor's OS window.
            if (UsesEmbeddedGameWindow()) {
                if (!mState || settings.fullscreen) return false;
                mState->editor.gameResolution = resolution;
                return true;
            }
            const bool applied = game_window::Apply(mWindow.window,
                {settings.width, settings.height, settings.fullscreen});
            // Even a rejected request may have been constrained by the OS to
            // a different extent. Rebuild for the actual window in either case.
            if (mWindow.window) mRecreateSwapchain = true;
            return applied;
        }

        // Configure once before Init; each executable chooses its UI capabilities.
        void ConfigureHost(bool editorAvailable, bool showEditorInitially, bool runtimeUiEnabled) {
            mEditorAvailable = editorAvailable;
            mShowEditorInitially = editorAvailable && showEditorInitially;
            mRuntimeUiEnabled = runtimeUiEnabled;
            mGameContentUiEnabled = runtimeUiEnabled;
            if (mState) mState->editor.showEngineUi = mShowEditorInitially;
        }

        void SetSkyboxPath(const std::filesystem::path& path) { mSkyboxPath = path; }
        void EnableSceneScanner() { mSceneScannerEnabled = true; }
        void EnableDayNightCycleShortcut() { mDayNightCycleShortcutEnabled = true; }
        void EnableRestrictedPlayerView(std::string headlightPath = {}, std::string playerPath = {}) {
            mRestrictedPlayerViewAvailable = true;
            mRestrictedHeadlightPath = std::move(headlightPath);
            mRestrictedPlayerPath = std::move(playerPath);
        }

        using GameHudDraw = std::function<void(const HudData&, const ImVec2&, const ImVec2&)>;
        void SetGameHudCallbacks(GameHudDraw draw, std::function<void()> reset) {
            mGameHudDraw = std::move(draw);
            mGameHudReset = std::move(reset);
        }

        void SetEditorProjectActions(EditorProjectActions actions) {
            mEditorProjectActions = std::move(actions);
        }
        EditorProjectActions& ProjectActions() { return mEditorProjectActions; }

        // Mutable state belongs to a world. Immutable GPU model assets stay
        // device-owned and are shared through entity/world leases during Play.
        struct SceneTransientResources {
            std::vector<std::shared_ptr<const ModelAsset>> worldAssets;
            std::vector<std::unique_ptr<ParticleSystem>> particles = {};
            std::function<void(DebugRenderer&)> debugDraw = {};
            std::function<bool(size_t)> triggerQuery = {};
            std::function<void(size_t)> groupRemoved = {};
            std::function<bool(size_t)> ownershipQuery = {};
            uint32_t runtimeMaterial = 0;
            bool portalEnabled = false;
            bool portal2Enabled = false;
            bool portalsLinked = false;
            glm::mat4 portalTransform = glm::mat4(1.0f);
            glm::mat4 portal2Transform = glm::mat4(1.0f);
            glm::vec3 portalPosition = glm::vec3(0.0f);
            glm::vec3 portalTarget = glm::vec3(0.0f);
            glm::vec3 portalUp = glm::vec3(0.0f, 1.0f, 0.0f);
            float portalFov = 75.0f;
            glm::vec3 portal2Position = glm::vec3(0.0f);
            glm::vec3 portal2Target = glm::vec3(0.0f);
            glm::vec3 portal2Up = glm::vec3(0.0f, 1.0f, 0.0f);
            float portal2Fov = 75.0f;
            flecs::entity_t selection = 0;

        };

        const CpuFrameTimings& LastFrameTimings() const { return mFrameTimings; }
        bool HasPresentedFrame() const { return mPresentedFrame; }
        const FrameGraph& GetFrameGraph() const { return mFrameGraph; }
        void SetFrameGraphProfiling(bool enabled) { mForceFrameGraphCapture = enabled; }
        void PreviewPortalShards(flecs::entity_t entity, bool loop) {
            mPortalShardPreview = {entity, 0.0f, loop, {++mPortalShardPreviewSequence}};
            editor_viewport::SelectSceneViewMode(mState->editor, view_mode::Default);
        }
        void StopPortalShardPreview() { mPortalShardPreview = {}; }
        void CaptureCheckpointReplica(flecs::entity bike, std::uint32_t bodyId, const glm::vec3& position, float yaw,
            const glm::vec3& ground, const glm::vec3& normal) {
            if (!mSceneManager) return;
            mCheckpointReplica = mSceneManager->CaptureCheckpointReplica(bike, bodyId, position, yaw);
            mCheckpointReplica.groundOffset = ground - mCheckpointReplica.origin;
            mCheckpointReplica.groundNormal = normal;
            mCheckpointBodyId = bodyId;
            mCheckpointGround.scene = nullptr;
            mCheckpointReplica.waveSeed = ++mCheckpointWaveSequence;
            mCheckpointSurfaceDirty = false;
            mCheckpointReplicaStartedAt = mState->effects.portalEffectTime;
            ResetTemporalHistory();
        }
        void ClearCheckpointReplica() {
            if (mCheckpointReplica.rigid.empty() && mCheckpointReplica.skinned.empty()) return;
            mCheckpointReplica = {};
            mCheckpointSurfaceDirty = false;
        }
        void ResetPerformanceHistory(bool resetTemporal = true) {
            if (mState) mState->renderStats.performance.Reset();
            JoinSlotJob();
            mGpuTimer.DiscardPending();
            mPassTimer.DiscardPending();
            for (auto& snapshot : mPassGraphs) snapshot.reset();
            if (mFrameGraph.timingState == FrameGraph::TimingState::Pending) mFrameGraph.timingState = FrameGraph::TimingState::Unavailable;
            if (resetTemporal) ResetTemporalHistory();
        }
        void ResetTemporalHistory() {
            mTemporalAa.ResetHistory();
            mRayReflections.ResetHistory();
            mPathTracer.ResetHistory();
            for (auto& temporal : mPortalTemporal) temporal.ResetHistory();
            mBloom.ResetHistory();
        }
        void ConfigureAntiAliasing(bool& sceneResourcesIdle) {
            const uint32_t count = SelectMsaaSamples(RequestedSceneSamples(mState->render), mMsaaSupport.sampleCounts);
            mState->capabilities.activeMsaaSamples = count;
            const bool resized = mAaExtent.width != mSceneExtent.width || mAaExtent.height != mSceneExtent.height;
            const bool samplesChanged = uint32_t(mMsaa.samples) != count;
            const bool allocateTemporal = (mState->render.taaEnabled || UsesScreenSpaceGi(mState->render) || UsesRtgi(mState->render) || mState->capabilities.dlssActive) && !mTemporalAllocated;
            if (!resized && !samplesChanged && !allocateTemporal) return;
            // Only settings/size changes wait; normal frames retain the existing
            // fence schedule and never wait for a temporal history readback.
            WaitForSceneResources(sceneResourcesIdle);
            if (resized || samplesChanged)
                mMsaa.Configure(mWindow, mAllocator, mSceneExtent, count, mMsaaSupport.depthResolve);
            if (samplesChanged) {
                mPipe = create_triangle_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT, mMsaa.samples);
                mInstancedPipe = create_instanced_triangle_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT, mMsaa.samples);
                mPortalSurfacePipe = create_portal_surface_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT, mMsaa.samples);
                mSkinnedPipe = create_skinned_pipeline(mWindow, mSkinnedPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT, mMsaa.samples);
                mCheckpointSurfacePipe = create_checkpoint_surface_pipeline(mWindow, mSkinnedPipeLayout.handle, mMsaa.samples);
                mSkyboxPipe = create_skybox_pipeline(mWindow, mSkyboxPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT, mMsaa.samples);
            }
            if ((mTemporalAllocated && resized) || allocateTemporal) {
                mTemporalAa.Resize(mWindow, mAllocator, mSceneExtent, mCmdBuffers.size());
                mTemporalAllocated = true;
            }
            if (resized) for (size_t i = 0; i < mPortalTemporal.size(); ++i)
                if (mPortalTemporalAllocated[i]) mPortalTemporal[i].Resize(mWindow, mAllocator, mSceneExtent, mCmdBuffers.size());
            mAaExtent = mSceneExtent;
            ResetPerformanceHistory();
        }
        void PublishPresentationMode() {
            mState->capabilities.activePresentMode = static_cast<uint32_t>(mWindow.presentMode);
            mState->capabilities.vsyncFallback = !mState->render.vsyncEnabled &&
                (mWindow.presentMode == VK_PRESENT_MODE_FIFO_KHR || mWindow.presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR);
        }
        void SetEditorPlayController(EditorPlayController* play) { mEditorPlayController = play; }
        EditorPlayController* GetEditorPlayController() const { return mEditorPlayController; }
        bool IsEditorPlaying() const { return mEditorPlayController && mEditorPlayController->IsPlaying(); }
        bool IsEmbeddedGameVisible() const {
            return mState && mState->editor.showEngineUi && IsEditorPlaying() &&
                mState->editor.isGameViewportVisible;
        }
        bool GameViewportAcceptsInput() const {
            if (mInputSystem && !mInputSystem->IsWindowFocused()) return false;
            if (!mState || !mState->editor.showEngineUi) return true;
            const ImVec2 position = EngineUi::GetGameViewportPos();
            const ImVec2 size = EngineUi::GetGameViewportSize();
            const ImVec2 origin = ImGui::GetMainViewport()->Pos;
            const bool pointerInside = mInputSystem
                ? mInputSystem->IsCursorInside({position.x - origin.x, position.y - origin.y, size.x, size.y})
                : mState->editor.isGameViewportHovered;
            return IsEmbeddedGameVisible() && mState->editor.isGameViewportFocused &&
                !mState->editor.inputCapturesKeyboard &&
                (pointerInside || (mInputSystem && mInputSystem->IsMouseCaptured()));
        }
        bool GameViewportAcceptsGameplayInput() const {
            return GameViewportAcceptsInput() && mState && (!mState->editor.showEngineUi ||
                (mInputSystem && mInputSystem->IsMouseCaptured()));
        }
        void UpdateMouseCaptureContext() {
            if (!mInputSystem || !mState) return;
            if (!mState->editor.showEngineUi) {
                mInputSystem->ConfigureMouseCapture(mState->frame.runGameplay);
                return;
            }
            const bool game = mState->editor.isGameViewportVisible && mState->editor.isGameViewportFocused &&
                ((IsEditorPlaying() && mState->frame.runGameplay) || IsFreeCameraPreview());
            const bool scene = mState->editor.isSceneViewportVisible && mState->editor.isSceneViewportFocused;
            const ImVec2 position = game ? EngineUi::GetGameViewportPos() : EngineUi::GetSceneViewportPos();
            const ImVec2 size = game ? EngineUi::GetGameViewportSize() : EngineUi::GetSceneViewportSize();
            const ImVec2 origin = ImGui::GetMainViewport()->Pos;
            mInputSystem->ConfigureMouseCapture((game || scene) && !mState->editor.inputCapturesKeyboard,
                InputSystem::MouseCaptureRegion{position.x - origin.x, position.y - origin.y, size.x, size.y},
                game ? InputSystem::MouseCaptureOwner::GameViewport : InputSystem::MouseCaptureOwner::SceneViewport);
        }
        const CameraState& RenderCameraState() const {
            return mState->editor.showEngineUi && !mRenderingGameViewport
                ? mState->editor.sceneCamera.State() : mState->camera.State();
        }
        const CameraState& GetGameCameraState() const { return mState->camera.PlayerCameraState(); }
        bool IsFreeCameraPreview() const {
            return mState && editor_viewport::FreeCameraPreview(mState->editor, IsEditorPlaying(), mState->camera.State().mode);
        }
        bool GameViewportAcceptsPreviewInput() const {
            if (!mState || (mInputSystem && !mInputSystem->IsWindowFocused())) return false;
            const ImVec2 position = EngineUi::GetGameViewportPos();
            const ImVec2 size = EngineUi::GetGameViewportSize();
            const ImVec2 origin = ImGui::GetMainViewport()->Pos;
            const bool pointerInside = mInputSystem
                ? mInputSystem->IsCursorInside({position.x - origin.x, position.y - origin.y, size.x, size.y})
                : mState->editor.isGameViewportHovered;
            return editor_viewport::FreeCameraPreviewAcceptsInput(mState->editor, IsEditorPlaying(),
                mState->camera.State().mode, pointerInside, mInputSystem && mInputSystem->IsMouseCaptured());
        }
        int ActiveRenderMode() const {
            return editor_viewport::ActiveRenderMode(mState->editor, mRenderingGameViewport);
        }
        void SetActiveScene(SceneManager* scene, AnimationSystem* animation) {
            mDroneTerrainView.reset();
            mRayQueryScene.Invalidate();
            mRayReflections.Invalidate();
            mPathTracer.Invalidate();
            mDdgi.Invalidate();
            mEmitters.Invalidate();
            mRtgi.Invalidate();
            ResetPerformanceHistory();
            ResetEyeAdaptation();
            mSceneScanCapture.Clear();
            mRoundScanNeedsPress = false;
            mGaussianScanReadyAt = {};
            if (!mRestrictedViewSnapshots.empty()) {
                WaitForGpuIdle();
                mRestrictedViewSnapshots.clear();
            }
            StopPortalShardPreview();
            mPortalShardBursts.clear();
            mPortalGradeHandoff = {};
            ClearCheckpointReplica();
            mGpuStatic.Invalidate();
            mSceneManager = scene;
            mVisibleBatches.clear();
            mShadowBatches.clear();
            for (auto& layer : mMainShadowCasters) layer.clear();
            mPortalGround.scene = mCheckpointGround.scene = nullptr;
            mAnimationSystem = animation;
            mSceneRenderer.SetSource(scene);
            mEditorScene.SetScene(scene);
            mEditorScene.ClearSelection();
            mDebugRenderer.Clear();
        }

        SceneTransientResources TakeSceneTransientResources() {
            WaitForGpuIdle();
            ClearModelPreview();
            SceneTransientResources saved;
            saved.worldAssets = std::move(mWorldModelAssets);
            saved.particles = std::exchange(allParticles, std::vector<std::unique_ptr<ParticleSystem>>{});
            saved.debugDraw = std::exchange(mSceneDebugDraw, std::function<void(DebugRenderer&)>{});
            saved.triggerQuery = std::exchange(mParticleGroupTriggerQuery, std::function<bool(size_t)>{});
            saved.groupRemoved = std::exchange(mParticleGroupRemovedCallback, std::function<void(size_t)>{});
            saved.ownershipQuery = std::exchange(mParticleGroupOwnershipQuery, std::function<bool(size_t)>{});
            saved.runtimeMaterial = std::exchange(mRuntimeMatIndex, uint32_t(0));
            saved.portalEnabled = std::exchange(mPortalEnabled, bool(false));
            saved.portal2Enabled = std::exchange(mPortal2Enabled, bool(false));
            saved.portalsLinked = std::exchange(mPortalPreviewPairLinked, bool(false));
            saved.portalTransform = std::exchange(mPortalSurfaceTransform, glm::mat4(glm::mat4(1.0f)));
            saved.portal2Transform = std::exchange(mPortal2SurfaceTransform, glm::mat4(glm::mat4(1.0f)));
            saved.portalPosition = std::exchange(mPortalCameraPosition, glm::vec3(glm::vec3(0.0f)));
            saved.portalTarget = std::exchange(mPortalCameraTarget, glm::vec3(glm::vec3(0.0f)));
            saved.portalUp = std::exchange(mPortalCameraUp, glm::vec3(glm::vec3(0.0f, 1.0f, 0.0f)));
            saved.portalFov = std::exchange(mPortalCameraFovDegrees, float(75.0f));
            saved.portal2Position = std::exchange(mPortal2CameraPosition, glm::vec3(glm::vec3(0.0f)));
            saved.portal2Target = std::exchange(mPortal2CameraTarget, glm::vec3(glm::vec3(0.0f)));
            saved.portal2Up = std::exchange(mPortal2CameraUp, glm::vec3(glm::vec3(0.0f, 1.0f, 0.0f)));
            saved.portal2Fov = std::exchange(mPortal2CameraFovDegrees, float(75.0f));

            saved.selection = mEditorScene.Selection();
            mEditorScene.ClearSelection();
            ClearModelPreview();
            mDebugRenderer.Clear();
            return saved;
        }

        void RestoreSceneTransientResources(SceneTransientResources&& saved) {
            WaitForGpuIdle();
            mWorldModelAssets = std::move(saved.worldAssets);
            allParticles = std::move(saved.particles);
            mSceneDebugDraw = std::move(saved.debugDraw);
            mParticleGroupTriggerQuery = std::move(saved.triggerQuery);
            mParticleGroupRemovedCallback = std::move(saved.groupRemoved);
            mParticleGroupOwnershipQuery = std::move(saved.ownershipQuery);
            mRuntimeMatIndex = std::move(saved.runtimeMaterial);
            mPortalEnabled = std::move(saved.portalEnabled);
            mPortal2Enabled = std::move(saved.portal2Enabled);
            mPortalPreviewPairLinked = std::move(saved.portalsLinked);
            mPortalSurfaceTransform = std::move(saved.portalTransform);
            mPortal2SurfaceTransform = std::move(saved.portal2Transform);
            mPortalCameraPosition = std::move(saved.portalPosition);
            mPortalCameraTarget = std::move(saved.portalTarget);
            mPortalCameraUp = std::move(saved.portalUp);
            mPortalCameraFovDegrees = std::move(saved.portalFov);
            mPortal2CameraPosition = std::move(saved.portal2Position);
            mPortal2CameraTarget = std::move(saved.portal2Target);
            mPortal2CameraUp = std::move(saved.portal2Up);
            mPortal2CameraFovDegrees = std::move(saved.portal2Fov);

            mEditorScene.Selection() = saved.selection;
            ClearModelPreview();
            mDebugRenderer.Clear();
            if (mGameHudReset) mGameHudReset();
        }

        //==============UI System=========
        RuntimeUiController* GetRuntimeUiController() const {
            return mRuntimeUiController.get();
        }

        void WaitForGpuIdle() const {
            if (const auto result = vkDeviceWaitIdle(mWindow.device); result != VK_SUCCESS) {
                throw lut::Error("vkDeviceWaitIdle: {}", lut::to_string(result));
            }
        }

        // Call after the old game scene has released its callbacks/controllers.
        void ClearSceneTransientResources() {
            WaitForGpuIdle();
            mDroneTerrainView.reset();
            ResetPerformanceHistory();
            ResetEyeAdaptation();
            mSceneScanCapture.Clear();
            mRoundScanNeedsPress = false;
            mGaussianScanReadyAt = {};
            mRestrictedViewSnapshots.clear();
            StopPortalShardPreview();
            mPortalShardBursts.clear();
            mPortalGradeHandoff = {};
            ClearCheckpointReplica();
            ClearModelPreview();
            mWorldModelAssets.clear();
            mPortalGround.scene = mCheckpointGround.scene = nullptr;
            mRuntimeMatIndex = 0;
            allParticles.clear();
            mEditorScene.ClearSelection();
            mPortalEnabled = false;
            mPortal2Enabled = false;
            mPortalPreviewPairLinked = false;
            mRuntimeUiDebugSelectedElementId = 0;
            mRuntimeUiDebugSelectedScreenName.clear();
            mRuntimeUiDebugEnablePicking = false;
            SceneViewport::Reset();
            if (mGameHudReset) mGameHudReset();
        }
        //==========UI System（particle）======================
        // 存储 ImGui 专用的贴图描述符// Store ImGui-specific texture descriptors
        std::unordered_map<std::string, VkDescriptorSet> particleImGuiTextureDict;

        bool HasRuntimeUiScreen() const;
        bool ShouldRenderRuntimeUi() const;
        bool ShouldRenderRuntimeUiDebugPreview() const;
        bool BuildRuntimeUiRenderContext(UIRenderContext& outContext, ImVec2& outCanvasMin, ImVec2& outCanvasMax) const;
        void RefreshRuntimeUiDataContext(float dt);
        void UpdateRuntimeUi(float dt);
        void ForwardRuntimeUiMouseInput();
        void RenderRuntimeUi();

        struct RuntimeUiDebugRect {
            const UIScreen* screen = nullptr;
            const UIElement* element = nullptr;
            UIRect rect{};
            bool interactive = false;
        };

        bool ShouldShowRuntimeUiDebugPanel() const;
        bool ShouldDrawRuntimeUiDebugOverlay() const;
        static std::string FormatUiValueForDebug(const UIValue* value);
        static bool IsRuntimeUiElementInteractive(const UIElement& element);

        void CollectRuntimeUiDebugRects(
            const UIScreen& screen,
            const UIElement& element,
            const UIRect& parentRect,
            std::vector<RuntimeUiDebugRect>& outRects) const;
        void DrawRuntimeUiDebugOverlay();
        bool HandleRuntimeUiDebugSelection();
        void DrawRuntimeUiDebugPanel();

        // 获取 ImGui 专用的渲染句柄
        // Get the rendering handle for ImGui-specific textures
        VkDescriptorSet GetImGuiTextureDescriptor(const std::string& name) {
            if (particleImGuiTextureDict.count(name)) {
                return particleImGuiTextureDict[name];
            }
            return VK_NULL_HANDLE;
        }

        //获取所有粒子贴图的路径/名字
        // Get the paths/names of all particle textures
        std::vector<std::string> GetParticleTextureNames() const {
            std::vector<std::string> names;
            for (const auto& pair : particleTextureDict) {
                names.push_back(pair.first);
            }
            return names;
        }

        //根据名字获取对应的贴图描述符
        // Get the corresponding texture descriptor based on the name
        VkDescriptorSet GetParticleTextureDescriptor(const std::string& name) {
            if (particleTextureDict.count(name)) {
                return particleTextureDict[name];
            }
            return VK_NULL_HANDLE;
        }
        //调整最大粒子数量（重建粒子系统）
        //adjust the maximum number of particles (rebuild the particle system)
        void ResizeParticleGroup(size_t index, uint32_t newMaxParticles) {
            if (index < allParticles.size()) {
                vkDeviceWaitIdle(mWindow.device);

                auto& ps = allParticles[index];

                //备份参数
                //backup parameters
                ParticleConfig savedConfig = ps->config;
                EmitterShape savedShape = ps->getEmitterShape();
                glm::vec3 savedPos = savedConfig.emitterPos;

                ps->shutdown(mAllocator);

                //重新分配显存并初始化
                //reallocate GPU memory and initialize
                ps->init(mAllocator, newMaxParticles, savedPos);

                //还原参数
                //restore parameters
                ps->config = savedConfig;
                ps->setEmitterShape(savedShape);
            }
        }

        //UI System get particle system reference
        std::vector<std::unique_ptr<ParticleSystem>>& GetParticles() { return allParticles; }
        // trigger:
        void SetSceneDebugDraw(std::function<void(DebugRenderer&)> draw) {
            mSceneDebugDraw = std::move(draw);
        }
        void SetParticleGroupTriggerQuery(std::function<bool(size_t)> query) {
            mParticleGroupTriggerQuery = std::move(query);
        }
        bool IsParticleGroupTriggerControlled(size_t index) const {
            return mParticleGroupTriggerQuery && mParticleGroupTriggerQuery(index);
        }

        void SetParticleGroupRemovedCallback(std::function<void(size_t)> callback) {
            mParticleGroupRemovedCallback = std::move(callback);
        }
        void SetParticleGroupOwnershipQuery(std::function<bool(size_t)> query) {
            mParticleGroupOwnershipQuery = std::move(query);
        }
        bool IsParticleGroupSceneControlled(size_t index) const {
            return mParticleGroupOwnershipQuery && mParticleGroupOwnershipQuery(index);
        }
        //动态安全创建粒子组
        //create particle group
        void AddParticleGroup() {
            vkDeviceWaitIdle(mWindow.device);

            auto ps = std::make_unique<ParticleSystem>();
            ps->setEmitterShape(EmitterShape::Sphere); // default to sphere emitter

            // 绑定默认贴图
            //blind default texture
            if (particleTextureDict.count(cfg::ParticleTextures[0])) {
                ps->config.textureDescriptor = particleTextureDict[cfg::ParticleTextures[0]];
                // 新增：同时绑定 UI 专用的贴图！
                ps->config.uiIconDescriptor = particleImGuiTextureDict[cfg::ParticleTextures[5]];
                ps->config.useTexture = 1;
                ps->config.atlasCols = 4;
                ps->config.atlasRows = 4;
                ps->config.animateAtlas = true;
            }

            ps->config.emitterPos = glm::vec3(0.0f, 5.0f, 0.0f);

            //generate a default name based on the current number of particle groups
            std::string defaultName = "Group " + std::to_string(allParticles.size() + 1);
            snprintf(ps->config.name, sizeof(ps->config.name), "%s", defaultName.c_str());

            ps->init(mAllocator, 500, ps->config.emitterPos);
            allParticles.push_back(std::move(ps));
        }

        void AddParticleGroup(uint32_t maxParticles) {
            vkDeviceWaitIdle(mWindow.device);

            auto ps = std::make_unique<ParticleSystem>();
            ps->setEmitterShape(EmitterShape::Sphere);

            if (particleTextureDict.count(cfg::ParticleTextures[0])) {
                ps->config.textureDescriptor = particleTextureDict[cfg::ParticleTextures[0]];
                ps->config.uiIconDescriptor  = particleImGuiTextureDict[cfg::ParticleTextures[5]];
                ps->config.useTexture  = 1;
                ps->config.atlasCols   = 4;
                ps->config.atlasRows   = 4;
                ps->config.animateAtlas = true;
            }

            ps->config.emitterPos = glm::vec3(0.0f, 5.0f, 0.0f);

            std::string defaultName = "Group " + std::to_string(allParticles.size() + 1);
            snprintf(ps->config.name, sizeof(ps->config.name), "%s", defaultName.c_str());

            ps->init(mAllocator, maxParticles, ps->config.emitterPos);
            allParticles.push_back(std::move(ps));
        }

        //删除粒子组
        //delete particle group
        void RemoveParticleGroup(size_t index) {
            if (index < allParticles.size()) {
                vkDeviceWaitIdle(mWindow.device);
                if (mParticleGroupRemovedCallback) mParticleGroupRemovedCallback(index);
                allParticles.erase(allParticles.begin() + index);
            }
        }
        //==========UI System（particle）======================

        void Init() override
        {
            mFrameGraph.Begin({}, 0);
            mProfileHistory.Reset();
#ifndef STEER_PLAYER_ONLY
            UIEditorWindow::ResetForNewProject();
            EngineUi::ResetForNewProject();
#endif
            ImGuiPreviewRenderer::ResetFontCache();
            SceneViewport::Reset();
            if (mState) mState->editor.showEngineUi = mShowEditorInitially;
            ReportInitProgress(0.02f, "Creating render window...");
            // ==========================================
            // 1. 核心设备与内存池初始化
            // ==========================================
			// Keep the window hidden until loading completes.
			mWindow = lut::make_vulkan_window(false, false, mState->render.vsyncEnabled);
            mLastRenderPath = mState->render.path;
            glfwSetWindowUserPointer(mWindow.window, mState);
            mState->camera.ResetForNewRun();

            mAllocator = lut::create_allocator(mWindow);
            mDlss.Initialize(mWindow);
            mState->capabilities.dlssAvailable = mDlss.Available();
            mState->capabilities.rayQueryEnabled = mWindow.rayQueryEnabled;
            mState->capabilities.dlssStatus = mDlss.Status();
            mSceneExtent = mSceneOutputExtent = mDlssConfiguredOutput = mWindow.swapchainExtent;
            mDockViewportSizes = {};
            mMsaaSupport = QueryMsaaSupport(mWindow.physicalDevice);
            mState->capabilities.msaaSampleCounts = mMsaaSupport.sampleCounts;
            mTemporalAa.Initialize(mWindow);
            for (auto& temporal : mPortalTemporal) temporal.Initialize(mWindow);
            mCmdPool = lut::create_command_pool(mWindow, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);
            mDescPool = lut::create_descriptor_pool(mWindow);
            InitMaterialUniforms();
            mParticleDescPool = lut::create_descriptor_pool(mWindow);
            ReportInitProgress(0.14f, "Allocating render memory...");
            // ==========================================
            // 2. 基础布局与管线布局初始化
            // ==========================================
            mSceneLayout = create_scene_descriptor_layout(mWindow);
            mObjectLayout = create_object_descriptor_layout(mWindow);
            mPostLayout = create_post_proc_descriptor_layout(mWindow);
            mPipeLayout = create_triangle_pipeline_layout(mWindow, mSceneLayout.handle, mObjectLayout.handle);
            mPostPipeLayout = create_post_proc_pipeline_layout(mWindow, mPostLayout.handle);
            ReportInitProgress(0.24f, "Creating descriptor layouts...");
            // ==========================================
            // 3. 采样器初始化 (必须在绑定描述符之前！)
            // ==========================================
            mDefaultSampler = lut::create_default_sampler(mWindow);
            mDebugSampler = create_debug_sampler(mWindow);
            mPostSampler = create_post_proc_sampler(mWindow);
            mFlareDepthSampler = create_post_proc_sampler(mWindow, VK_FILTER_NEAREST);
            mShadowSampler = create_shadow_sampler(mWindow);
            ReportInitProgress(0.32f, "Creating samplers...");
            // ==========================================
            // 4. 默认占位贴图初始化
            // ==========================================
            {
                std::uint8_t grey[4] = { 255, 255, 255, 255 };
                mDefaultGrayTex = lut::load_image_texture2d_from_memory(grey, 1, 1, mWindow, mCmdPool.handle, mAllocator, VK_FORMAT_R8G8B8A8_UNORM);
                mDefaultGrayView = lut::create_image_view_texture2d(mWindow, mDefaultGrayTex.image, VK_FORMAT_R8G8B8A8_UNORM);

                std::uint8_t black[4] = { 0, 0, 0, 255 };
                mDefaultBlackTex = lut::load_image_texture2d_from_memory(black, 1, 1, mWindow, mCmdPool.handle, mAllocator, VK_FORMAT_R8G8B8A8_UNORM);
                mDefaultBlackView = lut::create_image_view_texture2d(mWindow, mDefaultBlackTex.image, VK_FORMAT_R8G8B8A8_UNORM);

                std::uint8_t normalBlue[4] = { 128, 128, 255, 255 };
                mDefaultNormalTex = lut::load_image_texture2d_from_memory(normalBlue, 1, 1, mWindow, mCmdPool.handle, mAllocator, VK_FORMAT_R8G8B8A8_UNORM);
                mDefaultNormalView = lut::create_image_view_texture2d(mWindow, mDefaultNormalTex.image, VK_FORMAT_R8G8B8A8_UNORM);
            }
            ReportInitProgress(0.40f, "Preparing default textures...");
            // ==========================================
            // 5. 核心渲染目标与天空盒初始化
            // ==========================================
            mSceneUBO = lut::create_buffer(mAllocator, sizeof(glsl::SceneUniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            mShadowMap = create_shadow_map(mWindow, mAllocator, ValidatedShadowMapResolution(mState->render.shadowMapResolution));

            InitSkybox();
            ReportInitProgress(0.46f, "Precomputing GGX environment lighting...");
            mSkyEnvironment.Initialize(mWindow, mAllocator, SkyBindings(), mSkyboxPath,
                mState->render.environment.skyboxAsset, mState->capabilities.skybox,
                mAtmosphereClock.Advance(mState->render.environment.atmosphere, 0.f, {}, {}, IsEditorPlaying()));
            mSceneDescriptors = mSkyEnvironment.Current().scene;
            ReportInitProgress(0.56f, "Binding scene descriptors...");
            // ==========================================
            // 7. 同步对象与管线初始化
            // ==========================================
            for (std::size_t i = 0; i < mWindow.swapImages.size(); ++i) {
                mCmdBuffers.emplace_back(lut::alloc_command_buffer(mWindow, mCmdPool.handle));
                mFrameDone.emplace_back(lut::create_fence(mWindow.device, VK_FENCE_CREATE_SIGNALED_BIT));
                mImageAvailable.emplace_back(lut::create_semaphore(mWindow.device));
                mRenderFinished.emplace_back(lut::create_semaphore(mWindow.device));
            }

            mState->capabilities.gpuTimestampsSupported = mGpuTimer.Initialize(mWindow, mCmdBuffers.size());
            mPassTimer.Initialize(mWindow, mCmdBuffers.size()); mPassGraphs.resize(mCmdBuffers.size());
            VkPhysicalDeviceProperties profileDevice{}; vkGetPhysicalDeviceProperties(mWindow.physicalDevice, &profileDevice);
            VkPhysicalDeviceFeatures supported{};
            vkGetPhysicalDeviceFeatures(mWindow.physicalDevice, &supported);
            // make_vulkan_window enables both features when available.
            mMaxDrawIndirectCount = supported.multiDrawIndirect && supported.drawIndirectFirstInstance
                ? profileDevice.limits.maxDrawIndirectCount : 0;
            mRigidStreams.resize(mCmdBuffers.size());
            mProfileDeviceName = profileDevice.deviceName;
            PublishPresentationMode();
            mPipe = create_triangle_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT);
            mInstancedPipe = create_instanced_triangle_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT);
            mPortalSurfacePipe = create_portal_surface_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT);
            mPortalShardPipe = create_portal_shard_pipeline(mWindow, mPipeLayout.handle);
            mPortalBackfacePipe = create_portal_backface_pipeline(mWindow, mPipeLayout.handle);
            mPortalBackfaceDepthPipe = create_portal_backface_depth_pipeline(mWindow, mPipeLayout.handle);
            mThumbnailAlphaPipe = create_alpha_pipeline_1_attachment(mWindow, mPipeLayout.handle, VK_FORMAT_R8G8B8A8_UNORM);
            mShadowPipe = create_shadow_pipeline(mWindow, mPipeLayout.handle);
            mInstancedShadowPipe = create_instanced_shadow_pipeline(mWindow, mPipeLayout.handle);
            mGpuShadowPipe = create_gpu_shadow_pipeline(mWindow, mPipeLayout.handle);
            mParticlePipe = create_particle_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT);
            mDebugLinePipe = create_debug_line_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT);

            // Post Processing Pipelines
            mVisResolvePipe = create_vis_resolve_pipeline(mWindow, mPostPipeLayout.handle, mPostLayout.handle);
            mPostProcPipe = create_post_proc_pipeline(mWindow, mPostPipeLayout.handle, mPostLayout.handle);
            ReportInitProgress(0.70f, "Compiling render pipelines...");
            // ==========================================
     // 8. 骨骼蒙皮与后处理缓冲区初始化
     // ==========================================
            mBoneLayout = create_bone_descriptor_layout(mWindow);
            mSkinnedPipeLayout = create_skinned_pipeline_layout(mWindow, mSceneLayout.handle, mObjectLayout.handle, mBoneLayout.handle);
            mSkinnedPipe = create_skinned_pipeline(mWindow, mSkinnedPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT);
            mShadowSkinnedPipe = create_shadow_skinned_pipeline(mWindow, mSkinnedPipeLayout.handle);
            CreateDebugViewPipelines();

            // The rider, clone and shadows must all read the same pose. Only
            // the current frame slot's fence has retired when we write bones.
            mBoneFrames.resize(mCmdBuffers.size());
            for (auto& frame : mBoneFrames) {
                constexpr auto bytes = kMaxBoneMatrices * sizeof(glm::mat4);
                frame.buffer = lut::create_buffer(mAllocator, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    (mWindow.rayQueryEnabled ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0),
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
                if (mWindow.rayQueryEnabled) {
                    VkBufferDeviceAddressInfo address{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, frame.buffer.buffer};
                    frame.address = vkGetBufferDeviceAddress(mWindow.device, &address);
                }
                frame.descriptor = lut::alloc_desc_set(mWindow, mDescPool.handle, mBoneLayout.handle);
                VkDescriptorBufferInfo boneBI{ frame.buffer.buffer, 0, bytes };
                VkWriteDescriptorSet w{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.descriptor, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &boneBI, nullptr };
                vkUpdateDescriptorSets(mWindow.device, 1, &w, 0, nullptr);
            }

            AllocateSceneTargets();
            CreatePortalSurfaceMesh();

            // 【清理修复】：SSR 只初始化这一次！
            mSsrDescLayout = create_ssr_descriptor_layout(mWindow);
            mSsrPipeLayout = create_ssr_pipeline_layout(mWindow, mSsrDescLayout.handle);
            mSsrPipe = create_ssr_pipeline(mWindow, mSsrPipeLayout.handle);

            AllocateSceneOutputTargets();
            mPortalShardSceneCopyDesc = BuildPortalSurfaceDesc(mPortalShardSceneCopy.view);
            mPortalViewShardCopyDesc = BuildPortalSurfaceDesc(mPortalViewSceneCopy.view ?
                mPortalViewSceneCopy.view : mPortalShardSceneCopy.view);
            mCheckpointSurfacePipe = create_checkpoint_surface_pipeline(mWindow, mSkinnedPipeLayout.handle);
            mCheckpointSurfaceBuffer = lut::create_buffer(mAllocator,
                kCheckpointSurfaceParticleCount * sizeof(CheckpointSurfaceParticle),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            mCheckpointSurfaceDesc = lut::alloc_desc_set(mWindow, mDescPool.handle, mBoneLayout.handle);
            const VkDescriptorBufferInfo checkpointSurfaceBuffer{mCheckpointSurfaceBuffer.buffer, 0, VK_WHOLE_SIZE};
            const VkWriteDescriptorSet checkpointSurfaceWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
                mCheckpointSurfaceDesc, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &checkpointSurfaceBuffer, nullptr};
            vkUpdateDescriptorSets(mWindow.device, 1, &checkpointSurfaceWrite, 0, nullptr);

            // ==========================================
            // 【清理修复】：SSAO 资源与管线初始化
            // ==========================================
            mSsaoDescLayout = create_ssao_descriptor_layout(mWindow);
            mSsaoPipeLayout = create_ssao_pipeline_layout(mWindow, mSsaoDescLayout.handle);
            mSsaoPipe = create_ssao_pipeline(mWindow, mSsaoPipeLayout.handle);
            mGtaoPipe = CreateFullscreenEffectPipeline(mWindow, mSsaoPipeLayout.handle,
                "Assets/Shaders/spirv/gtao.frag.spv", VK_FORMAT_R8_UNORM, VK_COLOR_COMPONENT_R_BIT);
            ReportInitProgress(0.82f, "Creating offscreen render targets...");
            // ==========================================
            // 后处理管线初始化
            // ==========================================
            mPostImageLayout = create_post_image_descriptor_layout(mWindow);
            mCompDescLayout = create_composite_descriptor_layout(mWindow);
            mCompPipeLayout = create_composite_pipeline_layout(mWindow, mCompDescLayout.handle);
            mPortalWaveDescLayout = create_portal_wave_descriptor_layout(mWindow);
            mPortalWaveMask = lut::load_image_texture2d(lut::engine_asset_path(cfg::kPortalWaveMaskPath), mWindow, mCmdPool.handle,
                mAllocator, VK_FORMAT_R8G8B8A8_UNORM);
            mPortalWaveMaskView = lut::create_image_view_texture2d(mWindow, mPortalWaveMask.image, VK_FORMAT_R8G8B8A8_UNORM);
            {
                const auto slabs = BuildPortalGroundSlabs();
                const auto bytes = slabs.size() * sizeof(PortalGroundSlab);
                mPortalGroundSlabBuffer = lut::create_buffer(mAllocator, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
                if (const auto result = vmaCopyMemoryToAllocation(mAllocator.allocator, slabs.data(),
                    mPortalGroundSlabBuffer.allocation, 0, bytes); result != VK_SUCCESS)
                    throw lut::Error("Unable to upload portal ground slabs: {}", lut::to_string(result));
                mPortalGroundMaterialPoints.reserve(slabs.size());
                for (const auto& slab : slabs) mPortalGroundMaterialPoints.emplace_back(slab.centerAndHinge);
                for (auto* ground : {&mPortalGround, &mCheckpointGround}) {
                    constexpr auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                    ground->heightBuffer = lut::create_buffer(mAllocator, sizeof(mPortalGroundSurface.heights),
                        usage, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
                    ground->materialBuffer = lut::create_buffer(mAllocator, slabs.size() * sizeof(glsl::PortalGroundMaterialMapping),
                        usage, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
                    ground->descriptor = lut::alloc_desc_set(mWindow, mDescPool.handle, mPortalWaveDescLayout.handle);
                }
            }
            mCameraPostDesc = lut::alloc_desc_set(mWindow, mDescPool.handle, mPortalWaveDescLayout.handle);
            mHandoffPostDesc = lut::alloc_desc_set(mWindow, mDescPool.handle, mPortalWaveDescLayout.handle);
            WritePortalWaveDescriptors();
            mPortalGroundLayout = create_portal_ground_pipeline_layout(mWindow, mPortalWaveDescLayout.handle,
                mObjectLayout.handle, mSceneLayout.handle);
            mPortalGroundPipe = create_portal_ground_pipeline(mWindow, mPortalGroundLayout.handle);
            mPortalWaveSurfacePipe = create_portal_wave_surface_pipeline(mWindow, mPortalGroundLayout.handle);
            mSpeedPostPipeLayout = create_speed_post_pipeline_layout(mWindow, mPostImageLayout.handle, mPortalWaveDescLayout.handle);

            mCompositePipe = create_composite_pipeline(mWindow, mCompPipeLayout.handle);
            mSpeedPostPipe = create_speed_post_pipeline(mWindow, mSpeedPostPipeLayout.handle);
            mBufferViewPipe = create_speed_post_pipeline(mWindow, mSpeedPostPipeLayout.handle, cfg::kDebugBufferFragShaderPath);

            // =====================================================================
            // 【致命雷区修复】：全场唯一的一个描述符分配循环！里面只有 push_back！
            // =====================================================================
            for (std::size_t i = 0; i < mCmdBuffers.size(); ++i) {
                mMosaicUBOs.emplace_back(lut::create_buffer(mAllocator, sizeof(glsl::MosaicUniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT));

                mPostDescriptors.push_back(BuildPostDesc(mOffscreenImage.view, mMosaicUBOs.back().buffer));
                for (auto& descriptors : mCompositeDescriptors)
                    descriptors.push_back(lut::alloc_desc_set(mWindow, mDescPool.handle, mCompDescLayout.handle));
                UpdateCompositeDescriptors(i, mOffscreenImage.view);

                mSpeedPostDescriptors.push_back(BuildSpeedDesc(mCompositeOutputImage.view));
                mBufferViewDescriptors[0].push_back(BuildSpeedDesc(mSsaoRawImage.view));
                mBufferViewDescriptors[1].push_back(BuildSpeedDesc(mSsrOutputImage.view));
                mBufferViewDescriptors[2].push_back(BuildSpeedDesc(mNormalImage.view));

                mSsrDescriptors.push_back(BuildSsrDesc(
                    mOffscreenImage.view,
                    mDepthBuffer.view,
                    mNormalImage.view,
                    mSceneUBO.buffer
                ));
                mSsrSources.push_back(mOffscreenImage.view);

                mSsaoDescriptors.push_back(BuildSsaoDesc(mDepthBuffer.view));
            }
            mSsaoPortalDescriptor = BuildSsaoDesc(mSsaoPortalDepth.view);
            ReportInitProgress(0.90f, "Preparing post-processing passes...");
    
            // ==========================================
            // 9. UI 与调试初始化
            // ==========================================
            mDebugRenderer.Init(mAllocator);

            ImGuiRenderer::InitInfo uiInfo{};
            uiInfo.window = mWindow.window; uiInfo.instance = mWindow.instance; uiInfo.physicalDevice = mWindow.physicalDevice;
            uiInfo.device = mWindow.device; uiInfo.queue = mWindow.graphicsQueue; uiInfo.queueFamily = mWindow.graphicsFamilyIndex;
            // UI draws into the swapchain color attachment without scene depth.
            // The pipeline and secondary command buffer must inherit that layout.
            uiInfo.colorFormat = mWindow.swapchainFormat;
            uiInfo.depthFormat = VK_FORMAT_UNDEFINED;
            uiInfo.imageCount = (uint32_t)mWindow.swapImages.size();
            imguiRenderer.Init(uiInfo);

            AllocateViewportTexture();

#ifdef STEER_PLAYER_ONLY
            ImGui::GetIO().IniFilename = nullptr;
            ReportInitProgress(0.96f, "Loading game interface...");
#else
            ImGuiIO& io = ImGui::GetIO();
            io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
            ReportInitProgress(0.96f, "Starting editor UI...");

            // Game UI Editor
            render_system_ui_editor::Configure(
                [this](const std::string& assetPath) -> void* {
                    return reinterpret_cast<void*>(GetContentBrowserThumbnail(assetPath));
                },
                [this](const std::filesystem::path& path) {
                    if (!mRuntimeUiController || !mRuntimeUiController->ReloadWidget(path)) {
                        EngineUi::LogPrint("[RuntimeUI] File changed but screen is not currently loaded: {}\n", path.generic_string());
                    }
                });
#endif

            if (mState && mRuntimeUiEnabled) {
                mRuntimeUiController = std::make_unique<RuntimeUiController>(mAppRunning, mState->RuntimeUi());
                mRuntimeUiController->SetAudioSystem(mAudioSystem);
                mRuntimeUiController->SetDisplaySettingsCallbacks(
                    [this]() {
                        return GetDisplaySettings();
                    },
                    [this](const RuntimeDisplaySettings& settings) {
                        // Applying audio/hints without a resolution change must
                        // keep the embedded canvas in automatic sizing mode.
                        const auto actual = GetDisplaySettings();
                        if (actual.width == settings.width && actual.height == settings.height &&
                            actual.fullscreen == settings.fullscreen) return true;
                        return ApplyDisplaySettings(settings);
                    });
                mRuntimeUiController->Initialize([this](const std::string& assetPath) -> void* {
                    return reinterpret_cast<void*>(GetContentBrowserThumbnail(assetPath));
                    });
                mRuntimeUiManager = mRuntimeUiController->GetManager();
                mRuntimeUiRenderer = mRuntimeUiController->GetRendererShared();
            }
            else if (mRuntimeUiEnabled) {
                EngineUi::LogPrint("[RuntimeUI] Skipped RuntimeUiController init because the state view is null\n");
            }
            // ==========================================
            // 10. 粒子初始化与缩略图系统
            // ==========================================
            for (const auto& path : cfg::ParticleTextures) {
                stbi_set_flip_vertically_on_load(0);
                lut::Image img = lut::load_image_texture2d(path, mWindow, mCmdPool.handle, mAllocator, VK_FORMAT_R8G8B8A8_UNORM);
                stbi_set_flip_vertically_on_load(0);
                lut::ImageView view = lut::create_image_view_texture2d(mWindow, img.image, VK_FORMAT_R8G8B8A8_UNORM);

                VkDescriptorSet descSet = lut::alloc_desc_set(mWindow, mParticleDescPool.handle, mObjectLayout.handle);
                VkDescriptorImageInfo mainImgInfo{ mDefaultSampler.handle, view.handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                VkDescriptorImageInfo dummyImgInfo{ mDefaultSampler.handle, mDefaultGrayView.handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

                VkWriteDescriptorSet writes[3]{};
                writes[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &mainImgInfo, nullptr, nullptr };
                writes[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dummyImgInfo, nullptr, nullptr };
                writes[2] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSet, 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dummyImgInfo, nullptr, nullptr };
                vkUpdateDescriptorSets(mWindow.device, 3, writes, 0, nullptr);

                particleTextureDict[path] = descSet;
                particleImages.push_back(std::move(img));
                particleImageViews.push_back(std::move(view));

                VkDescriptorSet imguiTexId = ImGui_ImplVulkan_AddTexture(mDefaultSampler.handle, particleImageViews.back().handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                particleImGuiTextureDict[path] = imguiTexId;
            }

#ifndef STEER_PLAYER_ONLY
            InitThumbnailPipeline();
            WarmModelThumbnailCache();
#endif
            ReportInitProgress(1.0f, "Renderer ready");
        }
        // 辅助函数：构建模糊阶段的描述符集
        void UpdateCompositeDescriptors(size_t frame, VkImageView sceneView) {
            // Binding 1 remains valid when the composite skips Bloom sampling.
            UpdateCompositeDesc(mCompositeDescriptors[false][frame], sceneView, sceneView,
                mSsrOutputImage.view, mMosaicUBOs[frame].buffer, mSsaoRawImage.view);
            UpdateCompositeDesc(mCompositeDescriptors[true][frame], sceneView, mBloom.Output().view,
                mSsrOutputImage.view, mMosaicUBOs[frame].buffer, mSsaoRawImage.view);
        }

        void UpdateCompositeDesc(VkDescriptorSet ds, VkImageView sceneView, VkImageView bloomView, VkImageView ssrView, VkBuffer mosaicUbo, VkImageView ssaoView) {
            VkDescriptorImageInfo imgs[4]{};
            imgs[0] = { mPostSampler.handle, sceneView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[1] = { mPostSampler.handle, bloomView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[2] = { mPostSampler.handle, ssrView,   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[3] = { mPostSampler.handle, ssaoView,  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

            VkDescriptorBufferInfo bi{ mosaicUbo, 0, VK_WHOLE_SIZE };
            const auto depth = mState->capabilities.dlssActive ? mDlss.Depth().view : mDepthBuffer.view;
            const VkDescriptorImageInfo depthInfo{mFlareDepthSampler.handle, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            const VkDescriptorBufferInfo sceneInfo{mSceneUBO.buffer, 0, sizeof(glsl::SceneUniform)};

            VkWriteDescriptorSet w[7]{};
            w[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgs[0], nullptr, nullptr };
            w[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgs[1], nullptr, nullptr };
            w[2] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 2, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &bi, nullptr };
            w[3] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 3, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgs[2], nullptr, nullptr };
            w[4] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 4, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgs[3], nullptr, nullptr };

            w[5] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 5, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &depthInfo, nullptr, nullptr };
            w[6] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 6, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &sceneInfo, nullptr };
            vkUpdateDescriptorSets(mWindow.device, static_cast<uint32_t>(std::size(w)), w, 0, nullptr);
        }
        // 【新增】：只更新，不分配！
        void UpdateSsrDesc(VkDescriptorSet ds, VkImageView colorView, VkImageView depthView, VkImageView normalView, VkBuffer uboBuffer) {
            VkDescriptorImageInfo imgs[4]{};
            imgs[0] = { mPostSampler.handle, colorView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[1] = { mPostSampler.handle, depthView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[2] = { mPostSampler.handle, normalView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            const auto hierarchy = mSsrDepthHierarchy.View();
            imgs[3] = {hierarchy ? mSsrDepthHierarchy.Sampler() : mPostSampler.handle,
                hierarchy ? hierarchy : depthView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

            VkDescriptorBufferInfo ubo{ uboBuffer, 0, VK_WHOLE_SIZE };

            VkWriteDescriptorSet w[5]{};
            w[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgs[0], nullptr, nullptr };
            w[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgs[1], nullptr, nullptr };
            w[2] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgs[2], nullptr, nullptr };
            w[3] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 3, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &ubo, nullptr };
            w[4] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 4, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgs[3], nullptr, nullptr };

            vkUpdateDescriptorSets(mWindow.device, static_cast<uint32_t>(std::size(w)), w, 0, nullptr);
        }
        void UpdateSsaoDesc(VkDescriptorSet ds, VkImageView secondaryView) {
            const VkDescriptorImageInfo images[]{
                {mPostSampler.handle, mDepthBuffer.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {mPostSampler.handle, mNormalImage.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {mPostSampler.handle, secondaryView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
            };
            const VkDescriptorBufferInfo ubo{mSceneUBO.buffer, 0, sizeof(glsl::SceneUniform)};
            const VkWriteDescriptorSet writes[]{
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[0], nullptr, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[1], nullptr, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[2], nullptr, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 3, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &ubo, nullptr}
            };
            vkUpdateDescriptorSets(mWindow.device, uint32_t(std::size(writes)), writes, 0, nullptr);
        }


        // Start reclaiming the next GPU slot while gameplay and physics run.
        // No ECS, gameplay state, presentation or window access on this job.
        void BeginGameFrame() {
            if (!mThreadedFrame || !mPresentedFrame || mRecreateSwapchain || mSlotReady) return;
            const auto slot = (mFrameIndex + 1) % mFrameDone.size();
            mSlotReady.emplace(mRenderWorker.Dispatch([this, slot] { ReclaimSlot(slot); }));
        }

        void Update(float dt) override
        {
            mFrameTimings = {};
            mPresentedFrame = false;
            VkDescriptorSet playerCameraIcon = VK_NULL_HANDLE;
            PublishPresentationMode();
            // GLFW events and raw action states are sampled by InputSystem at
            // the start of Application's frame. Rendering consumes that
            // snapshot and does not poll a second time.
            // Player death effects are advanced by the gameplay owner.
            if (!mEditorAvailable) mState->editor.showEngineUi = false;
            if (mRuntimeUiEnabled && mRuntimeUiController) mRuntimeUiController->SyncGameFlowUi();

#ifndef STEER_PLAYER_ONLY
            if (mEditorAvailable && mInputSystem && !mEditorProjectActions.openProject &&
                mInputSystem->IsActionPressed("ToggleEngineUi") &&
                !mInputSystem->IsActionHeld("ReleaseMouseModifier")) {
                mState->editor.showEngineUi = !mState->editor.showEngineUi;
                EngineUi::ShowToast(mState->editor.showEngineUi ? "[ Engine UI Visible ]" : "[ Engine UI Hidden ]");
            }
#endif

            UpdateMouseCaptureContext();
            imguiRenderer.BeginFrame(mState->editor.showEngineUi, mInputSystem && mInputSystem->IsMouseCaptured());
#ifdef STEER_PLAYER_ONLY
            constexpr bool editorCapturesKeyboard = false;
            {
                // Gameplay and HUD share the entire window with no docking surface.
                mRenderingGameViewport = true;
                const auto* viewport = ImGui::GetMainViewport();
                auto* drawList = ImGui::GetBackgroundDrawList();
                drawList->AddImage((ImTextureID)m_sceneViewportTexId, viewport->Pos,
                    ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y));
                SceneViewport::Set(viewport->Pos, viewport->Size, drawList);
#else
            mState->editor.inputCapturesKeyboard =
                ImGui::GetIO().WantTextInput || ImGui::GetIO().KeyCtrl ||
                ImGui::GetIO().KeyAlt || ImGui::GetIO().KeySuper ||
                (mState->editor.showGameUiEditor && UIEditorWindow::WantsKeyboardCapture()) ||
                ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
            mState->editor.inputCapturesMouse = ImGui::GetIO().WantCaptureMouse ||
                (mState->editor.showGameUiEditor && UIEditorWindow::WantsMouseCapture());
            // Debug shortcuts use the same validated commands as runtime buttons.
            if (mRuntimeUiEnabled && !mState->editor.showEngineUi && !ImGui::GetIO().WantTextInput && mRuntimeUiManager) {
                if (ImGui::IsKeyPressed(ImGuiKey_G, false)) {
                    mRuntimeUiManager->TriggerEvent("ShowGameOver");
                }
                if (ImGui::IsKeyPressed(ImGuiKey_H, false)) {
                    mRuntimeUiManager->TriggerEvent(mState->gameFlow.PendingState() == GameFlowState::Paused
                        ? "ResumeGame" : "PauseGame");
                }
            }


            if (mState->editor.showEngineUi) {
                EngineUi::DrawMainMenuBar(this, mSceneManager, mState->editor, mState->render, mState->capabilities, mAppRunning, mEditorPlayController);
                if (mState->editor.showEngineUi) {
                    EngineUi::DrawEditorWorkspace();
                }
            }

            // The viewport and UI are presented in every flow state.
            {
                const auto& sceneCamera = mState->editor.showEngineUi
                    ? mState->editor.sceneCamera.State() : mState->camera.State();
                glm::mat4 view = glm::inverse(sceneCamera.camera2world);
                const auto canvas = ViewportPixelExtent(false);
                auto gizmoProj = editor_viewport::CanvasProjection(sceneCamera, {canvas.width, canvas.height});
                //3D 场景拖放接收器绘制视口上的拖放目标
                //EngineUi::DrawViewportDropTarget(this, mSceneManager, view, gizmoProj);

                static flecs::entity_t lastSelectedId = 0;
                static uint32_t originalMaterialIdx = 0;

                // debug: 选中更换材质方便观察==============
                //if (mEditorScene.Selection() != lastSelectedId) {
                //    auto& world = mSceneManager->get_world();

                //    // 1. 恢复材质
                //    if (lastSelectedId != 0) {
                //        flecs::entity lastEntity = world.entity(lastSelectedId);
                //        if (lastEntity.is_alive() && lastEntity.has<MaterialComponent>()) {
                //            lastEntity.set<MaterialComponent>({ originalMaterialIdx });
                //        }
                //    }

                //    // 2. 选中高亮
                //    if (mEditorScene.Selection() != 0) {
                //        flecs::entity currentEntity = world.entity(mEditorScene.Selection());
                //        if (currentEntity.is_alive() && currentEntity.has<MaterialComponent>()) {
                //            const MaterialComponent& matComp = currentEntity.get<MaterialComponent>();

                //            
                //            originalMaterialIdx = matComp.materialIndex;

                //            uint32_t highlightIdx = static_cast<uint32_t>(mMaterialDescriptors.size() - 1);
                //            currentEntity.set<MaterialComponent>({ highlightIdx });
                //        }
                //    }
                //    lastSelectedId = mEditorScene.Selection();
                //}
            // debug: 选中更换材质（方便观察==============

                // 获取全局鼠标位置和 Viewport 数据
                EngineUi::DrawSceneViewport(m_sceneViewportTexId, this, mSceneManager, mEditorScene, view, gizmoProj, mEditorScene.Selection(), mState->editor, mState->render);
                if (mState->editor.showEngineUi && mState->editor.isSceneViewportVisible &&
                    mState->editor.showPlayerCameraIcon && mSceneManager)
                    playerCameraIcon = GetContentBrowserThumbnail("Assets/Textures/CameraIcon.png");
                if (mState->editor.showEngineUi) {
                    EngineUi::DrawGameViewport(m_sceneViewportTexId, mState->editor, IsEditorPlaying(),
                        mEditorPlayController && mEditorPlayController->IsPaused(), IsFreeCameraPreview());
                    mRenderingGameViewport = editor_viewport::UpdateRenderViewport(mState->editor);
                    SceneViewport::Set(EngineUi::GetGameViewportPos(), EngineUi::GetGameViewportSize(),
                        EngineUi::GetGameViewportDrawList());
                } else {
                    mRenderingGameViewport = editor_viewport::UpdateRenderViewport(mState->editor);
                    SceneViewport::Set(
                        EngineUi::GetSceneViewportPos(),
                        EngineUi::GetSceneViewportSize(),
                        EngineUi::GetSceneViewportDrawList());
                }
                const ImVec2 vpSize = EngineUi::GetSceneViewportSize();
#endif
                UpdateMouseCaptureContext();
                if (mInputSystem && mState->frame.runGameplay && GameViewportAcceptsInput() &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    mInputSystem->SetMouseCaptured(true);
#ifndef STEER_PLAYER_ONLY
                ImVec2 mousePosAbs = ImGui::GetMousePos();
                ImVec2 vpPos = EngineUi::GetSceneViewportPos();
                //ImVec2 vpSize = EngineUi::GetSceneViewportSize();

                // 计算出鼠标在 3D 画面内部的“局部坐标”
                float localMouseX = mousePosAbs.x - vpPos.x;
                float localMouseY = mousePosAbs.y - vpPos.y;

                //判断鼠标是不是真的悬停在 3D 画面内部
                const bool isMouseInViewport = mState->editor.isSceneViewportHovered &&
                    localMouseX >= 0.0f && localMouseX <= vpSize.x &&
                    localMouseY >= 0.0f && localMouseY <= vpSize.y;
#endif

				
				//game HUD============================
                if ((!mState->editor.showEngineUi || IsEmbeddedGameVisible()) &&
                    mState->frame.flowState == GameFlowState::Playing && mGameContentUiEnabled) {
                    if (mGameHudDraw) mGameHudDraw(mState->hud, SceneViewport::GetPos(), SceneViewport::GetSize());
                }


                // Runtime UI
                ForwardRuntimeUiMouseInput();
                UpdateRuntimeUi(dt);
                RenderRuntimeUi();
#ifndef STEER_PLAYER_ONLY
                DrawRuntimeUiDebugOverlay();


                glm::mat4 viewProj = gizmoProj * view;
                glm::vec3 cameraPos = glm::vec3(glm::inverse(view)[3]); // 提取逆 view 矩阵第 4 列作为位置

                // 给面板加上开关判断：
                if (mState->editor.showEngineUi && mState->editor.showRenderSettings) {
                    EngineUi::DrawRenderSettings(mState->render, mState->renderOverrides, mState->editor, mState->capabilities,
                        mState->renderStats.eyeAdaptation, mSceneScannerEnabled, this);
                }

                if (mState->editor.showEngineUi && mState->editor.showParticlePanel) {
                    EngineUi::DrawParticlePanel(mState->render, mState->editor, this, mEditorScene.Selection());
                }

                if (mState->editor.showEngineUi && mState->editor.showConsole) {
                    EngineUi::DrawConsole(mState->editor);
                }

                if (mState->editor.showEngineUi && mState->editor.showContentBrowser) {
                    EngineUi::DrawContentBrowser(this, mSceneManager, mState->editor);
                }

                if (mState->editor.showEngineUi && (mState->editor.showSceneHierarchy || mState->editor.showEntityInspector)) {
                    EngineUi::DrawSceneHierarchy(this, mSceneManager, mEditorScene, view, gizmoProj, mEditorScene.Selection(), mState->editor);
                }
                //light UI
                if (mState->editor.showEngineUi && mState->editor.showLightPanel) {
                    EngineUi::DrawLightPanel(mSceneManager, mState->editor);
                }
				//camera UI
                if (mState->editor.showEngineUi && mState->editor.showCameraPanel) {
                    EngineUi::DrawCameraPanel(mState->editor.sceneCamera, mState->player.State(), mState->editor);
                }
				//debug UI
                if (mState->editor.showEngineUi && mState->editor.showDebugPanel) {
                    EngineUi::DrawDebugPanel(mState->editor, mState->renderStats, mState->capabilities);
                }
                if (mState->editor.showEngineUi && mState->editor.showFrameGraph) {
                    EngineUi::DrawFrameGraph(mState->editor, mFrameGraph);
                }
                if (mState->editor.showEngineUi && mState->editor.showRuntimeUiDebugPanel) {
                    DrawRuntimeUiDebugPanel();
                }
				//audio UI
                if (mState->editor.showEngineUi && mState->editor.showAudioPanel) {
                    EngineUi::DrawAudioPanel(mState->editor, mAudioSystem);
                }

                // Game UI Editor
                render_system_ui_editor::Draw(mState->editor);

                // mouse capture
                const bool viewportCanPick = isMouseInViewport &&
                    !ImGui::IsAnyItemActive() &&
                    !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                    !ImGuizmo::IsUsing();
                const bool runtimeUiDebugSelectionConsumed =
                    mState->editor.showEngineUi &&
                    !(mState->editor.showGameUiEditor && render_system_ui_editor::WantsMouseCapture()) &&
                    viewportCanPick &&
                    HandleRuntimeUiDebugSelection();

                if (mState->editor.showEngineUi &&
                    !(mState->editor.showGameUiEditor && render_system_ui_editor::WantsMouseCapture()) &&
                    !runtimeUiDebugSelectionConsumed &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                    viewportCanPick)
                {
                    flecs::entity hitEntity = mEditorScene.Pick(
                        localMouseX, localMouseY,  // 传局部鼠标坐标
                        vpSize.x, vpSize.y,        // 传真实的视口大小
                        sceneCamera.camera2world, gizmoProj
                    );

                    if (IsEntityAlive(hitEntity)) {
                        mEditorScene.Selection() = hitEntity.id();
                        mState->editor.activeParticleIndex = -1;
                        engine::EngineUi::LogPrint("[Raycast] Hit Object ID: {}\n", hitEntity.id());
                    }
                    else {
                        engine::EngineUi::LogPrint("[Raycast] Hit Nothing\n");
                        mState->editor.activeParticleIndex = -1;
                        mEditorScene.Selection() = 0;
                    }
                }


                // EngineUi::DrawSceneHierarchy(mSceneManager);
                if (mEditorScene.Selection() != 0 && mSceneManager) {
                    flecs::entity selectedEntity = mEditorScene.SelectedEntity();
                    uint32_t selectedBodyID = JPH::BodyID::cInvalidBodyID;
                    bool hasDebugBody = mEditorScene.TryGetDebugBodyId(mEditorScene.Selection(), selectedBodyID);

                    if (mState->editor.showEngineUi && mState->editor.isSceneViewportVisible && hasDebugBody && (mState->editor.debugSelectionBounds || mState->editor.debugCollisionShapes)) {
                        JPH::TransformedShape ts{};
                        if (!mEditorScene.TryGetDebugShape(mEditorScene.Selection(), ts)) {
                            ts = JPH::TransformedShape{};
                        }

                        if (mState->editor.debugSelectionBounds) {
                            physics_debug::DrawSelectionBounds(mDebugRenderer, ts, glm::vec3(0.0f, 1.0f, 0.0f));
                        }

                        if (mState->editor.debugCollisionShapes) {
                            physics_debug::DrawCollisionShapeWireframe(mDebugRenderer, ts, glm::vec3(1.0f, 0.75f, 0.15f));
                        }
                    }

                }

                // //官方 Demo
                // //imguiRenderer.BuildDemoUI();
                // //===========================UI System================================
#endif
            }
            //保存成功提示
            EngineUi::DrawToast(dt);

#ifndef STEER_PLAYER_ONLY
            const bool editorCapturesKeyboard = mState->editor.showEngineUi &&
                (ImGui::GetIO().WantTextInput || ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyAlt || ImGui::GetIO().KeySuper ||
                 (mState->editor.showGameUiEditor && UIEditorWindow::WantsKeyboardCapture()));
#endif
            if (mInputSystem && mInputSystem->IsActionPressed("Quit")) {
                if (IsEditorPlaying()) mEditorPlayController->RequestStop();
                else glfwSetWindowShouldClose(mWindow.window, GLFW_TRUE);
            }

            if (mDayNightCycleShortcutEnabled && !editorCapturesKeyboard && mInputSystem &&
                !mState->editor.inputCapturesKeyboard && mInputSystem->IsActionPressed("ToggleDayNightCycle")) {
                auto& sky = mState->render.environment.atmosphere;
                if (sky.enabled && sky.useTimeOfDay) {
                    sky.animateTime = !sky.animateTime;
                    // Match the inspector: stopping keeps the live solar time
                    // rather than jumping back to the scene's authored start.
                    if (!sky.animateTime && mState->capabilities.skybox.dynamicSky)
                        sky.timeHours = std::clamp(mState->capabilities.skybox.solarTime,
                            0.f, atmosphere_limits::kMaxHours);
                }
            }

#ifndef STEER_PLAYER_ONLY
            if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("BloomToggle")) {
                mState->render.bloomEnabled = !mState->render.bloomEnabled;
                std::printf("Bloom Effect: %s\n", mState->render.bloomEnabled ? "ON" : "OFF");
            }
            // 【新增】：处理 IBL 开关
            if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("IBLToggle")) {
                mState->render.iblEnabled = !mState->render.iblEnabled;
                std::printf("IBL Reflection: %s\n", mState->render.iblEnabled ? "ON" : "OFF");
            }
            // 【新增】：处理 SSR 开关
            if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("SSRToggle")) {
                mState->render.ssrEnabled = !mState->render.ssrEnabled;
                std::printf("Screen Space Reflection (SSR): %s\n", mState->render.ssrEnabled ? "ON" : "OFF");
            }

            if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("SSAOToggle")) {
                mState->render.ssaoEnabled = !mState->render.ssaoEnabled;
                std::printf("Screen Space Ambient Occlusion (SSAO): %s\n", mState->render.ssaoEnabled ? "ON" : "OFF");
            }
#endif
            if (glfwWindowShouldClose(mWindow.window)) {
                mAppRunning = false;
                //===========================UI System================================
                ImGui::EndFrame(); // 结束 ImGui 帧
                //===========================UI System================================
                return;
            }

            if (mWindow.vsyncEnabled != mState->render.vsyncEnabled) {
                mWindow.vsyncEnabled = mState->render.vsyncEnabled;
                mRecreateSwapchain = true;
            }
            if (mRecreateSwapchain) {
                // We need to destroy several objects, which may still be in use by the GPU
                vkDeviceWaitIdle(mWindow.device);

                // Recreate them
                auto const changes = lut::recreate_swapchain(mWindow);
                if (changes.deferred) {
                    // Keep the recreate request pending while the surface is
                    // unavailable, and balance this frame without GPU work.
                    ImGui::EndFrame();
                    return;
                }

                if (changes.changedFormat) {
                    mPipe = create_triangle_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT, mMsaa.samples);
                    mInstancedPipe = create_instanced_triangle_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT, mMsaa.samples);
                    mPortalSurfacePipe = create_portal_surface_pipeline(mWindow, mPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT, mMsaa.samples);
                    mThumbnailAlphaPipe = create_alpha_pipeline_1_attachment(mWindow, mPipeLayout.handle, VK_FORMAT_R8G8B8A8_UNORM);
                    CreateDebugViewPipelines();
                    mSpeedPostPipe = create_speed_post_pipeline(mWindow, mSpeedPostPipeLayout.handle);
                    mFocusVolumePipe = {};
                    mRestrictedPlayerViewPipe = {};
                    mScanDronePipe = {};
                    mBufferViewPipe = create_speed_post_pipeline(mWindow, mSpeedPostPipeLayout.handle, cfg::kDebugBufferFragShaderPath);
                    mPostProcPipe = create_post_proc_pipeline(mWindow, mPostPipeLayout.handle, mPostLayout.handle);

                    // Recreate (p2_1.1)
                    mVisResolvePipe = create_vis_resolve_pipeline(mWindow, mPostPipeLayout.handle, mPostLayout.handle);
                }

                PublishPresentationMode();
                ResetPerformanceHistory(changes.changedFormat);
                mRecreateSwapchain = false;
                //===========================UI System================================
                ImGui::EndFrame(); // 结束 ImGui 帧
                //===========================UI System================================
                return;
            }

            // Advance to next frame
            bool sceneResourcesIdle = false;
            UpdateViewportOutput(sceneResourcesIdle);
            ConfigureSceneResolution(sceneResourcesIdle);
            ConfigureAntiAliasing(sceneResourcesIdle);
            ConfigureShadowMap(sceneResourcesIdle);
            if (mSceneTargetsDirty && mState->capabilities.dlssActive)
                mDlss.BindInputs(mWindow, mDepthBuffer.view, mTemporalAa.Motion().view);
            if (mLastRenderPath != mState->render.path) {
                ResetPerformanceHistory(); ResetTemporalHistory(); mLastRenderPath = mState->render.path;
            }
            if (mState->render.path == RenderPath::Deferred &&
                (mSceneTargetsDirty || mDeferred.NeedsConfigure(mSceneExtent, mNormalImage.view, mDepthBuffer.view))) {
                WaitForSceneResources(sceneResourcesIdle);
                mDeferred.Configure(mWindow, mAllocator, mPipeLayout.handle, mSkinnedPipeLayout.handle,
                    mSceneLayout.handle, mSsrDescLayout.handle, mNormalImage.view, mDepthBuffer.view, mSceneExtent);
            }
            const bool matchPath = mState->render.path == RenderPath::PathTracing &&
                mState->render.pathTracing.mode == PathTracingMode::SceneMatch;
            const bool hdrComposition = mState->render.path == RenderPath::Deferred ||
                (matchPath && mState->render.pathTracing.debugView == 0 && mState->render.volumetricLighting.enabled);
            if (mSceneTargetsDirty || mComposition.NeedsConfigure(mSceneExtent, mOffscreenImage.view, hdrComposition)) {
                WaitForSceneResources(sceneResourcesIdle);
                const SceneComposition::Views colors{{
                    {mOffscreenImage.image, mOffscreenImage.view}}};
                const SceneComposition::Views bright{{
                    {mBrightImage.image, mBrightImage.view}}};
                mComposition.Configure(mWindow, mAllocator, mSceneLayout.handle, mObjectLayout.handle,
                    mBoneLayout.handle, mDefaultGrayView.handle, colors, bright,
                    {mSsrOutputImage.image, mSsrOutputImage.view}, {mSsaoRawImage.image, mSsaoRawImage.view}, hdrComposition,
                    mSceneExtent);
            }
            // Use one immutable snapshot for allocation, the ray worker,
            // the main composite and the frame graph. Leave the scene intact.
            const auto resolvedGi = ResolveGiLighting(mState->render);
            const auto& probes = resolvedGi.ddgi;
            auto screenGi = resolvedGi.ssgi;
            const bool resetGiTargets = mSceneTargetsDirty;
            const bool rtgiSelected = UsesRtgi(mState->render);
            mSceneTargetsDirty = false;
            mFrameIndex = (mFrameIndex + 1) % mCmdBuffers.size();

            const auto fenceStart = std::chrono::steady_clock::now();
            if (mSlotReady) JoinSlotJob();
            else ReclaimSlot(mFrameIndex);
            mFrameTimings.fenceWaitMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - fenceStart).count();
            if (mModelFrameSubmissions.size() != mCmdBuffers.size())
                mModelFrameSubmissions.resize(mCmdBuffers.size(), 0);
            mGpuStatic.Retire(mFrameIndex);
            mCompletedModelSubmission = std::max(mCompletedModelSubmission, mModelFrameSubmissions[mFrameIndex]);
            CollectModelResources();
            if (const auto gpuMs = mCompletedGpuMs)
                mState->renderStats.performance.AddGpuSample(*gpuMs);

            if (const auto& result = mCompletedPasses) {
                auto& snapshot = mPassGraphs[mFrameIndex];
                if (snapshot) {
                    mProfileHistory.Complete(*snapshot, *result);
                    const bool matchingFrozen = mFrameGraph.frame == snapshot->frame && mFrameGraph.timingState == FrameGraph::TimingState::Pending;
                    if (!mState->editor.freezeFrameGraph || matchingFrozen) mFrameGraph = *snapshot;
                    snapshot.reset();
                }
            }
            const auto acquireStart = std::chrono::steady_clock::now();
            // Acquire next swap chain image
            std::uint32_t imageIndex = 0;
            auto acquireRes = vkAcquireNextImageKHR(
                mWindow.device, mWindow.swapchain,
                std::numeric_limits<std::uint64_t>::max(),
                mImageAvailable[mFrameIndex].handle,
                VK_NULL_HANDLE, &imageIndex);

            mFrameTimings.acquireWaitMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - acquireStart).count();
            if (acquireRes == VK_SUBOPTIMAL_KHR || acquireRes == VK_ERROR_OUT_OF_DATE_KHR) {
                mRecreateSwapchain = true;
                mFrameIndex = (mFrameIndex + mCmdBuffers.size() - 1) % mCmdBuffers.size();
                //===========================UI System================================
                ImGui::EndFrame(); // 结束 ImGui 帧
                //===========================UI System================================
                return;
            }
            if (acquireRes != VK_SUCCESS)
                throw lut::Error("vkAcquireNextImageKHR: {}", lut::to_string(acquireRes));

            // Reset fence
            if (auto res = vkResetFences(mWindow.device, 1,
                &mFrameDone[mFrameIndex].handle); VK_SUCCESS != res)
                throw lut::Error("vkResetFences: {}", lut::to_string(res));

            // --- Toggle Inputs via InputSystem ---
            if (mInputSystem) {
#ifndef STEER_PLAYER_ONLY
                if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("ToggleParticles")) {
                    mState->render.particlesEnabled = !mState->render.particlesEnabled;
                    std::printf("Particles: %s\n", mState->render.particlesEnabled ? "ON" : "OFF");
                }
                if (mState->frame.runSimulationSystems && GameViewportAcceptsGameplayInput() && !editorCapturesKeyboard &&
                    mInputSystem->IsActionPressed("CameraThirdPersonToggle") && mState->camera.ToggleGameplayCamera()) {
                    ResetTemporalHistory();
                    std::printf("Camera: %s\n", mState->camera.State().thirdPersonMode ? "Third Person" : "Free Fly");
                }
#endif
                if (mRuntimeUiEnabled && mInputSystem->IsActionPressed("MenuBack") &&
                    GameViewportAcceptsInput() && !editorCapturesKeyboard && mRuntimeUiManager) {
                    mRuntimeUiManager->TriggerEvent("MenuBack");
                }

#ifndef STEER_PLAYER_ONLY
                if (mEditorAvailable) {
                    // Debug Render Modes
                    if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("Default")) editor_viewport::SelectSceneViewMode(mState->editor, view_mode::Default);
                    if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("DebugMipmap")) editor_viewport::SelectSceneViewMode(mState->editor, view_mode::Mipmaps);
                    if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("DebugDepth")) editor_viewport::SelectSceneViewMode(mState->editor, view_mode::Depth);
                    if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("DebugDerivatives")) editor_viewport::SelectSceneViewMode(mState->editor, view_mode::Derivatives);
                    if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("DebugMosaic")) mState->render.mosaicEnabled = !mState->render.mosaicEnabled;
                    if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("DebugOverdraw")) editor_viewport::SelectSceneViewMode(mState->editor, view_mode::Overdraw);
                    if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("DebugOvershading")) editor_viewport::SelectSceneViewMode(mState->editor, view_mode::Overshading);

                    if (!editorCapturesKeyboard && mInputSystem && mInputSystem->IsActionPressed("PrintCameraPos")) {
                        auto const pos = mState->camera.State().camera2world[3];
                        std::printf("Camera Pos: %.4f, %.4f, %.4f\n", pos.x, pos.y, pos.z);
                    }
                }
#endif
            }
            //

            // Update state
            // Editor and gameplay cameras have independent ownership.
            if (mSceneManager) ApplyGameCameraEdits(mSceneManager->get_world(), mState->camera, mState->player.State());
            const bool visionOwnsZeroKey = mRestrictedPlayerViewAvailable && mState->camera.State().mode == CameraMode::Follow;
            if (visionOwnsZeroKey && mState->frame.runGameplay && mInputSystem &&
                GameViewportAcceptsGameplayInput() && !editorCapturesKeyboard &&
                mInputSystem->IsActionPressed("ToggleRestrictedPlayerView")) {
                mRestrictedPlayerViewEnabled = !mRestrictedPlayerViewEnabled;
            }
            if (mState->editor.showEngineUi) {
                const bool sceneInput = mState->editor.isSceneViewportVisible &&
                    mState->editor.isSceneViewportFocused &&
                    !GameViewportAcceptsInput() && !GameViewportAcceptsPreviewInput() &&
                    !mState->editor.inputCapturesKeyboard &&
                    (mState->editor.isSceneViewportHovered || (mInputSystem && mInputSystem->IsMouseCaptured()));
                if (sceneInput)
                    update_camera(mState->editor.sceneCamera, mState->player.State(), mState->editor, dt, mInputSystem);
            }
            const bool previewCameraInput = GameViewportAcceptsPreviewInput();
            // Only a natural handoff completes inside update_camera. Cancellation
            // and immediate high-speed teleports have already left portal mode.
            const bool cameraAtEntrance = mState->camera.State().portalCameraActive;
            if (mState->frame.runSimulationSystems || previewCameraInput || (!IsEditorPlaying() && mRenderingGameViewport)) {
                EditorState gameRoute;
                gameRoute.showEngineUi = previewCameraInput;
                gameRoute.isSceneViewportHovered = previewCameraInput;
                update_camera(mState->camera, mState->player.State(), gameRoute,
                    mState->frame.runSimulationSystems || previewCameraInput ? dt : 0.0f,
                    (GameViewportAcceptsGameplayInput() || previewCameraInput) && !editorCapturesKeyboard ? mInputSystem : nullptr,
                    !visionOwnsZeroKey);
            }
            const bool cameraHandedOff = cameraAtEntrance && !mState->camera.State().portalCameraActive;
            if (mSceneManager) {
                if (previewCameraInput) RecordGameCameraPreview(mSceneManager->get_world(), mState->camera);
                PublishGameCameraPose(mSceneManager->get_world(), mState->camera);
            }

            //// Prepare data for this frame
            //glsl::SceneUniform sceneUniforms{};
            //update_scene_uniforms(sceneUniforms,
            //    mWindow.swapchainExtent.width,
            //    mWindow.swapchainExtent.height,
            //    *mState);
            // Prepare data for this frame
            glsl::SceneUniform sceneUniforms{};

			//重新获取一次 UI 视口尺寸//re-fetch UI viewport size
         
            const auto projectionExtent = ViewportPixelExtent(mRenderingGameViewport);
            const uint32_t finalWidth = projectionExtent.width;
            const uint32_t finalHeight = projectionExtent.height;
            const int frameRenderMode = ActiveRenderMode();
            if (mLastFrameRenderMode != frameRenderMode || mLastFrameRenderedGame != mRenderingGameViewport) {
                // Do not average the diagnostic camera/pass and Game rendering together.
                ResetPerformanceHistory();
                ResetEyeAdaptation();
                mLastFrameRenderMode = frameRenderMode;
                mLastFrameRenderedGame = mRenderingGameViewport;
            }
            // 【关键修复】：调用函数！
            const CameraState& renderCamera = RenderCameraState();
            update_scene_uniforms(
                sceneUniforms,
                finalWidth,
                finalHeight,
                renderCamera, frameRenderMode
            );
            const bool renderingGameCamera = !mState->editor.showEngineUi || mRenderingGameViewport;
            const bool defaultMode = frameRenderMode == view_mode::Default;
            const bool gameSession = (!mState->editor.showEngineUi || IsEditorPlaying()) &&
                (mState->frame.flowState == GameFlowState::Playing || mState->frame.flowState == GameFlowState::Paused);
            const bool restrictedPlayerView = mRestrictedPlayerViewEnabled && renderingGameCamera && defaultMode &&
                gameSession && renderCamera.mode == CameraMode::Follow;
            const bool volumeLens = renderingGameCamera && defaultMode && gameSession &&
                !restrictedPlayerView && mFocusVolume.centerAndStrength.w > 0.0f;
            if (renderingGameCamera && renderCamera.mode == CameraMode::Follow) {
                constexpr float kOcclusionOuterRadius = 8.0f;
                sceneUniforms.occlusionTargetAndRadius = glm::vec4(
                    renderCamera.OcclusionTarget(mState->player.State().position, mState->player.State().bikeScale), kOcclusionOuterRadius);
            }
            const glm::mat4 portalShardClipFromWorld = sceneUniforms.projCam;

#ifndef STEER_PLAYER_ONLY
            if (mState->editor.showEngineUi && !mRenderingGameViewport && mSceneManager) {
                const auto& playerCamera = mState->camera.PlayerCameraState();
                const auto gameExtent = ViewportPixelExtent(true);
                const editor_camera_gizmo::CameraView cameraView{
                    playerCamera.camera2world, playerCamera.cameraFov,
                    float(gameExtent.width) / float(gameExtent.height), playerCamera.nearPlane, playerCamera.farPlane
                };
                // ImGui has top-down pixels; the overlay projects with an unflipped
                // RH_ZO lens and converts NDC Y to screen Y exactly once.
                glm::mat4 overlayProjection = sceneUniforms.projection;
                overlayProjection[1][1] *= -1.0f;
                EngineUi::DrawPlayerCameraGizmo(playerCameraIcon, cameraView,
                    overlayProjection * sceneUniforms.camera, mState->editor,
                    FindGameCameraEntity(mSceneManager->get_world()).id(), &mEditorScene.Selection(),
                    !mInputSystem || !mInputSystem->IsMouseCaptured());
            }

#endif
            // 【新增】：将 IBL 状态同步给 Shader
            sceneUniforms.iblEnabled = mState->renderOverrides.IblEnabled(mState->render) ? 1 : 0;
            sceneUniforms.environment = MakeEnvironmentParameters(mState->render.environment);
            //frustum culling: keep separate smoothed FPS samples for culling ON vs OFF.
            if (dt > 0.0001f) {
                float currentFps = 1.0f / dt;
                auto smoothFrustumFpsSample = [](float currentSample, float latestSample) {
                    return currentSample <= 0.0f ? latestSample : currentSample + (latestSample - currentSample) * 0.1f;
                    };

                if (mState->render.frustumCullingEnabled) {
                    mState->renderStats.frustumCullingOnFps = smoothFrustumFpsSample(mState->renderStats.frustumCullingOnFps, currentFps);
                }
                else {
                    mState->renderStats.frustumCullingOffFps = smoothFrustumFpsSample(mState->renderStats.frustumCullingOffFps, currentFps);
                }
            }

            VkPipeline  currentOpaque = mPipe.handle;
            auto const* currentDescs = &mMaterialDescriptors;

            // Debug modes use a dedicated single-color pass, including skinned meshes.
            const bool debugView = view_mode::IsGeometry(ActiveRenderMode());
            VkPipeline currentSkinned = mSkinnedPipe.handle;
            if (debugView) {
                const size_t index = static_cast<size_t>(ActiveRenderMode());
                currentOpaque = mDebugViewPipes[index].handle;
                currentSkinned = mSkinnedDebugViewPipes[index].handle;
                if (ActiveRenderMode() == view_mode::Mipmaps) currentDescs = &mDebugMaterialDescriptors;
            }
            const VkClearColorValue clearColor = { 0.1f, 0.1f, 0.1f, 1.f };

            //================  particle system===================================================

            if (mState->render.particlesEnabled && mState->frame.runSimulationSystems) {
                for (const auto& ps : allParticles) {
                    if (!ps->config.isVisible) continue;
                    ps->update(dt, ps->config.emitterPos);
                    ps->upload(mAllocator);
                    ps->uploadDebug(mAllocator, ps->config.emitterPos);
                }
            }

            // update mosaic ubo
            {
                glsl::MosaicUniform mu{ mState->render.mosaicEnabled ? 1 : 0, {} };
                void* ptr;
                vmaMapMemory(mAllocator.allocator, mMosaicUBOs[mFrameIndex].allocation, &ptr);
                std::memcpy(ptr, &mu, sizeof(mu));
                vmaUnmapMemory(mAllocator.allocator, mMosaicUBOs[mFrameIndex].allocation);
            }

            ImageAndView colorTarget = { mWindow.swapImages[imageIndex], mWindow.swapViews[imageIndex] };
            ImageAndView depthTarget = { mDepthBuffer.image, mDepthBuffer.view };

            ImageAndView finalSceneTarget = { mFinalScene.image, mFinalScene.view };
            // =========================================================
            //UI system 拖拽
            // =========================================================
            // 1. 获取正常场景里的所有实体渲染批次
            const bool cullingEnabled = mState->render.frustumCullingEnabled;
            const float cullingPadding = mState->render.frustumCullingPadding;
            const bool jittered = mState->render.taaEnabled || mState->capabilities.dlssActive;
            const glm::vec2 cullingMargin = jittered
                ? 1.0f / glm::vec2(mSceneExtent.width, mSceneExtent.height) : glm::vec2(0.0f);
            const glm::vec3 camPosWorld(sceneUniforms.cameraPos);
            const bool portalEnabledForFrame = editor_viewport::PortalsEnabled(mState->editor, mRenderingGameViewport, mPortalEnabled);
            const bool portal2EnabledForFrame = editor_viewport::PortalsEnabled(mState->editor, mRenderingGameViewport, mPortal2Enabled);
            const auto portalAperture = portalEnabledForFrame
                ? ProjectPortalAperture(mPortalSurfaceTransform, sceneUniforms) : std::nullopt;
            const auto portal2Aperture = portal2EnabledForFrame
                ? ProjectPortalAperture(mPortal2SurfaceTransform, sceneUniforms) : std::nullopt;
            const auto headlightId = restrictedPlayerView && mSceneManager && !mRestrictedHeadlightPath.empty()
                ? mSceneManager->find_entity(mRestrictedHeadlightPath.c_str()).id() : uint64_t{0};
            auto lighting = mSceneManager ? mSceneManager->GetLightingData(headlightId) : SceneLightingData{};
            auto& environment = mState->render.environment;
            auto& skyStatus = mState->capabilities.skybox;
            const bool skyPaused = (mEditorPlayController && mEditorPlayController->IsPaused()) ||
                mState->frame.flowState == GameFlowState::Paused;
            const auto liveSky = mAtmosphereClock.Advance(environment.atmosphere, skyPaused ? 0.f : dt,
                lighting.directional.entityId ? glm::vec3(lighting.directional.light.position) : glm::vec3(0.f),
                camPosWorld, IsEditorPlaying());
            const bool wasDynamic = mSkyEnvironment.Current().skySnapshot.sun.w > 0.f;
            if (mSkyEnvironment.Update(SkyBindings(), mSkyboxPath, environment, mState->editor.skyboxReloadSequence,
                mLastModelSubmission, mCompletedModelSubmission, skyStatus, liveSky)) {
                mSceneDescriptors = mSkyEnvironment.Current().scene;
                mPathTracer.ResetHistory();
                // A new filtered snapshot of a running sky is continuous motion.
                if (!wasDynamic || !skyStatus.dynamicSky) {
                    mTemporalAa.ResetHistory();
                    for (auto& portal : mPortalTemporal) portal.ResetHistory();
                    mBloom.ResetHistory();
                    ResetEyeAdaptation();
                }
            }
            const auto skyViews = mSkyEnvironment.Current();
            if (skyStatus.dynamicSky) {
                sceneUniforms.atmosphere = liveSky.Dynamic() ? liveSky.atmosphere : skyViews.skySnapshot;
                sceneUniforms.environment.scalesRotation.w = 0.f;
                ApplyAtmosphereSun(lighting, sceneUniforms.atmosphere);
                skyStatus.solarTime = float(mAtmosphereClock.hour);
                skyStatus.sunElevation = glm::degrees(std::asin(glm::clamp(sceneUniforms.atmosphere.sun.y, -1.f, 1.f)));
            }
            sceneUniforms.lightCount = static_cast<uint32_t>(std::min(lighting.lights.size(), std::size(sceneUniforms.lights)));
            std::copy_n(lighting.lights.begin(), sceneUniforms.lightCount, sceneUniforms.lights);
            // --- 【新增】：为车头灯计算独有的 Shadow 矩阵，并塞进第 4 个槽位 (索引 3) ---
            std::optional<Frustum> spotlightFrustum;
            for (size_t i = 0; i < sceneUniforms.lightCount; ++i) {
                if (sceneUniforms.lights[i].params.w == 2.0f) {
                    // 我们之前把 outerCutOff 的 cos 值存在了 params.y，现在反算回角度
                    float outerCutOff = glm::degrees(glm::acos(sceneUniforms.lights[i].params.y));

                    sceneUniforms.lightVP[3] = engine::compute_spotlight_matrix(
                        glm::vec3(sceneUniforms.lights[i].position), // 光源位置
                        glm::vec3(sceneUniforms.lights[i].direction), // 光源朝向
                        outerCutOff,                                 // 外锥角
                        sceneUniforms.lights[i].direction.w          // 范围 (Range)
                    );
                    spotlightFrustum = BuildFrustum(sceneUniforms.lightVP[3]);
                    break; // 假设场景目前只有一个车灯投射阴影
                }
            }
            // Draw scene-provided debug geometry without evaluating gameplay.
            const auto& directionalLight = lighting.directional;
            update_directional_shadows(sceneUniforms, directionalLight,
                RenderCameraState().nearPlane, RenderCameraState().farPlane, mShadowMap.resolution);
            // The shadow setup publishes the selected world-space primary light
            // after the solar clock has optionally overridden the authored source.
            const auto& sunSettings = environment.sun;
            sceneUniforms.sunDisk = {glm::radians(0.5f * sunSettings.diameterDegrees),
                sunSettings.diskEnabled ? sunSettings.diskIntensity : 0.f, sunSettings.diskEnabled ? sunSettings.haloIntensity : 0.f, 0.f};
#ifdef STEER_PLAYER_ONLY
            constexpr bool editorBackdrop = false;
#else
            if (mState->editor.showEngineUi && !mRenderingGameViewport && mSceneDebugDraw) mSceneDebugDraw(mDebugRenderer);
            const bool editorBackdrop = mState->editor.showEngineUi && !mRenderingGameViewport &&
                mState->editor.editorViewportBackdrop &&
                !mState->editor.editorViewportSkybox &&
                mState->editor.renderMode == 0;
            if (mState->editor.showEngineUi && !mRenderingGameViewport && mState->editor.editorViewportGrid && ActiveRenderMode() == 0) {
                // A world-space XZ grid: scene depth occludes it like other editor helpers.
                // Scale by camera height to keep the line count bounded while zooming out.
                const float step = std::pow(10.0f, std::floor(std::log10(std::max(std::abs(camPosWorld.y) * 0.25f, 1.0f))));
                const float centerX = std::floor(camPosWorld.x / step) * step;
                const float centerZ = std::floor(camPosWorld.z / step) * step;
                const float radius = 20.0f * step;
                for (int i = -20; i <= 20; ++i) {
                    const float x = centerX + i * step;
                    const float z = centerZ + i * step;
                    const auto lineColor = [step](float coordinate) {
                        const bool major = std::abs(std::remainder(coordinate / step, 5.0f)) < 0.01f;
                        const ImVec4 color = editor_theme::Mix(editor_theme::kViewport, editor_theme::kMuted, major ? 0.28f : 0.14f);
                        return glm::vec3(color.x, color.y, color.z);
                    };
                    mDebugRenderer.DrawLine({ x, 0.01f, centerZ - radius }, { x, 0.01f, centerZ + radius }, lineColor(x));
                    mDebugRenderer.DrawLine({ centerX - radius, 0.01f, z }, { centerX + radius, 0.01f, z }, lineColor(z));
                }
            }
#endif
            // 1. 在提交命令前，把这一帧收集的线上传到 GPU
            mDebugRenderer.Upload(mAllocator);

            const auto& reflections = mState->render.reflections;
            auto contacts = mState->render.contactShadows;
            const bool deferredRays = defaultMode && !restrictedPlayerView && mWindow.rayQueryEnabled &&
                mState->render.path == RenderPath::Deferred;
            const bool pathSelected = mState->render.path == RenderPath::PathTracing;
            const bool requestPath = pathSelected && defaultMode && !restrictedPlayerView &&
                mState->editor.rayQueryView == RayQueryView::Off;
            // The same primary light and shadow strength drive CSM and contacts,
            // including time-of-day changes. A disabled sun incurs no extra AS work.
            const auto& sun = sceneUniforms.lights[0];
            const bool shadowedSun = sceneUniforms.lightCount > 0 && sun.position.w == 0.f && sun.params.w == 1.f &&
                sun.color.a > 0.f && sceneUniforms.directionalShadow.raster.z >= 0.5f &&
                sceneUniforms.directionalShadow.sampling.w > 0.f && sceneUniforms.cascadeSplits.z > 0.f;
            contacts.maxDistance = std::min(contacts.maxDistance, sceneUniforms.cascadeSplits.z);
            const bool requestContacts = mDeferred.RequestContacts(deferredRays &&
                mState->editor.rayQueryView == RayQueryView::Off && contacts.mode == DirectionalShadowMode::Hybrid &&
                shadowedSun && contacts.strength > 0.f);
            const bool ddgiSelected = defaultMode && !restrictedPlayerView && UsesDdgi(mState->render);
            const bool requestDdgi = ddgiSelected && mState->editor.rayQueryView == RayQueryView::Off;
            // The diagnostic ray view pauses lighting but still needs the
            // selected character geometry for inspection.
            const auto& localDi = mState->render;
            const bool localCasters = deferredRays && lighting.localShadowMask && localDi.independentEmitters &&
                localDi.unifiedDi && localDi.adaptiveUnifiedDi && localDi.enhancedEmitterDi &&
                localDi.stableEmitterDi && localDi.localSpecularVisibility;
            const bool useRaySkins = requestPath || localCasters || (requestContacts && contacts.skinned) ||
                (deferredRays && ddgiSelected && probes.skinnedOcclusion) ||
                (deferredRays && rtgiSelected && mState->render.rtgi.UsesSkins()) ||
                (deferredRays && reflections.skinned && mState->render.ssrEnabled && reflections.mode != ReflectionMode::Ssr);
            std::vector<RenderBatch> skinnedBatches, raySkins;
            std::vector<glm::mat4> temporalBones;
            uint64_t portalShadowSkinFingerprint = 0;
            const auto& boneFrame = mBoneFrames[mFrameIndex];
            if (mSceneManager && boneFrame.buffer.buffer != VK_NULL_HANDLE) {
                void* ptr;
                if (const auto result = vmaMapMemory(mAllocator.allocator, boneFrame.buffer.allocation, &ptr); result != VK_SUCCESS)
                    throw lut::Error("Unable to map the bone buffer: {}", lut::to_string(result));
                size_t boneCount = 0;
                skinnedBatches = mSceneRenderer.BuildSkinned(
                    static_cast<glm::mat4*>(ptr), kMaxBoneMatrices, boneCount);
                // The lighting worker may overlap the portal clone pass. Take
                // only original, unculled draws, before checkpoint replicas.
                if (useRaySkins) raySkins = skinnedBatches;
                if (!mCheckpointReplica.skinned.empty() && boneCount <= kMaxBoneMatrices &&
                    mCheckpointReplica.bones.size() <= kMaxBoneMatrices - boneCount) {
                    auto* matrices = static_cast<glm::mat4*>(ptr);
                    std::copy(mCheckpointReplica.bones.begin(), mCheckpointReplica.bones.end(), matrices + boneCount);
                    for (auto batch : mCheckpointReplica.skinned) {
                        batch.boneBaseIndex += static_cast<uint32_t>(boneCount);
                        skinnedBatches.push_back(batch);
                    }
                    boneCount += mCheckpointReplica.bones.size();
                }
                if ((mPortalEnabled || mPortal2Enabled) && !skinnedBatches.empty()) {
                    ProfileHash pose;
                    pose.Bytes(ptr, std::min(boneCount, kMaxBoneMatrices) * sizeof(glm::mat4));
                    portalShadowSkinFingerprint = pose.value;
                }
                if ((!raySkins.empty() || mState->render.taaEnabled || UsesScreenSpaceGi(mState->render) || UsesRtgi(mState->render) ||
                    sceneUniforms.directionalShadow.raster.z >= 0.5f ||
                    mForceFrameGraphCapture || mState->editor.showFrameGraph) && ActiveRenderMode() == view_mode::Default) {
                    const auto* matrices = static_cast<const glm::mat4*>(ptr);
                    temporalBones.assign(matrices, matrices + std::min(boneCount, kMaxBoneMatrices));
                }
                const auto written = std::min(boneCount, kMaxBoneMatrices) * sizeof(glm::mat4);
                const auto flushed = vmaFlushAllocation(mAllocator.allocator, boneFrame.buffer.allocation, 0, written);
                vmaUnmapMemory(mAllocator.allocator, boneFrame.buffer.allocation);
                if (flushed != VK_SUCCESS)
                    throw lut::Error("Unable to flush the bone buffer: {}", lut::to_string(flushed));
            }

            auto portalTransition = mState->effects.portalTransition;
            portalTransition.active = portalTransition.active && mPortalPreviewPairLinked;
            const bool portalVisibleForFrame = portalAperture.has_value();
            const bool portal2VisibleForFrame = portal2Aperture.has_value();
            glsl::SceneUniform portalSceneUniform = portalVisibleForFrame
                ? BuildPortalSceneUniform(sceneUniforms, finalWidth, finalHeight) : sceneUniforms;
            glsl::SceneUniform portal2SceneUniform = portal2VisibleForFrame
                ? BuildPortal2SceneUniform(sceneUniforms, finalWidth, finalHeight) : sceneUniforms;
            // As the rider approaches, the headlight beam already reaches the
            // street through the gate. Transfer only rider-attached lights,
            // leaving the real scene lights and shared shadow render untouched.
            if (mPortalPreviewPairLinked && mSceneManager && mState->effects.subjectEntityId) {
                if (portalVisibleForFrame)
                    ProjectRiderLights(portalSceneUniform, lighting, mPortalSurfaceTransform, mPortal2SurfaceTransform);
                if (portal2VisibleForFrame)
                    ProjectRiderLights(portal2SceneUniform, lighting, mPortal2SurfaceTransform, mPortalSurfaceTransform);
            }
            const bool crossingForShadows = portalTransition.active || RenderCameraState().portalCameraActive;
            const uint32_t cacheResolution = PortalShadowCacheResolution(mShadowMap.resolution);
            const auto fitPortalShadows = [&](glsl::SceneUniform& uniform, uint32_t resolution) {
                update_directional_shadows(uniform, directionalLight, RenderCameraState().nearPlane,
                    RenderCameraState().farPlane, mShadowMap.resolution, resolution);
            };
            PortalDirectionalShadowPass portalShadowPass{};
            SunShadowStatistics sunStats{};
            portalShadowPass.stats = &sunStats;
            portalShadowPass.resourceRevision = mModelUploads;
            portalShadowPass.skinFingerprint = portalShadowSkinFingerprint;
            portalShadowPass.lightEntityId = directionalLight.entityId;
            const auto preparePortalShadows = [&](size_t slot, const std::optional<glm::vec4>& aperture,
                glsl::SceneUniform& camera) {
                auto& resolution = mPortalShadowResolutions[slot];
                if (!aperture) {
                    resolution = 0;
                    return;
                }
                const auto span = glm::vec2(aperture->z, aperture->w) - glm::vec2(*aperture);
                resolution = std::min(mShadowMap.resolution,
                    ChoosePortalShadowResolution(std::max(span.x, span.y), resolution, crossingForShadows));
                fitPortalShadows(camera, resolution);
                const VkExtent2D cacheExtent{cacheResolution, cacheResolution};
                if (resolution > cacheExtent.width || camera.directionalShadow.raster.z < 0.5f) return;
                auto& cache = mPortalFarShadowImages[slot];
                if (!cache.image) cache = create_depth_buffer(mWindow, mAllocator, cacheExtent,
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
                portalShadowPass.roots[slot] = {cache.image, &mPortalFarShadowHistories[slot], &mPortalFarShadowInitialized[slot]};
            };
            preparePortalShadows(0, portalAperture, portalSceneUniform);
            preparePortalShadows(1, portal2Aperture, portal2SceneUniform);
            // The main view can show one nested layer. Each nested view must
            // intersect the area that will actually be sampled by its parent.
            std::array<float, 2> scratchCoverage{};
            const auto buildNestedViews = [&](const std::optional<glm::vec4>& parentAperture,
                const glsl::SceneUniform& parentCamera) {
                PortalNestedViews views;
                if (!mPortalPreviewPairLinked || !parentAperture) return views;
                const glm::mat4* surfaces[]{&mPortalSurfaceTransform, &mPortal2SurfaceTransform};
                const bool enabled[]{portalEnabledForFrame, portal2EnabledForFrame};
                const float fovs[]{mPortalCameraFovDegrees, mPortal2CameraFovDegrees};
                constexpr float kMinRecursiveArea = 16.0f * 16.0f;
                constexpr float kMinRecursiveSpan = 4.0f;
                for (size_t i = 0; i < views.size(); ++i) {
                    if (!enabled[i]) continue;
                    const auto aperture = ProjectPortalAperture(*surfaces[i], parentCamera);
                    if (!aperture) continue;
                    const glm::vec2 min = glm::max(glm::vec2(*parentAperture), glm::vec2(*aperture));
                    const glm::vec2 max = glm::min(glm::vec2(parentAperture->z, parentAperture->w),
                        glm::vec2(aperture->z, aperture->w));
                    const glm::vec2 span = max - min;
                    const glm::vec2 pixels = span * glm::vec2(finalWidth, finalHeight);
                    if (pixels.x < kMinRecursiveSpan || pixels.y < kMinRecursiveSpan ||
                        pixels.x * pixels.y < kMinRecursiveArea) continue;
                    scratchCoverage[i] = std::max({scratchCoverage[i], span.x, span.y});
                    const auto& destination = *surfaces[1 - i];
                    const auto cameraWorld = BuildLinkedPortalCameraWorldFromCamera(*surfaces[i], destination,
                        glm::inverse(parentCamera.camera));
                    auto camera = BuildPortalSceneUniformForCameraTransform(
                        sceneUniforms, finalWidth, finalHeight, cameraWorld, LivePortalFovDegrees(fovs[i]));
                    camera.portalClipPlane = BuildPortalClipPlane(destination);
                    fitPortalShadows(camera, std::min(cacheResolution,
                        ChoosePortalShadowResolution(std::max(span.x, span.y), 0, crossingForShadows)));
                    views[i] = PortalNestedView{camera, {}, glm::vec4(min, max)};
                }
                return views;
            };
            auto portalNestedViews = buildNestedViews(portalAperture, portalSceneUniform);
            auto portal2NestedViews = buildNestedViews(portal2Aperture, portal2SceneUniform);

            GpuStaticDraw* gpuStatic = nullptr;
            auto& stats = mState->renderStats;
            stats.clusterStream = {};
            stats.gpuLodGroups = stats.gpuLodDraws = stats.gpuLodTriangles = 0;
            stats.gpuTasks = stats.gpuCulled = stats.gpuOccluded = stats.gpuDraws = stats.gpuTriangles = 0;
            const HlodFrame* hlod = nullptr;
            auto& finalBatches = mVisibleBatches;
            auto& shadowBatches = mShadowBatches;
            finalBatches.clear();
            shadowBatches.clear();
            const std::vector<RenderBatch> emptyCandidates;
            const RigidBatchChanges emptyChanges;
            const auto& rigidCandidates = mSceneManager ? mSceneManager->PrepareRigidRenderCandidates() : emptyCandidates;
            // Linked cameras share an atlas but have different receiver volumes.
            // Keep their full source list, as well as editor drag previews.
            const bool indexedSun = rigidCandidates.size() >= 128 && sceneUniforms.directionalShadow.raster.z >= 0.5f &&
                !portalVisibleForFrame && !portal2VisibleForFrame && m_previewModelPath.empty();
            const glm::mat4 profileProjection = sceneUniforms.projection;
            const bool dlssActive = mState->capabilities.dlssActive;
            const auto rayView = defaultMode && !restrictedPlayerView
                ? mState->editor.rayQueryView : RayQueryView::Off;
            const bool requestReflections = defaultMode && !restrictedPlayerView && rayView == RayQueryView::Off &&
                mState->render.path == RenderPath::Deferred && mState->render.ssrEnabled &&
                reflections.mode != ReflectionMode::Ssr;
            const bool requestRtgi = rtgiSelected && defaultMode && !restrictedPlayerView && rayView == RayQueryView::Off;
            const bool requestEmitters = deferredRays && rayView == RayQueryView::Off &&
                mState->render.independentEmitters;
            const bool requestRayLighting = requestPath || requestEmitters || requestDdgi || requestRtgi || requestReflections || requestContacts;
            std::uint64_t rayPlayer = 0;
            if (!raySkins.empty() && !mRestrictedPlayerPath.empty()) {
                const auto player = mSceneManager->find_entity(mRestrictedPlayerPath.c_str());
                if (IsEntityAlive(player)) rayPlayer = player.id();
            }
            const RayQueryScene::Skins skinInputs{raySkins, temporalBones, boneFrame.address, rayPlayer,
                static_cast<std::uint32_t>(std::clamp(reflections.skinnedBudget, ReflectionSettings::kMinSkinTriangles,
                    ReflectionSettings::kMaxSkinTriangles)), reflections.refitTlas, requestPath || (requestReflections && reflections.skinned)};
            bool pathActive = false;
            const auto& rigidChanges = mSceneManager ? mSceneManager->RigidChanges() : emptyChanges;
            bool rayQueryActive = false, ddgiActive = false, rtgiActive = false, reflectionsActive = false;
            bool cacheActive = false, emittersActive = false;
            const auto cacheSettings = ResolveRtgiCache(mState->render);
            // Visibility and lighting read the same immutable candidates. The worker
            // owns ray-query and DDGI state until we join before composing the view.
            const auto prepareLighting = [&](const glsl::SceneUniform& lightingUniforms) {
                rayQueryActive = mRayQueryScene.Prepare(mWindow, mAllocator, mFrameIndex,
                    mCmdBuffers.size(), mRayQueryGeometry, rigidCandidates, mModel.materials,
                    dlssActive ? mDlss.OutputExtent() : mSceneExtent, rayView,
                    profileProjection * lightingUniforms.camera, camPosWorld, mState->capabilities.rayQuery, requestRayLighting,
                    rigidChanges, mRayQueryGeneration, skinInputs, requestPath || mState->render.rayAlphaTest, mRayAlphaMaps, lighting.exclusion);
                auto& caps = mState->capabilities;
                DdgiRenderer::Inputs ddgiInputs{};
                if ((requestDdgi || requestEmitters || requestRtgi) && rayQueryActive) {
                    ddgiInputs = {{mDepthBuffer.image, mDepthBuffer.view}, {mNormalImage.image, mNormalImage.view},
                        {mBrightImage.image, mBrightImage.view}, mDeferred.Albedo(), mDeferred.EmissiveMetallic(),
                        {mOffscreenImage.image, mOffscreenImage.view},
                        {mSsaoRawImage.image, mSsaoRawImage.view}, mDeferred.Material(),
                        skyViews.irradiance, skyViews.cube, skyViews.sampler, skyViews.skySnapshot,
                        glm::vec3(lightingUniforms.cameraPos)};
                    // A rider can orbit the camera without moving the bike. Do not
                    // scroll the light field or move its transition across the track.
                    if (renderingGameCamera && gameSession && renderCamera.mode == CameraMode::Follow &&
                        !renderCamera.portalCameraActive)
                        ddgiInputs.nearFocus = mState->player.State().position;
                }
                const auto& render = mState->render;
                emittersActive = mEmitters.Prepare(mWindow, mAllocator, mFrameIndex, mCmdBuffers.size(),
                    requestEmitters && rayQueryActive ? &mRayQueryScene : nullptr, render,
                    lighting.localShadowMask, requestDdgi || requestRtgi,
                    mState->editor.ddgiResetSequence, lightingUniforms, mSceneExtent, ddgiInputs,
                    mRayQueryGeometry, mModel, mDdgiTextures, caps.emitters);
                ddgiInputs.emitters = mEmitters.Table();
                rtgiActive = mRtgi.Prepare(mWindow, mAllocator, mFrameIndex, mCmdBuffers.size(), requestRtgi,
                    requestRtgi && rayQueryActive ? &mRayQueryScene : nullptr, render.rtgi,
                    {mDepthBuffer.view, mNormalImage.view, mBrightImage.view, mSceneLayout.handle, ddgiInputs.emitters,
                        lighting.localShadowMask, {lightingUniforms.lights, lightingUniforms.lightCount}},
                    mSceneExtent, mRayQueryGeometry, mModel, mDdgiTextures, caps.rtgi);
                const bool requestCache = rtgiActive && cacheSettings.enabled;
                const bool cacheReady = requestCache &&
                    mRtgi.PrepareCache(mWindow, mSceneLayout.handle, mFrameIndex, ddgiInputs, caps.rtgi.cache);
                if (cacheReady) caps.ddgi = {};
                const bool probesReady = mDdgi.Prepare(mWindow, mAllocator, mFrameIndex, mCmdBuffers.size(),
                    (requestDdgi || cacheReady) && rayQueryActive ? &mRayQueryScene : nullptr, caps.rayQuery,
                    cacheReady ? cacheSettings : probes, mState->editor.ddgiResetSequence, lightingUniforms,
                    mSceneExtent, ddgiInputs, mRayQueryGeometry, mModel, mDdgiTextures,
                    cacheReady ? caps.rtgi.cache : caps.ddgi);
                ddgiActive = requestDdgi && probesReady;
                cacheActive = cacheReady && probesReady;
                if (cacheActive) {
                    mRtgi.BindCache(mWindow.device, mFrameIndex, mDdgi);
                    if (render.rtgi.cacheOnly && !render.rtgi.Hybrid()) caps.rtgi.emitterRayBudget = 0;
                }
                RayReflections::Inputs targets{};
                if (requestPath && rayQueryActive) {
                    targets.textures = mModelTextureViews;
                    targets.textureSampler = mDefaultSampler.handle;
                    targets.dummyTexture = mDefaultGrayView.handle;
                }
                pathActive = mPathTracer.Prepare(mWindow, mAllocator, mFrameIndex, mCmdBuffers.size(),
                    requestPath && rayQueryActive ? &mRayQueryScene : nullptr, render, mSceneLayout.handle, mSkyboxDescLayout.handle,
                    mSceneExtent, targets, mRayQueryGeometry, mModel, mDdgiTextures, caps.pathTracing);
                if (pathSelected && !pathActive && caps.pathTracing.message.empty())
                    caps.pathTracing.message = !requestPath ? "Path tracing requires the default view." :
                        "Path tracing unavailable. Using Forward. " + caps.rayQuery.message;
                if (requestReflections && rayQueryActive) {
                    targets = {{mDepthBuffer.image, mDepthBuffer.view}, {mNormalImage.image, mNormalImage.view},
                        mDeferred.Albedo(), mDeferred.EmissiveMetallic(), mDeferred.Material(), ddgiActive ? &mDdgi : nullptr,
                        mModelTextureViews, mDefaultSampler.handle, mDefaultGrayView.handle};
                }
                reflectionsActive = mRayReflections.Prepare(mWindow, mAllocator, mFrameIndex, mCmdBuffers.size(),
                    requestReflections && rayQueryActive ? &mRayQueryScene : nullptr, reflections, mSceneLayout.handle,
                    mSceneExtent, targets, mRayQueryGeometry, mModel, mDdgiTextures, mState->capabilities.reflections);
            };
            static const bool allowThreading = [] {
                const char* disable = std::getenv("STEER_DISABLE_RENDER_THREAD");
                return std::thread::hardware_concurrency() >= 4 && !(disable && *disable == '1');
            }();
            mThreadedFrame = allowThreading && rigidCandidates.size() >= 1024 && mRenderWorker.TryStart();
            const bool parallelLighting = mThreadedFrame && mWindow.rayQueryEnabled &&
                (requestRayLighting || rayView != RayQueryView::Off);
            auto lightingJob = parallelLighting
                ? mRenderWorker.Dispatch([&, uniforms = sceneUniforms] { prepareLighting(uniforms); })
                : RenderWorker::Ticket{};
            // Keep emitter IDs available for SSGI, including a possible fallback.
            // The lighting worker has not finished resolving the actual index yet.
            const bool preserveEmitters = mState->render.independentEmitters && UsesScreenSpaceGi(mState->render);
            if (mSceneManager) {
                if (mState->render.hlodEnabled) {
                    // One shared selection keeps geometry and shadows consistent
                    // while the camera moves from the entrance to the exit.
                    std::array<glm::vec3, 2 + 2 * std::tuple_size_v<PortalNestedViews>> portalEyes;
                    size_t eyeCount = 0;
                    float focalScale = std::abs(sceneUniforms.projection[1][1]);
                    const auto includeView = [&](const glsl::SceneUniform& view) {
                        portalEyes[eyeCount++] = glm::vec3(view.cameraPos);
                        focalScale = std::max(focalScale, std::abs(view.projection[1][1]));
                    };
                    if (portalVisibleForFrame) includeView(portalSceneUniform);
                    if (portal2VisibleForFrame) includeView(portal2SceneUniform);
                    for (const auto* views : {&portalNestedViews, &portal2NestedViews})
                        for (const auto& view : *views)
                            if (view) includeView(view->camera);
                    hlod = mSceneManager->SelectHlod(rigidCandidates, camPosWorld,
                        0.5f * float(mSceneExtent.height) * focalScale, mState->render.hlodPixelError,
                        {portalEyes.data(), eyeCount}, preserveEmitters);
                }
            }
            const bool hasCheckpoint = frameRenderMode == view_mode::Default &&
                (!mCheckpointReplica.rigid.empty() || !mCheckpointReplica.skinned.empty());
            // The unjittered receiver slices include the temporal guard band.
            // Their queries are independent of the spotlight and camera list.
            std::array<DirectionalCasterVolume, kCascadeCount - 1> sunVolumes;
            std::optional<RenderWorker::Ticket> sunJob;
            if (indexedSun) {
                static const bool separate = !std::getenv("STEER_DISABLE_SUN_CACHE");
                static const bool fineCulling = !std::getenv("STEER_DISABLE_SUN_RECEIVERS");
                portalShadowPass.separateStatic = separate;
                portalShadowPass.staticRevision = mSceneManager->StaticDrawRevision();
                const auto& shadow = sceneUniforms.directionalShadow;
                for (size_t i = 0; i < sunVolumes.size(); ++i) {
                    sunVolumes[i] = BuildDirectionalCasterVolume(sceneUniforms.lightVP[i], sceneUniforms.camera,
                        sceneUniforms.projection, i ? sceneUniforms.cascadeSplits[i - 1] : 0.f,
                        sceneUniforms.cascadeSplits[i], shadow.sampling.z, shadow.sampling.y,
                        mShadowMap.resolution, {mSceneExtent.width, mSceneExtent.height});
                }
                const auto& fog = mState->render.volumetricLighting;
                const float fogDistance = fog.enabled && fog.density > 0 && hdrComposition
                    ? std::clamp(fog.maxDistance, fog.kMinDistance, fog.kMaxDistance) : 0.f;
                // The view may be jittered on the platform thread during this
                // query. Capture a stable projection and keep the guard band.
                const bool useReceivers = fineCulling && defaultMode && !portalTransition.active &&
                    !hasCheckpoint && !restrictedPlayerView;
                const auto gatherSun = [this, hlod, &sunVolumes, &temporalBones, skins = skinnedBatches, &portalShadowPass,
                    &sunStats, useReceivers, fogDistance, view = sceneUniforms] {
                    const auto& sampling = view.directionalShadow.sampling;
                    for (size_t i = 0; i < sunVolumes.size(); ++i) {
                        std::optional<DirectionalShadowReceivers> receivers;
                        if (useReceivers && fogDistance < view.cascadeSplits[i]) {
                            receivers.emplace(view.lightVP[i], view.camera, view.projection,
                                i ? view.cascadeSplits[i - 1] : 0.f, view.cascadeSplits[i],
                                sampling.z, sampling.y, mShadowMap.resolution,
                                glm::uvec2(mSceneExtent.width, mSceneExtent.height), fogDistance);
                            for (size_t j = 0; j < skins.size(); ++j) {
                                const auto& batch = skins[j];
                                if (batch.meshIndex >= mModel.meshes.size()) { receivers.reset(); break; }
                                auto bones = std::span<const glm::mat4>(temporalBones);
                                if (batch.boneCount && batch.boneBaseIndex < bones.size())
                                    bones = bones.first(std::min(bones.size(), size_t(batch.boneBaseIndex) + batch.boneCount));
                                receivers->AddSkinned(batch, mModel.meshes[batch.meshIndex], bones);
                            }
                        }
                        mSceneManager->GatherDirectionalCasters(sunVolumes[i], hlod, mMainShadowCasters[i], i,
                            receivers ? &*receivers : nullptr, &sunStats.receiverCulled,
                            separate ? &portalShadowPass.selections[i] : nullptr);
                        sunStats.candidates += uint32_t(mMainShadowCasters[i].size());
                    }
                    sunStats.candidates += sunStats.receiverCulled;
                };
                if (mThreadedFrame && mSunWorker.TryStart()) sunJob.emplace(mSunWorker.Dispatch(gatherSun));
                else gatherSun();
                portalShadowPass.mainCasters = &mMainShadowCasters;
            }
            if (mSceneManager) {
                const auto cameraFrustum = cullingEnabled
                    ? BuildFrustum(sceneUniforms.projCam, cullingMargin) : Frustum{};
                // The spotlight is shared by every view. A sun cascade, including
                // those at portal exits, needs its own independent caster set.
                const bool sun = sceneUniforms.directionalShadow.raster.z >= 0.5f ||
                    (portalVisibleForFrame && portalSceneUniform.directionalShadow.raster.z >= 0.5f) ||
                    (portal2VisibleForFrame && portal2SceneUniform.directionalShadow.raster.z >= 0.5f);
                // Portal transition clones and scanner probes consume the full
                // CPU list. Portal views and light frusta keep independent lists.
                if (defaultMode && mState->render.path == RenderPath::Deferred && cullingEnabled &&
                    mState->render.gpuInstancingEnabled && mState->render.gpuDrivenEnabled &&
                    !portalTransition.active && !restrictedPlayerView && mTemporalAa.SupportsStatic() &&
                    !(mSceneScannerEnabled && mState->camera.FreeFlightOwnsDriveInput())) {
                    const auto revision = mSceneManager->StaticDrawRevision();
                    const uint32_t streamBudget = mState->render.clusterStreamingEnabled
                        ? std::clamp(mState->render.clusterStreamBudgetMiB, 1u, 96u) : 0u;
                    const bool changed = !mGpuStatic.HasScene() || mGpuStatic.StreamBudget() != streamBudget ||
                        mGpuStatic.LodEnabled() != mState->render.clusterLodEnabled;
                    if (mGpuStatic.Prepare(mWindow, mAllocator, mCmdPool.handle, mFrameIndex, mCmdBuffers.size(),
                        mSceneExtent, mDepthBuffer.view, {mMeshPositions, mMeshTexCoords, mMeshNormals, mMeshIndices, mModel.meshes},
                        mModel.materials, rigidCandidates, mSceneManager->StaticSlots(), mSceneManager->FadingSlots(),
                        hlod ? std::span<const uint8_t>(hlod->replaced) : std::span<const uint8_t>{},
                        revision, cullingPadding, mMaxDrawIndirectCount, stats,
                        mState->render.clusterLodEnabled ? mState->render.clusterLodPixelError : 0.f, streamBudget, preserveEmitters)) {
                        gpuStatic = &mGpuStatic;
                        if (changed) mTemporalAa.ResetHistory();
                    }
                }
                mSceneManager->FillRigidRenderBatches(rigidCandidates,
                    {cullingEnabled ? &cameraFrustum : nullptr, cullingPadding}, finalBatches,
                    (sun && !indexedSun) || spotlightFrustum ? &shadowBatches : nullptr, hlod,
                    (!sun || indexedSun) && spotlightFrustum ? &*spotlightFrustum : nullptr,
                    gpuStatic ? gpuStatic->Resident() : std::span<const uint8_t>{});
                mState->renderStats.frustumCullingTotalCandidates = mSceneRenderer.LastFrustumCandidates();
                mState->renderStats.frustumCullingVisibleCandidates = mSceneRenderer.LastFrustumVisible();
            }
            mState->renderStats.hlodActiveCells = hlod ? hlod->cells : 0;
            mState->renderStats.hlodSourceParts = hlod ? hlod->parts : 0;
            mState->renderStats.hlodProxyDraws = hlod ? uint32_t(hlod->proxies.size()) : 0;
            // 2. 如果正在拖拽预览，把预览的 Batch 强行加进列表最后面！
            auto appendPreviewBatches = [&](std::vector<RenderBatch>& batches) {
                if (m_previewModelPath.empty() || !m_previewPrefabCache.count(m_previewModelPath)) {
                    return;
                }
                for (const auto& originalBatch : m_previewPrefabCache[m_previewModelPath]) {
                    RenderBatch previewBatch = originalBatch;
                    // 用鼠标的矩阵 * 模型部件自身的原始偏移矩阵
                    previewBatch.transform = m_previewTransform * originalBatch.transform;
                    batches.push_back(previewBatch);
                }
            };
            appendPreviewBatches(finalBatches);
            finalBatches.insert(finalBatches.end(), mCheckpointReplica.rigid.begin(), mCheckpointReplica.rigid.end());
            appendPreviewBatches(shadowBatches);
            // =========================================================
            auto applyPortalTransitionVisual = [&](std::vector<RenderBatch>& batches) {
                SceneRenderer::ApplyOpaquePortalTransition(batches, portalTransition, rigidCandidates);
            };
            applyPortalTransitionVisual(finalBatches);
            SceneRenderer::ApplySkinnedPortalTransition(skinnedBatches, portalTransition);

            const auto buildPortalBatches = [&](const glsl::SceneUniform& camera, glm::vec4 aperture) {
                if (!mSceneManager) return finalBatches;
                // Include a guard for half-resolution filtering, jitter and refraction.
                const glm::vec2 margin = cullingMargin + glm::vec2(2.0f * kPortalGuardUV);
                const auto frustum = cullingEnabled
                    ? BuildFrustum(camera.projCam, margin, camera.portalClipPlane, aperture) : Frustum{};
                auto batches = mSceneManager->SelectRigidRenderBatches(rigidCandidates, {
                    cullingEnabled ? &frustum : nullptr, cullingPadding, false }, nullptr, hlod);
                appendPreviewBatches(batches);
                if (portalTransition.active) applyPortalTransitionVisual(batches);
                return batches;
            };
            auto portalBatches = portalVisibleForFrame ? buildPortalBatches(portalSceneUniform, *portalAperture) : std::vector<RenderBatch>{};
            auto portal2Batches = portal2VisibleForFrame ? buildPortalBatches(portal2SceneUniform, *portal2Aperture) : std::vector<RenderBatch>{};

            for (auto* views : {&portalNestedViews, &portal2NestedViews})
                for (auto& view : *views)
                    if (view) view->batches = buildPortalBatches(view->camera, view->aperture);

            ScanDroneFrame drone;
            const auto* freeCamera = mState->camera.FreeCameraState();
            if (mRestrictedPlayerViewAvailable && renderingGameCamera && defaultMode && gameSession &&
                renderCamera.mode == CameraMode::Follow && freeCamera && mSceneManager) {
                drone = PrepareScanDrone(*freeCamera, projectionExtent, restrictedPlayerView);
                if (drone.refresh) {
                    // Use the parked camera's own culling, even when the rider faces away.
                    const auto frustum = BuildFrustum(*mDroneTerrainView);
                    drone.batches = mSceneManager->SelectRigidRenderBatches(rigidCandidates,
                        {&frustum, cullingPadding, false}, nullptr, hlod);
                    std::erase_if(drone.batches, [](const RenderBatch& b) { return !b.isStatic; });
                }
            }

            // Draw-local indices never enter the ECS or saved scenes. Shadows
            // keep using the shared texture and unchanged source alpha cutoff.
            MaterialTable materialTable(mModel.materials);
            materialTable.Resolve(finalBatches);
            materialTable.Resolve(skinnedBatches);
            materialTable.Resolve(portalBatches);
            materialTable.Resolve(portal2Batches);
            materialTable.Resolve(drone.batches);
            for (auto* views : {&portalNestedViews, &portal2NestedViews})
                for (auto& view : *views)
                    if (view) materialTable.Resolve(view->batches);
            const auto& drawMaterials = materialTable.Materials();
            const auto& drawDescriptors = PrepareMaterialInstances(materialTable, *currentDescs);
            [[maybe_unused]] const float portalScratchCoverage = scratchCoverage[0];
            [[maybe_unused]] const float portal2ScratchCoverage = scratchCoverage[1];
            const float checkpointAge = std::max(0.0f, mState->effects.portalEffectTime - mCheckpointReplicaStartedAt);
            const bool placingCheckpoint = hasCheckpoint && checkpointAge < kCheckpointPlacementSeconds;
            if (hasCheckpoint) {
                auto& pending = mCheckpointReplica.pendingParticles;
                if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                    mCheckpointReplica.surfaceParticles = pending.get();
                    mCheckpointSurfaceDirty = !mCheckpointReplica.surfaceParticles.empty();
                }
                sceneUniforms.checkpointWave = SampleCheckpointWave(mCheckpointReplica.origin, mCheckpointReplica.radius,
                    checkpointAge, mCheckpointReplica.waveSeed);
                if (!mCheckpointReplica.surfaceParticles.empty())
                    sceneUniforms.checkpointDust = SampleCheckpointDustMotion(mCheckpointReplica.radius, checkpointAge,
                        mCheckpointReplica.waveSeed);
                else
                    sceneUniforms.checkpointDust.timing = {checkpointAge, mCheckpointReplica.radius, 0.0f, 0.0f};
            }
            if (parallelLighting) lightingJob.Wait();
            else prepareLighting(sceneUniforms);
            // Portal views have their own uniforms. Only defer the main view's
            // diffuse sky term once we know the replacement pass will run.
            const bool screenActive = !rtgiActive && !ddgiActive && defaultMode &&
                (!rtgiSelected || requestRtgi) && UsesScreenSpaceGi(mState->render);
            // Choose the target size only after ray preparation can no longer
            // fail. Fallback always uses the original half-resolution filters.
            const bool giEnabled = rtgiActive || screenActive;
            // A trace diagnostic never changes the saved unified view or an
            // SSGI fallback. Route unitless outputs past exposure and bloom.
            if (rtgiActive && mState->render.rtgi.BounceInspecting()) {
                screenGi.unifiedView = mState->render.rtgi.bounceView >= RtgiBounceView::Budget ?
                    GiDebugView::Visibility : GiDebugView::Indirect;
            } else if (cacheActive && mState->render.rtgi.cacheOnly && !mState->render.rtgi.Hybrid()) {
                screenGi.unifiedView = GiDebugView::Indirect;
                screenGi.skyIntensity = 0.f; // Isolate contributions at hits, excluding primary misses.
            } else if (rtgiActive && mState->render.rtgi.Inspecting())
                screenGi.unifiedView = mState->render.rtgi.UnitlessView() ? GiDebugView::Visibility : GiDebugView::Indirect;
            if (giEnabled) {
                const auto& motion = mTemporalAa.Motion();
                const ScreenSpaceGi::Inputs inputs{
                    {mDepthBuffer.image, mDepthBuffer.view}, {mNormalImage.image, mNormalImage.view},
                    {mBrightImage.image, mBrightImage.view}, mDeferred.Albedo(), mDeferred.EmissiveMetallic(),
                    {motion.image, motion.view}, {mOffscreenImage.image, mOffscreenImage.view},
                    {mSsaoRawImage.image, mSsaoRawImage.view},
                    mDeferred.Material(), &mSsrDepthHierarchy, mSceneLayout.handle, rtgiActive,
                    rtgiActive && !mState->render.rtgi.halfResolution, rtgiActive && mState->render.rtgi.Guided(),
                    rtgiActive && mState->render.rtgi.Hybrid()};
                const auto& gi = screenGi;
                if (resetGiTargets || mScreenSpaceGi.NeedsConfigure(mSceneExtent, inputs, gi)) {
                    WaitForSceneResources(sceneResourcesIdle);
                    if (!rtgiActive) mDeferred.EnableGi(mWindow);
                    mScreenSpaceGi.Configure(mWindow, mAllocator, inputs, gi, mSceneExtent);
                    mTemporalAa.ResetHistory();
                }
            }
            auto& contactStatus = mState->capabilities.contactShadows;
            const bool reflectionDebug = reflectionsActive && mRayReflections.Diagnostic();
            auto& emitterStatus = mState->capabilities.emitters;
            const auto localMask = !reflectionDebug && emittersActive ? emitterStatus.localVisibilityMask : 0u;
            const auto contactRays = (requestContacts || localMask) && rayQueryActive
                ? mRayQueryScene.LightingInputs() : RayQueryScene::Inputs{};
            mDeferred.PrepareContacts(mWindow, mAllocator, mSceneLayout.handle, mFrameIndex, mCmdBuffers.size(),
                requestContacts ? contactRays.world : VK_NULL_HANDLE, contactRays.cutouts, screenActive, contacts, contactStatus);
            const float localDistance = std::isfinite(localDi.localVisibilityDistance)
                ? std::clamp(localDi.localVisibilityDistance, 1.f, 150.f) : 32.f;
            if (!mDeferred.PrepareLocalVisibility(mWindow, mAllocator, mSceneLayout.handle, mFrameIndex, mCmdBuffers.size(),
                contactRays.world, contactRays.cutouts, screenActive, localMask, localDistance,
                emitterStatus.localVisibilityQuality, emitterStatus.message)) {
                if (localMask) mEmitters.CancelLocalVisibility(mAllocator, localDi.emitterOnly);
                emitterStatus.localVisibilityMask = emitterStatus.localVisibilityQuality = emitterStatus.localPenumbra = 0u;
            }
            if (requestContacts && !rayQueryActive)
                contactStatus.message = mState->capabilities.rayQuery.message;
            // The scene has 16 light slots. Keep the high half for the disk
            // sampling policy only in the UBO, never in a CPU / push-constant mask.
            static_assert(MAX_LIGHTS <= 16);
            sceneUniforms.localVisibilityMask = emitterStatus.localVisibilityMask | (emitterStatus.localPenumbra << 16);
            sceneUniforms.localVisibilityDistance = localDistance;
            sceneUniforms.localVisibilityQuality = emitterStatus.localVisibilityQuality;
            const auto contactState = contactStatus.active ? contacts : ContactShadowSettings{};
            const bool probeSky = ddgiActive && probes.skyMode == DdgiSkyMode::Ddgi && probes.skyContribution > 0.f;
            const bool screenSky = giEnabled && screenGi.SkyActive() && !screenGi.CascadeDebugActive() &&
                sceneUniforms.iblEnabled && rayView == RayQueryView::Off;
            sceneUniforms.deferredSky = probeSky ? 1.f :
                screenSky ? std::clamp(screenGi.skyContribution, 0.f, 1.f) : 0.f;
            // Off-screen reflection hits and back-side transmission still
            // sample the diffuse cube directly. Keep them on the same gain
            // as the active solver without altering the portal snapshots.
            if ((probeSky || screenSky) && probes.unifiedLighting)
                sceneUniforms.environment.scalesRotation.y = probes.skyIntensity;
            if (dlssActive) {
                const auto mode = mState->camera.State().mode;
                const auto crossing = mState->effects.portalShardCrossingSequence;
                // During delayed traversal the rider changes worlds first.
                // Keep the entrance camera's history until its own cut.
                const bool stillAtEntrance = mode == CameraMode::Portal && mState->camera.State().portalCameraActive;
                if (!stillAtEntrance && (mode != mDlssCameraMode || crossing != mDlssCrossingSequence))
                    mTemporalAa.ResetHistory();
                mDlssCameraMode = mode;
                mDlssCrossingSequence = crossing;
            }
            const bool emitterPreview = emittersActive && mEmitters.Only();
            const bool indirectOnly = reflectionDebug || emitterPreview || (ddgiActive ? mDdgi.IndirectOnly() : giEnabled && screenGi.DebugOnly());
            // This frame slot's fence has signalled. Never change a descriptor
            // referenced by another submitted frame on GI or view-mode changes.
            // Commit the takeover only after the worker has prepared the sampler.
            // Debug views without the DI composite keep the original lighting.
            sceneUniforms.sampledDiffuseMask = emittersActive && !reflectionDebug ? mEmitters.SampledDiffuseMask() : 0u;
            const auto ssrSource = (ddgiActive || giEnabled || sceneUniforms.sampledDiffuseMask) && !indirectOnly
                ? mComposition.HdrScratch().view : mOffscreenImage.view;
            if (mSsrSources[mFrameIndex] != ssrSource) {
                UpdateSsrDesc(mSsrDescriptors[mFrameIndex], ssrSource, mDepthBuffer.view,
                    mNormalImage.view, mSceneUBO.buffer);
                mSsrSources[mFrameIndex] = ssrSource;
            }
            const bool temporalEnabled = mState->render.taaEnabled && defaultMode && !dlssActive && !reflectionDebug && !pathActive;
            if (sunSettings.lensFlareEnabled && defaultMode && !restrictedPlayerView && !editorBackdrop &&
                !indirectOnly && rayView == RayQueryView::Off && !(giEnabled && screenGi.CascadeDebugActive())) {
                sceneUniforms.sunDisk.w = sunSettings.flareIntensity;
                sceneUniforms.sunLens = {sunSettings.ghostIntensity, sunSettings.streakIntensity, std::exp2(environment.backgroundEv),
                    dlssActive ? 2.f : temporalEnabled && mState->render.path == RenderPath::Deferred ? 1.f : 0.f};
            }
            const uint32_t probeMarkers = !ddgiActive ? 0u : probes.ShowLocalUpdates() ? 3u :
                probes.showProbes ? (probes.showInactive ? 2u : 1u) : 0u;
            const bool nearGrid = ddgiActive && mState->capabilities.ddgi.nearCount != 0;
            const auto probeView = ddgiActive ? probes.DebugView() : 0u;
            // SSGI history alpha changes encoding when sky visibility is enabled.
            const bool skyTakeover = probeSky || screenSky;
            const auto giLighting = (giEnabled || ddgiActive) && probes.unifiedLighting
                ? mState->render.giLighting : GiLightingSettings{};
            const bool independent = bool(mEmitters.Table()) || mState->capabilities.emitters.unifiedActive;
            const auto& direct = independent ? mState->capabilities.emitters : mState->capabilities.ddgi;
            const auto sampler = independent ? mState->render.IndependentEmitterSettings() : probes;
            const bool restirActive = (independent || ddgiActive) && direct.restirActive;
            // Reset temporal consumers when switching between probe hits and
            // explicit Legacy sampling too, even when neither path uses ReSTIR.
            const bool adaptiveDi = independent && restirActive && mState->render.unifiedDi && mState->render.adaptiveUnifiedDi;
            const bool enhancedDi = adaptiveDi && mState->render.enhancedEmitterDi;
            const bool stableDi = enhancedDi && mState->render.stableEmitterDi;
            const auto emitterPath = stableDi ? EmitterPath::Stable : enhancedDi ? EmitterPath::Enhanced :
                adaptiveDi ? EmitterPath::AdaptiveUnified :
                independent && direct.unifiedActive ? EmitterPath::Unified :
                restirActive ? (sampler.restirV2 ? EmitterPath::RestirV2 : EmitterPath::RestirV1) :
                (independent || ddgiActive) && direct.emitterCount ? EmitterPath::Explicit : EmitterPath::ProbeHits;
            const float directGain = independent ? mState->render.emitterIntensity : 0.f;
            const bool changedGi = independent != mHadIndependentEmitters || emitterPreview != mEmitterPreview ||
                (directGain > 0.f) != (mEmitterIntensity > 0.f) || emitterPath != mLastEmitterPath ||
                giLighting != mLastGiLighting || rtgiActive != mRtgiWasActive ||
                cacheActive != mCacheWasActive || (cacheActive && mDdgi.HistoryReset()) ||
                (rtgiActive && mRtgi.ResetHistory()) ||
                (screenActive && screenGi.unifiedLighting && screenGi.method != mLastScreenGiMethod);
            mLastEmitterPath = emitterPath;
            mHadIndependentEmitters = independent;
            mEmitterPreview = emitterPreview;
            mEmitterIntensity = directGain;
            mRtgiWasActive = rtgiActive;
            mCacheWasActive = cacheActive;
            mLastGiLighting = giLighting;
            mLastScreenGiMethod = screenGi.method;
            const auto reflectionState = reflectionsActive ? reflections : kNoRayReflections;
            const unsigned rayVisibility = (mState->render.rayAlphaTest ? 1u : 0u) |
                (ddgiActive && probes.skinnedOcclusion ? (probes.skinnedBounce ? 4u : 2u) : 0u);
            if (changedGi || rayVisibility != mLastRayVisibility ||
                sceneUniforms.localVisibilityMask != mLastLocalVisibility ||
                emitterStatus.localVisibilityQuality != mLastLocalQuality ||
                (emitterStatus.localVisibilityMask && localDistance != mLastLocalDistance) ||
                contactState != mLastContactShadows || reflectionState != mLastReflections || ddgiActive != mDdgiWasActive ||
                probeMarkers != mDdgiMarkerMode || nearGrid != mDdgiHadNearGrid ||
                probeView != mDdgiView || skyTakeover != mHadDeferredSky) {
                mTemporalAa.ResetHistory();
                mRayReflections.ResetHistory();
                mLastRayVisibility = rayVisibility;
                mLastContactShadows = contactState;
                mLastLocalVisibility = sceneUniforms.localVisibilityMask;
                mLastLocalQuality = emitterStatus.localVisibilityQuality;
                mLastLocalDistance = localDistance;
                mLastReflections = reflectionState;
                mDdgiWasActive = ddgiActive;
                mDdgiView = probeView;
                mHadDeferredSky = skyTakeover;
                mDdgiMarkerMode = probeMarkers;
                mDdgiHadNearGrid = nearGrid;
            }
            const auto& volumeSettings = mState->render.volumetricLighting;
            VolumetricLightingFrame volumeFrame{mVolumetricLighting, volumeSettings};
            if (restrictedPlayerView) volumeFrame.lights = {false, lighting.LightMask(headlightId)};
            const bool volumeEnabled = (restrictedPlayerView || (hdrComposition && (!matchPath || pathActive))) &&
                defaultMode && !indirectOnly && volumeSettings.enabled && volumeSettings.density > 0.0f;
            const bool volumeActive = volumeEnabled && VolumetricLighting::HasLights(sceneUniforms, volumeFrame.lights);
            // Prepare the solar volume pipelines with the scene resources.
            // Sunrise can then activate them without a first-use compilation or
            // device wait in the slider frame. Dark views still skip the passes.
            const bool prepareForSunrise = volumeEnabled && !restrictedPlayerView && skyStatus.dynamicSky &&
                environment.atmosphere.useTimeOfDay && environment.atmosphere.sunIntensity > 0.f;
            if ((volumeActive || prepareForSunrise) && mVolumetricLighting.NeedsConfigure(mDepthBuffer.view)) {
                WaitForSceneResources(sceneResourcesIdle);
                mVolumetricLighting.Configure(mWindow, mAllocator, mSceneLayout.handle, mSceneExtent,
                    {mOffscreenImage.image, mOffscreenImage.view}, {mDepthBuffer.image, mDepthBuffer.view});
            }
            const auto activeVolumeSettings = volumeActive && !restrictedPlayerView ? std::optional{volumeSettings} : std::nullopt;
            if (activeVolumeSettings != mLastVolumeSettings) {
                mTemporalAa.ResetHistory();
                mLastVolumeSettings = activeVolumeSettings;
            }
            const auto aoMode = mState->render.ambientOcclusionMode;
            if (aoMode != mLastAmbientOcclusionMode) {
                mTemporalAa.ResetHistory();
                mBloom.ResetHistory();
                mLastAmbientOcclusionMode = aoMode;
            }
            const auto& ssao = mState->render.ssao;
            const auto& gtao = mState->render.gtao;
            const bool useGtao = aoMode == AmbientOcclusionMode::Gtao;
            const AoTraceParameters aoParameters = useGtao
                ? AoTraceParameters{.strength = gtao.strength, .radius = gtao.radius, .bias = gtao.bias,
                    .gtaoThickness = gtao.thickness, .gtaoMaxRadiusPixels = gtao.maxRadiusPixels}
                : AoTraceParameters{.strength = ssao.strength, .radius = ssao.radius, .bias = ssao.bias, .ssaoPower = ssao.power};
            const bool bloomActive = defaultMode && !restrictedPlayerView && !indirectOnly &&
                mState->render.bloomEnabled && mState->render.bloomStrength > 0.0f;
            if (!bloomActive) mBloom.ResetHistory();
            const auto& eyeSettings = mState->render.eyeAdaptation;
            const bool eyeActive = eyeSettings.enabled && defaultMode && !indirectOnly;
            if (eyeActive != mEyeAdaptationActive) {
                ResetEyeAdaptation();
                mEyeAdaptationActive = eyeActive;
            }
            // Visibility is a unitless fraction. Keep the output transfer
            // function but bypass the scene's exposure and tone curve.
            const bool unitlessGi = probeView >= 3u || (giEnabled && screenGi.DebugView() >= 3u);
            auto displayToneMapping = mState->render.toneMapping;
            if (unitlessGi) displayToneMapping.acesEnabled = false;
            const float manualExposure = unitlessGi ? 1.0f : mState->render.bloomExposure;
            auto& eyeStatus = mState->renderStats.eyeAdaptation;
            // The frame-slot fence above already covers the meter's image-to-buffer copy.
            eyeStatus = eyeActive ? mEyeExposure.Update(eyeSettings, manualExposure, dt, mEyeMeter.Read(mFrameIndex))
                : EyeAdaptationStatus{false, manualExposure, manualExposure, 0.0f};
            const glm::vec2 scenePixelSize(mSceneExtent.width, mSceneExtent.height);
            const bool motionEnabled = mTemporalAa.BeginFrame(mState->render, sceneUniforms.camera,
                sceneUniforms.projection, scenePixelSize, mSceneRenderer.Source(),
                temporalEnabled || giEnabled || dlssActive, temporalEnabled || dlssActive, dlssActive ? mDlss.JitterPhases() : 16);
            const VkExtent2D halfPortalExtent{(mSceneExtent.width + 1) / 2, (mSceneExtent.height + 1) / 2};
            const bool crossingPortal = portalTransition.active || RenderCameraState().portalCameraActive;
            const auto choosePortalExtent = [&](size_t i, const std::optional<glm::vec4>& aperture, const glm::mat4& surface) {
                auto& reduced = mReducedPortalResolution[i];
                if (!aperture || crossingPortal) {
                    reduced = false;
                    return mSceneExtent;
                }
                const glm::vec2 span = glm::vec2(aperture->z, aperture->w) - glm::vec2(*aperture);
                const float coverage = std::max(span.x, span.y);
                const float portalSize = std::max(glm::length(glm::vec3(surface[0])), glm::length(glm::vec3(surface[1])));
                const float distance = glm::distance(glm::vec3(surface[3]), glm::vec3(sceneUniforms.cameraPos));
                // The two thresholds stop small camera movements from changing the active viewport.
                reduced = distance > 2.0f * portalSize && coverage <= (reduced ? 0.32f : 0.24f);
                return reduced ? halfPortalExtent : mSceneExtent;
            };
            const PortalRenderResolution portalResolution{
                {choosePortalExtent(0, portalAperture, mPortalSurfaceTransform),
                 choosePortalExtent(1, portal2Aperture, mPortal2SurfaceTransform)},
                {halfPortalExtent, halfPortalExtent},
                {portalAperture.value_or(glm::vec4(0, 0, 1, 1)), portal2Aperture.value_or(glm::vec4(0, 0, 1, 1))}};
            const auto needsScratch = [&](std::size_t i) {
                return (portalVisibleForFrame && portalNestedViews[i].has_value()) ||
                    (portal2VisibleForFrame && portal2NestedViews[i].has_value());
            };
            PreparePortalTargets({
                portalVisibleForFrame ? portalResolution.primary[0] : VkExtent2D{},
                needsScratch(0) ? portalResolution.nested[0] : VkExtent2D{},
                portal2VisibleForFrame ? portalResolution.primary[1] : VkExtent2D{},
                needsScratch(1) ? portalResolution.nested[1] : VkExtent2D{}});
            if (volumeActive && !restrictedPlayerView && mPortalPreviewPairLinked) {
                const std::optional<glm::vec4>* apertures[]{&portalAperture, &portal2Aperture};
                const glm::mat4* surfaces[]{&mPortalSurfaceTransform, &mPortal2SurfaceTransform};
                for (std::size_t i = 0; i < volumeFrame.portals.size(); ++i) {
                    const auto& aperture = *apertures[i];
                    if (!aperture) continue;
                    const auto& surface = *surfaces[i];
                    const glm::vec2 span = glm::vec2(aperture->z, aperture->w) - glm::vec2(*aperture);
                    const float coverage = std::sqrt(std::max(0.0f, span.x * span.y));
                    const float size = std::max(glm::length(glm::vec3(surface[0])), glm::length(glm::vec3(surface[1])));
                    const float distance = glm::distance(glm::vec3(sceneUniforms.cameraPos), glm::vec3(surface[3]));
                    const float widthsAway = distance / std::max(size, 0.001f);
                    const float weight = crossingPortal && widthsAway < 3.0f ? 1.0f :
                        std::max(glm::smoothstep(0.15f, 0.30f, coverage),
                            1.0f - glm::smoothstep(1.5f, 2.75f, widthsAway));
                    if (weight <= 0.0f) continue;
                    auto& target = mPortalTargets[i * 2];
                    if (!target.volume.set)
                        target.volume = mVolumetricLighting.CreatePortalTarget(mWindow, mAllocator,
                            target.descriptors.handle, target.extent, target.depth.view);
                    volumeFrame.portals[i] = &target.volume;
                    volumeFrame.portalWeights[i] = weight;
                }
            }
            std::array<bool, 2> portalTemporalEnabled{};
            const glsl::SceneUniform* portalCameras[]{&portalSceneUniform, &portal2SceneUniform};
            const bool portalEnabled[]{portalVisibleForFrame, portal2VisibleForFrame};
            for (size_t i = 0; i < mPortalTemporal.size(); ++i) {
                const auto& camera = *portalCameras[i];
                portalTemporalEnabled[i] = mPortalTemporal[i].BeginFrame(mState->render, camera.camera, camera.projection,
                    scenePixelSize, mSceneRenderer.Source(), temporalEnabled &&
                    mState->render.path == RenderPath::Deferred && portalEnabled[i], true, 16, portalResolution.primary[i]);
                if (portalTemporalEnabled[i] && !mPortalTemporalAllocated[i]) {
                    mPortalTemporal[i].Resize(mWindow, mAllocator, mSceneExtent, mCmdBuffers.size());
                    mPortalTemporalAllocated[i] = true;
                }
            }
            if (motionEnabled) {
                glm::mat4 jitter(1.0f);
                jitter[3][0] = 2.0f * mTemporalAa.Jitter().x / float(mSceneExtent.width);
                jitter[3][1] = 2.0f * mTemporalAa.Jitter().y / float(mSceneExtent.height);
                auto applyJitter = [&](glsl::SceneUniform& uniform) {
                    uniform.projection = jitter * uniform.projection;
                    uniform.projCam = uniform.projection * uniform.camera;
                };
                // Visibility and shadow fitting above use stable, unjittered cameras.
                applyJitter(sceneUniforms);
                applyJitter(portalSceneUniform); applyJitter(portal2SceneUniform);
                for (auto& view : portalNestedViews) if (view) applyJitter(view->camera);
                for (auto& view : portal2NestedViews) if (view) applyJitter(view->camera);
                const bool deferred = mState->render.path == RenderPath::Deferred;
                mTemporalAa.Prepare(mWindow, mAllocator, mFrameIndex, sceneUniforms.projCam, sceneUniforms.projection,
                    finalBatches, skinnedBatches, temporalBones,
                    deferred ? mOffscreenImage.view : mCompositeOutputImage.view, mDepthBuffer.view,
                    sceneUniforms.checkpointWave, mComposition.Reactive(0).view, drawMaterials, false,
                    glm::vec2(sceneUniforms.checkpointDust.timing));
                const std::vector<RenderBatch>* portalDraws[]{&portalBatches, &portal2Batches};
                for (size_t i = 0; i < mPortalTemporal.size(); ++i) if (portalTemporalEnabled[i]) {
                    const auto& camera = *portalCameras[i];
                    const auto& portal = mPortalTargets[i * 2];
                    mPortalTemporal[i].Prepare(mWindow, mAllocator, mFrameIndex, camera.projCam, camera.projection,
                        *portalDraws[i], skinnedBatches, temporalBones,
                        portal.color.view, portal.depth.view, {}, mComposition.Reactive(uint32_t(i * 2 + 1)).view,
                        drawMaterials, true);
                }
            }
            const TemporalGeometry temporalGeometry{mMeshPositions, mMeshIndices, mModel.meshes, mMeshJointIndices, mMeshJointWeights,
                &mAllocator, mState->render.gpuInstancingEnabled ? mMaxDrawIndirectCount : 0u,
                gpuStatic ? std::function<void(VkCommandBuffer)>([this, gpuStatic](VkCommandBuffer cmd) {
                    gpuStatic->Draw<true>(cmd, {mMeshPositions, mMeshTexCoords, mMeshNormals, mMeshIndices, mModel.meshes},
                        [](uint32_t) {});
                }) : nullptr};
            const AntiAliasingFrame antiAliasing{&mMsaa, temporalEnabled ? &mTemporalAa : nullptr, mFrameIndex, &temporalGeometry,
                {portalTemporalEnabled[0] ? &mPortalTemporal[0] : nullptr, portalTemporalEnabled[1] ? &mPortalTemporal[1] : nullptr}};
            const ScreenSpaceGiFrame giFrame{mScreenSpaceGi, mTemporalAa, sceneUniforms, screenGi,
                mTemporalAa.FrameNumber(), mTemporalAa.HistoryValid(), mSceneDescriptors, rtgiActive ? &mRtgi : nullptr,
                cacheActive ? &mDdgi : nullptr};
            struct PortalTargetViews { ImageAndView color, bright, normal, depth; };
            std::array<PortalTargetViews, 4> portalTargets{};
            for (std::size_t i = 0; i < portalTargets.size(); ++i) {
                const auto& target = mPortalTargets[i];
                portalTargets[i] = {{target.color.image, target.color.view}, {target.bright.image, target.bright.view},
                    {target.normal.image, target.normal.view}, {target.depth.image, target.depth.view}};
            }
            // =========================================================
            // Record and submit commands for this frame
            // 在 Update 函数末尾找到 record_commands 调用，修改如下：
            FrameGraph* frameGraph = nullptr;
            if ((mForceFrameGraphCapture || (mState->editor.showEngineUi && mState->editor.showFrameGraph)) &&
                (!mState->editor.freezeFrameGraph || mFrameGraph.passes.empty())) {
                frameGraph = &mRecordingFrameGraph;
                const bool visible = mRenderingGameViewport ? mState->editor.isGameViewportVisible : mState->editor.isSceneViewportVisible;
                frameGraph->Begin(std::string(mRenderingGameViewport ? "Game viewport" : "Scene viewport") +
                    (visible ? "" : " (tab hidden; retaining camera)"), mLastModelSubmission + 1);
                auto& context = frameGraph->profileContext;
                context.renderer = pathActive ? (matchPath ? "Scene Match PT" : "Reference PT") :
                    mState->render.path == RenderPath::Deferred ? "Deferred" : "Forward";
                context.device = mProfileDeviceName;
                context.width = mSceneOutputExtent.width; context.height = mSceneOutputExtent.height;
                context.samples = mState->capabilities.activeMsaaSamples; context.taa = temporalEnabled;
                if (dlssActive)
                    frameGraph->view += std::format(" | {} {}x{} to {}x{}", SuperResolutionLabel(mDlssRequested), mSceneExtent.width,
                        mSceneExtent.height, context.width, context.height);
                context.lights = sceneUniforms.lightCount;
                const auto& settings = mState->render;
                ProfileHash configuration;
                configuration.Add(context.width); configuration.Add(context.height); configuration.Add(context.samples);
                configuration.Add(context.taa); configuration.Add(context.lights); configuration.Add(frameRenderMode);
                configuration.Add(dlssActive ? mDlssRequested : SuperResolution::Off);
                configuration.Add(mSceneExtent.width); configuration.Add(mSceneExtent.height);
                configuration.Add(mRenderingGameViewport); configuration.Add(editorBackdrop);
                configuration.Add(settings.ssrEnabled); configuration.Add(settings.ssaoEnabled);
                if (pathActive) {
                    configuration.Add(settings.pathTracing.mode);
                    configuration.Add(settings.pathTracing.maxBounces);
                    configuration.Add(settings.pathTracing.samplesPerFrame);
                    configuration.Add(settings.pathTracing.debugView);
                }
                configuration.Add(reflectionsActive);
                configuration.Add(reflectionState.mode); configuration.Add(reflectionState.halfResolution);
                configuration.Add(reflectionState.maxRoughness); configuration.Add(reflectionState.maxDistance);
                configuration.Add(reflectionState.strength); configuration.Add(reflectionState.debug);
                configuration.Add(reflectionState.technique); configuration.Add(reflectionState.material);
                configuration.Add(reflectionState.normalMaps); configuration.Add(reflectionState.alphaTest);
                configuration.Add(reflectionState.temporal); configuration.Add(reflectionState.spatial);
                configuration.Add(reflectionState.historyFrames); configuration.Add(reflectionState.hybridSteps);
                configuration.Add(reflectionState.mirrorRoughness); configuration.Add(reflectionState.spatialStrength);
                configuration.Add(reflectionState.stableHistory); configuration.Add(reflectionState.historySigma);
                configuration.Add(reflectionState.motionResponse); configuration.Add(reflectionState.screenStability);
                configuration.Add(reflectionState.skinned);
                configuration.Add(settings.rayAlphaTest);
                if (reflectionState.skinned || (contactStatus.active && contacts.skinned) ||
                    (ddgiActive && probes.skinnedOcclusion)) {
                    configuration.Add(reflections.skinnedBudget); configuration.Add(reflections.refitTlas);
                }
                configuration.Add(aoMode);
                configuration.Add(aoParameters);
                configuration.Add(restrictedPlayerView);
                configuration.Add(settings.ssaoHalfResolution); configuration.Add(settings.bloomEnabled);
                configuration.Add(giEnabled); configuration.Add(screenGi.indirectOnly);
                configuration.Add(rtgiActive);
                if (rtgiActive) {
                    const auto& rt = settings.rtgi;
                    configuration.Add(rt.samples); configuration.Add(rt.halfResolution);
                    if (rt.halfResolution) {
                        configuration.Add(rt.geometryUpsampling);
                        if (rt.geometryUpsampling) {
                            configuration.Add(rt.planeTolerance);
                            configuration.Add(rt.upsampleNormalThreshold);
                        }
                    }
                    configuration.Add(rt.maxDistance); configuration.Add(rt.normalBias);
                    configuration.Add(rt.radianceClamp); configuration.Add(rt.historyWeight);
                    configuration.Add(rt.sunShadows);
                    configuration.Add(rt.technique);
                    configuration.Add(rt.Hybrid());
                    if (rt.Hybrid()) {
                        configuration.Add(rt.secondBounceBudget); configuration.Add(rt.secondBounceHistory);
                        configuration.Add(rt.secondBounceGain); configuration.Add(rt.bounceView);
                    }
                    configuration.Add(cacheActive);
                    if (cacheActive) {
                        configuration.Add(rt.cacheStrength); configuration.Add(rt.cacheFeedback);
                        configuration.Add(rt.cacheProbesPerFrame); configuration.Add(rt.cacheRaysPerProbe);
                        configuration.Add(rt.cacheOnly);
                        configuration.Add(mState->capabilities.rtgi.cache.largeScene);
                        configuration.Add(mState->capabilities.rtgi.cache.sleeping);
                    }
                    if (rt.Guided()) {
                        configuration.Add(rt.varianceStrength); configuration.Add(rt.sampleEmitters);
                        configuration.Add(rt.emitterCandidates); configuration.Add(rt.emitterRate);
                        configuration.Add(rt.skinnedOcclusion); configuration.Add(rt.skinnedBounce);
                        configuration.Add(rt.poseResponse); configuration.Add(rt.adaptive);
                        configuration.Add(rt.stableRate); configuration.Add(rt.noiseThreshold);
                        configuration.Add(rt.debug);
                    }
                }
                configuration.Add(giLighting.mode); configuration.Add(giLighting.quality);
                configuration.Add(screenSky); configuration.Add(screenGi.DebugView());
                configuration.Add(screenGi.skyMode); configuration.Add(screenGi.skyIntensity);
                configuration.Add(screenGi.skyContribution);
                configuration.Add(rayView);
                configuration.Add(independent);
                configuration.Add(emitterPreview);
                if (independent) {
                    configuration.Add(directGain);
                    configuration.Add(direct.emitterCount);
                    if (direct.unifiedActive) {
                        configuration.Add(direct.pointCount); configuration.Add(direct.spotCount);
                        configuration.Add(settings.localLightShare);
                    }
                    if (adaptiveDi) {
                        configuration.Add(settings.diImportance);
                        configuration.Add(settings.diStability);
                        configuration.Add(settings.diVisibilityBudget);
                        if (enhancedDi) {
                            configuration.Add(settings.emitterRange);
                            configuration.Add(settings.emitterDirection);
                            configuration.Add(settings.emitterSpecular);
                            configuration.Add(settings.emitterRoughness);
                            configuration.Add(settings.emitterCalibration);
                            if (stableDi) {
                                configuration.Add(settings.emitterSpecularImportance);
                                configuration.Add(settings.emitterSpecularHistory);
                                configuration.Add(settings.emitterSpecularResponse);
                                configuration.Add(emitterStatus.localVisibilityMask);
                                if (emitterStatus.localVisibilityMask) {
                                    configuration.Add(localDistance);
                                    configuration.Add(emitterStatus.localVisibilityQuality);
                                    configuration.Add(emitterStatus.localPenumbra);
                                    configuration.Add(settings.localVisibilityOnly);
                                }
                            }
                        }
                    }
                    configuration.Add(emitterPath);
                }
                if (restirActive) {
                    configuration.Add(sampler.restirCandidates); configuration.Add(sampler.restirHistory);
                    configuration.Add(sampler.restirNeighbors); configuration.Add(sampler.restirRadius);
                    if (sampler.restirV2 || direct.unifiedActive) {
                        configuration.Add(sampler.restirAdaptive); configuration.Add(sampler.restirMinCandidates);
                        configuration.Add(sampler.restirCorrection); configuration.Add(sampler.restirRecovery);
                    }
                }
                configuration.Add(ddgiActive);
                if (ddgiActive) {
                    configuration.Add(probes.counts); configuration.Add(probes.raysPerProbe);
                    configuration.Add(probes.probesPerFrame); configuration.Add(indirectOnly);
                    configuration.Add(probes.intensity); configuration.Add(probes.visibilityPower);
                    configuration.Add(probes.normalBias); configuration.Add(probes.viewBias);
                    configuration.Add(probes.classification); configuration.Add(probes.relocation);
                    configuration.Add(probes.multiBounce); configuration.Add(probes.feedback);
                    configuration.Add(probes.clearance);
                    configuration.Add(probeMarkers); configuration.Add(mState->capabilities.ddgi.largeScene);
                    configuration.Add(probes.skinnedOcclusion);
                    if (probes.skinnedOcclusion) {
                        configuration.Add(probes.skinnedBounce);
                        configuration.Add(probes.skinnedRadius);
                        configuration.Add(probes.skinnedResponse);
                    }
                    configuration.Add(probes.schedule);
                    if (probes.schedule == DdgiSchedule::LocalPriority) {
                        configuration.Add(probes.localBudget);
                        configuration.Add(probes.localRadius);
                    }
                    configuration.Add(mState->capabilities.ddgi.emitterCount);
                    configuration.Add(probes.emitterPolicy);
                    configuration.Add(emitterPath);
                    configuration.Add(nearGrid); configuration.Add(probes.nearScale);
                    configuration.Add(probes.nearBudget); configuration.Add(probes.fastResponse);
                    configuration.Add(probes.adaptiveUpdates); configuration.Add(probes.convergenceThreshold);
                    configuration.Add(probes.rapidRelight); configuration.Add(mState->capabilities.ddgi.sleeping);
                    configuration.Add(probes.skyMode); configuration.Add(probes.skyIntensity);
                    configuration.Add(probes.skyContribution); configuration.Add(probes.skyRadianceClamp);
                    configuration.Add(probeView);
                }
                configuration.Add(screenGi.intensity); configuration.Add(screenGi.radius);
                configuration.Add(screenGi.method);
                configuration.Add(screenGi.rayCount);
                configuration.Add(screenGi.sliceCount);
                configuration.Add(screenGi.sliceSteps);
                configuration.Add(screenGi.thickness);
                if (screenGi.method == ScreenSpaceGiMethod::RadianceCascades) {
                    const auto& rc = screenGi.rc;
                    configuration.Add(rc.cascadeCount); configuration.Add(rc.probeSpacing);
                    configuration.Add(rc.baseDirections); configuration.Add(rc.steps);
                    configuration.Add(rc.intervalScale); configuration.Add(rc.thickness);
                    configuration.Add(rc.temporalWeight); configuration.Add(rc.debugView);
                    configuration.Add(rc.debugCascade);
                }
                configuration.Add(settings.iblEnabled); configuration.Add(settings.particlesEnabled); configuration.Add(settings.frustumCullingEnabled);
                configuration.Add(settings.gpuInstancingEnabled);
                configuration.Add(settings.gpuDrivenEnabled);
                configuration.Add(settings.clusterLodEnabled);
                configuration.Add(settings.clusterLodPixelError);
                configuration.Add(settings.clusterStreamingEnabled);
                configuration.Add(settings.clusterStreamBudgetMiB);
                configuration.Add(settings.hlodEnabled);
                configuration.Add(settings.hlodPixelError);
                configuration.Add(settings.mosaicEnabled); configuration.Add(settings.taaHistoryWeight);
                configuration.Add(settings.bloomExposure); configuration.Add(settings.bloomStrength);
                configuration.Add(settings.bloom.threshold); configuration.Add(settings.bloom.softKnee);
                configuration.Add(settings.bloom.spread); configuration.Add(settings.bloom.clamp);
                configuration.Add(eyeActive);
                if (eyeActive) {
                    configuration.Add(eyeSettings.minEv); configuration.Add(eyeSettings.maxEv);
                    configuration.Add(eyeSettings.speedUp); configuration.Add(eyeSettings.speedDown);
                    configuration.Add(eyeSettings.compensation);
                    configuration.Add(eyeSettings.lowPercent); configuration.Add(eyeSettings.highPercent);
                }
                configuration.Add(volumeActive);
                if (volumeActive) {
                    configuration.Add(volumeSettings.density); configuration.Add(volumeSettings.scatteringStrength);
                    configuration.Add(volumeSettings.anisotropy); configuration.Add(volumeSettings.maxDistance);
                    configuration.Add(volumeSettings.stepCount);
                }
                configuration.Text(mState->capabilities.skybox.activeAsset);
                const auto& sky = settings.environment.atmosphere;
                configuration.Add(sky.enabled);
                if (sky.enabled) {
                    configuration.Add(sky.useTimeOfDay); configuration.Add(sky.animateTime); configuration.Add(sky.clouds);
                    configuration.Add(sky.timeHours); configuration.Add(sky.dayLengthSeconds); configuration.Add(sky.latitude);
                    configuration.Add(sky.overrideCycleSpeed); configuration.Add(sky.overrideDayLengthSeconds);
                    configuration.Add(sky.northDegrees); configuration.Add(sky.dayOfYear); configuration.Add(sky.sunIntensity);
                    configuration.Add(sky.rayleigh); configuration.Add(sky.mie); configuration.Add(sky.ozone);
                    configuration.Add(sky.cloudCoverage); configuration.Add(sky.cloudDensity); configuration.Add(sky.cloudHeight);
                    configuration.Add(sky.windSpeed); configuration.Add(sky.windDegrees); configuration.Add(sky.cloudShadow);
                }
                configuration.Add(sunSettings.diskEnabled); configuration.Add(sunSettings.diameterDegrees);
                configuration.Add(sunSettings.diskIntensity); configuration.Add(sunSettings.haloIntensity);
                configuration.Add(sunSettings.lensFlareEnabled); configuration.Add(sunSettings.flareIntensity);
                configuration.Add(sunSettings.ghostIntensity); configuration.Add(sunSettings.streakIntensity);
                configuration.Add(settings.environment.backgroundEv);
                configuration.Add(settings.environment.intensity); configuration.Add(settings.environment.diffuseIntensity);
                configuration.Add(settings.environment.specularIntensity); configuration.Add(settings.environment.tint);
                configuration.Add(settings.environment.saturation); configuration.Add(settings.environment.rotationDegrees);
                configuration.Add(settings.environment.ignoreSceneOverride); configuration.Add(settings.toneMapping.acesEnabled);
                configuration.Add(settings.toneMapping.acesCurve); configuration.Add(sceneUniforms.directionalShadow);
                configuration.Add(mShadowMap.resolution);
                configuration.Add(contactState.mode); configuration.Add(contactState.rayLength);
                configuration.Add(contactState.maxDistance); configuration.Add(contactState.normalBias);
                configuration.Add(contactState.strength); configuration.Add(contactState.halfResolution);
                configuration.Add(contactState.skinned); configuration.Add(contactState.showMask);
                context.settings = configuration.value;
                ProfileHash sceneCamera;
                sceneCamera.Add(reinterpret_cast<uintptr_t>(mSceneRenderer.Source()));
                sceneCamera.Add(sceneUniforms.camera); sceneCamera.Add(profileProjection);
                sceneCamera.Add(sceneUniforms.occlusionTargetAndRadius);
                sceneCamera.Add(sceneUniforms.iblEnabled); sceneCamera.Add(sceneUniforms.environment);
                for (uint32_t i = 0; i < sceneUniforms.lightCount; ++i) sceneCamera.Add(sceneUniforms.lights[i]);
                const auto hashBatch = [&](const RenderBatch& batch) {
                    sceneCamera.Add(batch.meshIndex); sceneCamera.Add(batch.materialIndex); sceneCamera.Add(batch.transform);
                    sceneCamera.Add(batch.ditherFade); sceneCamera.Add(batch.clipPlane); sceneCamera.Add(batch.boneBaseIndex);
                    sceneCamera.Add(batch.isPortalClone); sceneCamera.Add(batch.mainViewOnly);
                    sceneCamera.Add(batch.castShadow);
                    if (batch.materialIndex < drawMaterials.size()) {
                        const auto& material = drawMaterials[batch.materialIndex];
                        if (batch.materialInstance) {
                            const auto& p = batch.materialInstance->properties;
                            sceneCamera.Add(MaterialUniform(p));
                            sceneCamera.Add(p.useSpecularTextures);
                            sceneCamera.Add(p.useExtensionTextures);
                            sceneCamera.Add(material.specularTexture);
                            sceneCamera.Add(material.specularColorTexture);
                        }
                        sceneCamera.Add(material.baseColorFactor); sceneCamera.Add(material.emissiveFactor);
                        sceneCamera.Add(material.metallicFactor); sceneCamera.Add(material.roughnessFactor);
                        sceneCamera.Add(material.alphaCutoff); sceneCamera.Add(material.alphaBlend);
                        sceneCamera.Add(material.baseColorTexture); sceneCamera.Add(material.normalTexture);
                        sceneCamera.Add(material.metalRoughTexture); sceneCamera.Add(material.occlusionTexture); sceneCamera.Add(material.emissiveTexture);
                    }
                };
                const auto hashBatches = [&](const auto& batches) {
                    sceneCamera.Add(batches.size());
                    for (const auto& batch : batches) hashBatch(batch);
                };
                if (gpuStatic) sceneCamera.Add(mSceneManager->StaticDrawRevision());
                hashBatches(finalBatches); hashBatches(skinnedBatches); hashBatches(shadowBatches);
                if (indexedSun) {
                    if (sunJob) sunJob->Wait();
                    for (const auto& layer : mMainShadowCasters) {
                        sceneCamera.Add(layer.size());
                        for (const auto* batch : layer) hashBatch(*batch);
                    }
                }
                sceneCamera.Add(mState->effects.speedFactor); sceneCamera.Add(mState->effects.deathFactor);
                if (volumeLens) {
                    sceneCamera.Add(mFocusVolume.centerAndStrength); sceneCamera.Add(mFocusVolume.radiiAndYaw);
                    sceneCamera.Add(mFocusVolume.apexAndBlend); sceneCamera.Add(mFocusVolume.coneVectorAndSrgb);
                }
                for (const auto& matrix : temporalBones) sceneCamera.Add(matrix);
                sceneCamera.Add(portalEnabledForFrame); sceneCamera.Add(portal2EnabledForFrame);
                if (portalEnabledForFrame) sceneCamera.Add(mPortalSurfaceTransform);
                if (portal2EnabledForFrame) sceneCamera.Add(mPortal2SurfaceTransform);
                if (portalEnabledForFrame || portal2EnabledForFrame || hasCheckpoint || !mPortalShardVisuals.empty())
                    sceneCamera.Add(mState->effects.portalEffectTime);
                context.sceneCamera = sceneCamera.value;
                auto portalBranch = [&](const char* name, bool configured, bool viewEnabled, bool visibleForFrame) {
                    using State = FrameGraph::BranchState;
                    frameGraph->branches.push_back({name, !configured ? State::NotConfigured :
                        !viewEnabled ? State::DiagnosticView : !visibleForFrame ? State::Culled : State::Active});
                };
                portalBranch("Portal A", mPortalEnabled, portalEnabledForFrame, portalVisibleForFrame);
                portalBranch("Portal B", mPortal2Enabled, portal2EnabledForFrame, portal2VisibleForFrame);
                FrameGraphCapture capture(frameGraph);
                capture.Image(colorTarget.image, "Swapchain", mWindow.swapchainExtent, mWindow.swapchainFormat, 1, false, true);
                capture.Image(finalSceneTarget.image, "Viewport output", mSceneOutputExtent, mWindow.swapchainFormat);
            }
            PortalWaveTimeline checkpointWave;
            if (hasCheckpoint && mCheckpointReplica.groundNormal.y > 0.0f) {
                checkpointWave = {mCheckpointReplica.origin + mCheckpointReplica.groundOffset,
                    checkpointAge - CheckpointSurfacePass::strike.y};
            }
            const auto portalEffects = CollectPortalEffects(dt, frameRenderMode, portalShardClipFromWorld, checkpointWave);
            PortalWavePass portalWavePass{
                PrepareGroundPass(mPortalGround, portalEffects.wave, rigidCandidates, mState->effects.portalTransition.bodyId),
                PrepareGroundPass(mCheckpointGround, portalEffects.checkpointGround, rigidCandidates, mCheckpointBodyId),
                mPortalWaveMask.image, mPortalShardSceneCopy.image, mPortalGroundPipe.handle, mPortalGroundLayout.handle,
                {mPortalTargets[0].waveSet, mPortalTargets[1].waveSet, mPortalTargets[2].waveSet, mPortalTargets[3].waveSet},
                mPortalWaveSurfacePipe.handle};
            portalWavePass.portalSceneCopy = mPortalViewSceneCopy.image ? mPortalViewSceneCopy.image : portalWavePass.sceneCopy;
            PortalGradeHandoff::Blend grade{portalEffects.filter.amount};
            if (renderingGameCamera && defaultMode && !restrictedPlayerView && mPortalPreviewPairLinked) {
                grade = mPortalGradeHandoff.Update(portalEffects.filter, mState->effects.portalOpeningSequence,
                    portalVisibleForFrame || portal2VisibleForFrame, cameraHandedOff);
            } else {
                // The shared coverage target will no longer contain the gameplay mask.
                mPortalGradeHandoff = {};
            }
            portalWavePass.cameraDescriptor = grade.historyWeight > 0.0f ? mHandoffPostDesc : mCameraPostDesc;
            portalWavePass.handoffMask = mPortalGradeMask.image;
            portalWavePass.handoffExtent = mPortalGradeExtent;
            portalWavePass.captureHandoff = grade.captureMask;
            // The portal preview does not contain the main camera's glass
            // overlay. Reveal it with the ordinary handoff instead of popping
            // a fully refracting facet into the center on the first exit frame.
            if (grade.historyWeight > 0.0f)
                for (auto& shard : mPortalShardVisuals)
                    shard.material.opacity *= 1.0f - grade.historyWeight;
            if (hasCheckpoint) AppendCheckpointShards(checkpointAge);
            const auto handoffExit = renderingGameCamera && mPortalPreviewPairLinked
                ? mState->camera.PortalExitBackfaceToSkip() : std::nullopt;
            const PortalShardPass portalShardPass{
                mPortalShardVisuals,
                mPortalShardSceneCopy.image,
                mPortalShardPipe.handle, mPortalShardSceneCopyDesc,
                {portalEnabledForFrame ? &mPortalSurfaceTransform : nullptr,
                    portal2EnabledForFrame ? &mPortal2SurfaceTransform : nullptr},
                mPortalViewShardCopyDesc, mPortalBackfacePipe.handle,
                {mSsaoPortalDepth.image, mSsaoPortalDepth.view},
                mPortalBackfaceDepthPipe.handle, mSsaoPortalDescriptor,
                handoffExit ? &*handoffExit : nullptr
            };
            const auto surfaceParticles = std::span<const CheckpointSurfaceParticle>(mCheckpointReplica.surfaceParticles);
            // The locator is procedural and can be drawn while surface projection is pending.
            const bool drawCheckpointSurface = placingCheckpoint || (hasCheckpoint && !surfaceParticles.empty());
            const CheckpointSurfacePass checkpointSurface{
                surfaceParticles, mCheckpointSurfaceDirty, mCheckpointSurfaceBuffer.buffer,
                mCheckpointSurfacePipe.handle, mSkinnedPipeLayout.handle, mCheckpointSurfaceDesc,
                {mCheckpointReplica.crown, placingCheckpoint ? std::max(0.1f, mCheckpointReplica.bottomOffset) : 0.0f},
                mCheckpointReplica.groundOffset, mCheckpointReplica.groundNormal
            };
            const bool gameCameraView = renderingGameCamera && defaultMode;
            const bool freeFlight = mState->camera.FreeFlightOwnsDriveInput();
            const bool gameCameraInput = gameCameraView && mState->frame.runGameplay && mInputSystem &&
                GameViewportAcceptsGameplayInput() && !editorCapturesKeyboard;
            const bool clearScan = (mSceneScannerEnabled || mRestrictedPlayerViewAvailable) && gameCameraInput &&
                mInputSystem->IsActionPressed("CameraScanClear");
            RestrictedViewDepthCapture revealCapture{};
            if (clearScan) {
                if (!mRestrictedViewSnapshots.empty()) {
                    WaitForSceneResources(sceneResourcesIdle);
                    mRestrictedViewSnapshots.clear();
                }
                mSceneScanCapture.Clear();
                mRoundScanNeedsPress = true;
            } else if (mRestrictedPlayerViewAvailable && freeFlight && gameCameraInput &&
                mInputSystem->IsActionPressed("CaptureRestrictedViewFrustum")) {
                revealCapture = AppendRestrictedViewSnapshot(sceneUniforms, profileProjection);
            }
            auto ssaoPass = PrepareSsaoPass(frameRenderMode, restrictedPlayerView, useGtao, aoParameters);
            if (pathActive) ssaoPass.enabled = false;
            RestrictedPlayerView restrictedView{};
            std::vector<RenderBatch> playerRigid, playerSkinned;
            if (restrictedPlayerView) {
                const auto ao = ssaoPass.RestrictedInput().view;
                const auto scattering = volumeActive ? mVolumetricLighting.Scattering().view : ao;
                restrictedView = PrepareRestrictedPlayerView(ao, scattering, projectionExtent, sceneResourcesIdle);
                if (mSceneManager && !mRestrictedPlayerPath.empty()) {
                    const auto player = mSceneManager->find_entity(mRestrictedPlayerPath.c_str());
                    if (IsEntityAlive(player)) {
                        const auto attachedEntities = scene_hierarchy::Subtree(player);
                        const auto entityId = [](flecs::entity entity) { return entity.id(); };
                        const auto bodyId = player.has<CompoundParent>() ? player.get<CompoundParent>().bodyID
                            : player.has<PhysicsBody>() ? player.get<PhysicsBody>().bodyID : UINT32_MAX;
                        const auto belongsToPlayer = [&](const RenderBatch& batch) {
                            if (!batch.entityId || batch.isPortalClone || batch.mainViewOnly) return false;
                            return batch.attachedEntityId == player.id() ||
                                (bodyId != UINT32_MAX && batch.compoundBodyID == bodyId) ||
                                std::ranges::find(attachedEntities, batch.entityId, entityId) != attachedEntities.end();
                        };
                        std::ranges::copy_if(finalBatches, std::back_inserter(playerRigid), belongsToPlayer);
                        std::ranges::copy_if(skinnedBatches, std::back_inserter(playerSkinned), belongsToPlayer);
                    }
                }
                restrictedView.rigid = playerRigid;
                restrictedView.skinned = playerSkinned;
            }
            const bool scannerView = mSceneScannerEnabled && gameCameraView && freeFlight;
            const bool scannerInput = mSceneScannerEnabled && gameCameraInput;
            const bool canScan = scannerView && scannerInput;
            if (!clearScan && canScan && mInputSystem->IsActionPressed("CameraScan")) {
                mRoundScanNeedsPress = false;
            }
            const auto scanTime = std::chrono::steady_clock::now();
            const bool gaussianBurst = canScan && !clearScan && mInputSystem->IsActionPressed("CameraScanGaussian") &&
                scanTime >= mGaussianScanReadyAt;
            const bool roundHeld = canScan && !mRoundScanNeedsPress && mInputSystem->IsActionHeld("CameraScan");
            mSceneScanDelay = roundHeld ? mSceneScanDelay - dt : 0.0f;
            const bool captureRequested = gaussianBurst || (roundHeld && mSceneScanDelay <= 0.0f);
            if (captureRequested && !mSceneScanCapture.Points()) {
                mSceneScannerEnabled = mSceneScanCapture.Configure(mWindow, mAllocator,
                    mPipeLayout.handle, mSkinnedPipeLayout.handle, mCmdBuffers.size());
            }
            const bool captureScan = captureRequested && mSceneScanCapture.Points();
            if (captureScan) {
                if (gaussianBurst) mGaussianScanReadyAt = scanTime + std::chrono::seconds(3);
                else mSceneScanDelay = 1.0f / 20.0f;
            }
            const bool showScanner = (scannerView || restrictedPlayerView) && mSceneScanCapture.Points() &&
                (captureScan || mSceneScanCapture.Count() > 0);
            if (showScanner && mSceneScanOutputFormat != mWindow.swapchainFormat) {
                if (mSceneScanOutputFormat != VK_FORMAT_UNDEFINED) WaitForSceneResources(sceneResourcesIdle);
                mSceneScanDraw.Configure(mWindow, mWindow.swapchainFormat, true);
                mSceneScanOutputFormat = mWindow.swapchainFormat;
            }
            const bool smoothScan = showScanner && (mSceneScanCapture.HasGaussian() || (captureScan && gaussianBurst));
            if (smoothScan && mSceneScanSmoothing.NeedsConfigure(mSceneOutputExtent, mWindow.swapchainFormat)) {
                WaitForSceneResources(sceneResourcesIdle);
                mSceneScanSmoothing.Configure(mWindow, mAllocator, mSceneOutputExtent, mWindow.swapchainFormat, mCmdBuffers.size());
            }
            if (!smoothScan) mSceneScanSmoothing.InvalidateHistory();
            const SceneScanFrame scanFrame{mSceneScanCapture, mSceneScanDraw, profileProjection,
                captureScan, roundHeld || gaussianBurst, gaussianBurst, mFrameIndex, mState->render.sceneScanner,
                smoothScan ? &mSceneScanSmoothing : nullptr};
            // The slot fence was waited above. Each submitted view gets
            // its own opaque range and up to one draw per sun cascade.
            auto& stream = mRigidStreams[mFrameIndex];
            if (sunJob) sunJob->Wait();
            static const bool gpuSun = !std::getenv("STEER_DISABLE_SUN_GPU");
            if (gpuSun && indexedSun && gpuStatic && mGpuShadowPipe.handle &&
                std::any_of(mMainShadowCasters.begin(), mMainShadowCasters.end(),
                    [](const auto& layer) { return layer.size() >= PortalDirectionalShadowPass::minGpuCasters; }) &&
                mSunGpu.Prepare(mWindow, mAllocator, *gpuStatic, mShadowMap.resolution,
                    {mShadowMap.layerViews[0].handle, mShadowMap.layerViews[1].handle, mShadowMap.layerViews[2].handle})) {
                portalShadowPass.gpu = &mSunGpu;
                portalShadowPass.gpuPipeline = mGpuShadowPipe.handle;
                portalShadowPass.gpuPixelError = gpuStatic->LodEnabled() ? mState->render.clusterLodPixelError : 0.f;
                for (uint32_t i = 0; i < mMainShadowCasters.size(); ++i) {
                    const auto& last = mSunGpu.LastStats(i);
                    sunStats.gpuOccluded += last.occluded;
                    sunStats.gpuLodDraws += last.lodDraws;
                    sunStats.gpuDraws += last.draws;
                    sunStats.gpuTriangles += last.triangles;
                }
            }
            const bool batchRigid = mState->render.gpuInstancingEnabled && mMaxDrawIndirectCount != 0;
            size_t budget = 0;
            if (batchRigid) {
                const auto reserveView = [&](const glsl::SceneUniform& camera, size_t visible) {
                    budget += visible;
                    if (indexedSun) {
                        for (const auto& layer : mMainShadowCasters) budget += layer.size();
                    } else if (camera.directionalShadow.raster.z >= 0.5f)
                        budget += shadowBatches.size() * (kCascadeCount - 1);
                };
                reserveView(sceneUniforms, finalBatches.size());
                if (portalVisibleForFrame) reserveView(portalSceneUniform, portalBatches.size());
                if (portal2VisibleForFrame) reserveView(portal2SceneUniform, portal2Batches.size());
                for (const auto* views : {&portalNestedViews, &portal2NestedViews})
                    for (const auto& view : *views)
                        if (view) reserveView(view->camera, view->batches.size());
            }
            stream.Begin(mAllocator, budget, mMaxDrawIndirectCount);
            const RigidInstancing instancing{stream, mInstancedPipe.handle, mInstancedShadowPipe.handle, gpuStatic};
            if (volumeLens && !mFocusVolumePipe.handle)
                mFocusVolumePipe = create_speed_post_pipeline(mWindow, mSpeedPostPipeLayout.handle, cfg::kFocusVolumeFragShaderPath);
            const auto recordAndSubmit = [&](UiRecording* ui) {
                record_commands(
                    mCmdBuffers[mFrameIndex],
                    currentOpaque,
                    colorTarget,           // 现在的 Swapchain 目标
                    depthTarget,
                    mSceneExtent,
                    mWindow.swapchainExtent,
                    mSceneUBO.buffer,
                    sceneUniforms,
                    mPipeLayout.handle,
                    mSceneDescriptors,
                    mMeshPositions,
                    mMeshTexCoords,
                    mMeshNormals,
                    mMeshIndices,
                    mModel.meshes,
                    drawMaterials,
                    drawDescriptors,
                    finalBatches,
                    shadowBatches,
                    mBloom,
                    mCompositePipe.handle,
                    mCompPipeLayout.handle,
                    mCompositeDescriptors[bloomActive][mFrameIndex],
                    ImageAndView{ mOffscreenImage.image, mOffscreenImage.view },
                    ImageAndView{ mBrightImage.image, mBrightImage.view },

                    // ==========================================================
                // 【新增】：传递给 rendering.cpp 的 SSR 资源参数
                // ==========================================================
                    ImageAndView{ mNormalImage.image, mNormalImage.view },  // aNormalImage
                    ImageAndView{ mSsrOutputImage.image, mSsrOutputImage.view }, // aSsrOutput
                    mSsrPipe.handle,                                        // aSsrPipe
                    mSsrPipeLayout.handle,                                  // aSsrLayout
                    mSsrDescriptors[mFrameIndex],                           // aSsrDS
                    // ==========================================================
                    ssaoPass,
                    mState->render.ssrEnabled && !pathActive,
                    // 【注意这里的变化】：
                    // 原本这里传的是 finalSceneTarget，现在 Composite 必须输出到 mCompositeOutputImage
                    ImageAndView{ mCompositeOutputImage.image, mCompositeOutputImage.view },

                    clearColor,                    // VkClearColorValue aClearColor
                    bloomActive ? mState->render.bloomStrength : 0.0f,
                    mState->render.bloom,
                    eyeStatus.exposure,
                    displayToneMapping,
                    editorBackdrop,
                    mBufferViewPipe.handle,
                    mSpeedPostPipeLayout.handle,
                    mBufferViewDescriptors[reflectionDebug ? 1 : view_mode::IsBuffer(ActiveRenderMode()) ?
                        ActiveRenderMode() - view_mode::SSAO : 0][mFrameIndex],

                    // 【新增】：将极速管线和目标传给 rendering.cpp
                    volumeLens ? mFocusVolumePipe.handle : mSpeedPostPipe.handle,
                    mSpeedPostPipeLayout.handle,
                    mSpeedPostDescriptors[mFrameIndex],
                    glsl::CameraPostParameters{
                        .speedFactor = editorBackdrop ? 0.0f : mState->effects.speedFactor,
                        .deathFactor = editorBackdrop ? 0.0f : mState->effects.deathFactor,
                        .portalStrength = grade.amount,
                        .portalTime = portalEffects.filter.time,
                        .highSpeedPortalGrade = portalEffects.filter.highSpeedCrossing ? 1.0f : 0.0f,
                        .portalHistoryWeight = grade.historyWeight},
                    volumeLens ? &mFocusVolume : nullptr,
                    portalWavePass,
                    finalSceneTarget,    // 极速特效输出到最终

                    // --- 剩下的原有参数 ---
                    mVisResolvePipe.handle,          // 这里的顺序要核对你的 rendering.cpp
                    mPostDescriptors[mFrameIndex],
                    mPostPipeLayout.handle,
                    mShadowPipe.handle,
                    mShadowMap,
                    mState->render.particlesEnabled&& ActiveRenderMode() == 0,
                    mParticlePipe.handle,
                    allParticles,
                    mDebugLinePipe.handle,
                    mDebugRenderer,
                    // Skeletal skinning
                    currentSkinned,
                    mSkinnedPipeLayout.handle,
                    boneFrame.descriptor,
                    & mMeshJointIndices,
                    & mMeshJointWeights,
                    & skinnedBatches,
                    mShadowSkinnedPipe.handle,
                    mSkyboxPipe.handle,
                    mSkyboxPipeLayout.handle,
                    skyViews.sky,
                    mSkyboxVBO.buffer,
                    mState->render.environment.backgroundEv,
                    portalVisibleForFrame,
                    &portalSceneUniform,
                    &portalNestedViews,
                    &portalBatches,
                    &portalTargets[0].color,
                    &portalTargets[0].bright,
                    &portalTargets[0].normal,
                    &portalTargets[0].depth,
                    &portalTargets[1].color,
                    &portalTargets[1].bright,
                    &portalTargets[1].normal,
                    &portalTargets[1].depth,
                    mPortalSurfacePipe.handle,
                    mPortalTargets[0].surfaceSet,
                    mPortalTargets[1].surfaceSet,
                    mPortalSurfaceAsset->firstMesh,
                    &mPortalSurfaceTransform,
                    portal2VisibleForFrame,
                    &portal2SceneUniform,
                    &portal2NestedViews,
                    &portal2Batches,
                    &portalTargets[2].color,
                    &portalTargets[2].bright,
                    &portalTargets[2].normal,
                    &portalTargets[2].depth,
                    &portalTargets[3].color,
                    &portalTargets[3].bright,
                    &portalTargets[3].normal,
                    &portalTargets[3].depth,
                    mPortalTargets[2].surfaceSet,
                    mPortalTargets[3].surfaceSet,
                    &mPortal2SurfaceTransform,
                    mState->effects.portalEffectTime,
                    &mGpuTimer, static_cast<uint32_t>(mFrameIndex), &antiAliasing, frameGraph,
                    portalShardPass.shards.empty() && !portalEnabledForFrame && !portal2EnabledForFrame ? nullptr : &portalShardPass,
                    drawCheckpointSurface ? &checkpointSurface : nullptr,
                    mState->render.path == RenderPath::Deferred ? &mDeferred : nullptr, &mComposition, frameGraph ? &mPassTimer : nullptr,
                    giEnabled ? &giFrame : nullptr, dlssActive ? &mDlss : nullptr, dlssActive ? &mTemporalAa : nullptr,
                    eyeActive ? &mEyeMeter : nullptr, volumeActive ? &volumeFrame : nullptr, &portalResolution, &portalShadowPass,
                    &mSsrDepthHierarchy, showScanner ? &scanFrame : nullptr,
                    restrictedPlayerView ? &restrictedView : nullptr, revealCapture.target.image ? &revealCapture : nullptr,
                    &instancing, rayQueryActive ? &mRayQueryScene : nullptr, ddgiActive ? &mDdgi : nullptr,
                    emittersActive || independent ? &mEmitters : nullptr, ui,
                    reflectionsActive ? &mRayReflections : nullptr, drone.pipeline ? &drone : nullptr,
                    pathActive ? &mPathTracer : nullptr
                );
                stream.Flush(mAllocator);
                submit_commands(mWindow,
                    mCmdBuffers[mFrameIndex],
                    mFrameDone[mFrameIndex].handle,
                    mImageAvailable[mFrameIndex].handle,
                    mRenderFinished[imageIndex].handle);
            };
            if (mThreadedFrame) {
                // The render thread owns the primary pool and queue through submit.
                // Publish UI either as a finished secondary or as an exception.
                std::packaged_task<VkCommandBuffer()> overlay([&] { return mUiCommands.Record(mWindow, mFrameIndex); });
                UiRecording ui{imguiRenderer.BackgroundClearColor(), imguiRenderer.UsesSrgbOutput(), overlay.get_future()};
                auto frame = mRenderWorker.Dispatch([&] { recordAndSubmit(&ui); });
                overlay();
                frame.Wait();
            } else {
                recordAndSubmit(nullptr);
            }
            stats.sunShadows = sunStats;
            mState->renderStats.indirectCalls = stream.CallCount() + (gpuStatic ? gpuStatic->Calls() : 0);
            mState->renderStats.indirectCommands = stream.CommandCount() + stats.gpuDraws;
            mState->renderStats.indirectInstances = stream.InstanceCount() + stats.gpuDraws;
            if (frameGraph) {
                frameGraph->comparison = mProfileHistory.Summaries();
                if (!mPassTimer.Supported() || mFrameGraph.passes.empty() || !SameProfileLayout(mFrameGraph, *frameGraph)) mFrameGraph = *frameGraph;
                mPassGraphs[mFrameIndex] = std::move(*frameGraph);
            }
            if (drawCheckpointSurface) mCheckpointSurfaceDirty = false;
			//clear debug renderer data after uploading
            mDebugRenderer.Clear();

            mModelFrameSubmissions[mFrameIndex] = ++mLastModelSubmission;
            if (motionEnabled) mTemporalAa.Submitted();
            if (reflectionsActive) mRayReflections.Submitted();
            if (pathActive) mPathTracer.Submitted(mWindow, mAllocator, mState->capabilities.pathTracing);
            for (size_t i = 0; i < mPortalTemporal.size(); ++i) if (portalTemporalEnabled[i]) mPortalTemporal[i].Submitted();
            mGpuTimer.Submitted(static_cast<uint32_t>(mFrameIndex));
            if (frameGraph) mPassTimer.Submitted(static_cast<uint32_t>(mFrameIndex));
            const auto presentStart = std::chrono::steady_clock::now();
            present_results(mWindow.presentQueue, mWindow.swapchain,
                imageIndex, mRenderFinished[imageIndex].handle,
                mRecreateSwapchain);
            mFrameTimings.presentCallMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - presentStart).count();
            mPresentedFrame = !mRecreateSwapchain;
        }

        void Shutdown() override
        {
            if (mInputSystem) mInputSystem->ConfigureMouseCapture(false);
            // 1. 确保 GPU 已经完全停下，再开始拆除资源
            JoinSlotJob();
            vkDeviceWaitIdle(mWindow.device);
            mUiCommands = {};
            mGpuTimer.Shutdown();
            mDdgi.Shutdown();
            mEmitters.Shutdown();
            mRtgi.Shutdown();
            mRayReflections.Shutdown();
            mPathTracer.Shutdown();
            mSkyEnvironment.Shutdown();
            mRayQueryScene.Shutdown();
            mPassTimer.Shutdown(); mPassGraphs.clear();
            mScreenSpaceGi = {};
            mSsrDepthHierarchy = {};
            mRestrictedPlayerViewPipe = {};
            mFocusVolumePipe = {};
            mFocusVolume = {};
            mRestrictedViewMaskPipeline = {};
            mRestrictedPlayerViewLayout = {};
            mRestrictedPlayerViewInputsLayout = {};
            mRestrictedPlayerViewInputSets.clear();
            mRestrictedPlayerDepth.Shutdown();
            mDroneDepth.Shutdown();
            mDroneTerrainView.reset();
            mScanDronePipe = {};
            mScanDroneLayout = {};
            mScanDroneSets.clear();
            mScanDroneDepthLayout = {};
            mRestrictedViewSnapshots.clear();
            mRestrictedViewSnapshotLayout = {};
            mRestrictedViewMask = {};
            mRestrictedViewAo = {};
            mSceneScanSmoothing.Shutdown();
            mSceneScanDraw.Shutdown();
            mSceneScanCapture.Shutdown();
            mTemporalAa.Shutdown();
            for (auto& temporal : mPortalTemporal) temporal.Shutdown();
            mPortalTemporalAllocated = {};
            mPortalTargets = {};
            mCachedPortalTargets.clear();
            ResetPortalShadowResources();
            mSunGpu = {};
            mShadowMap = {};
            mGpuStatic = {};
            mRigidStreams.clear();
            mInstancedPipe = {};
            mInstancedShadowPipe = {};
            mGpuShadowPipe = {};
            mComposition.Shutdown();
            mBloom.Shutdown();
            mVolumetricLighting.Shutdown();
            mLastVolumeSettings.reset();
            mEyeMeter.Shutdown();
            ResetEyeAdaptation();
            mEyeAdaptationActive = false;
            mDlss.Shutdown();
            mDeferred.Shutdown();

            allParticles.clear();
            // trigger: clear all trigger volumes on shutdown
            mDebugRenderer.Shutdown(mAllocator);
            // Project switching rebuilds this host in the same process. Drop
            // callbacks and all ImGui-owned pointers before destroying its context.
#ifndef STEER_PLAYER_ONLY
            UIEditorWindow::ResetForNewProject();
            EngineUi::ResetForNewProject();
#endif
            ImGuiPreviewRenderer::ResetFontCache();
            SceneViewport::Reset();
            mRuntimeUiManager = nullptr;
            mRuntimeUiRenderer.reset();
            mRuntimeUiController.reset();
            if (mGameHudReset) mGameHudReset();
            mGameHudDraw = {};
            mGameHudReset = {};
            if (m_sceneViewportTexId) ImGui_ImplVulkan_RemoveTexture(m_sceneViewportTexId);
            m_sceneViewportTexId = VK_NULL_HANDLE;
            mFinalScene = {};
            ::imguiRenderer.Shutdown();

        }

        // add runtime-generated mesh (like the sphere) after Init()
        // returns the mesh index to pass to SceneManager::create_dynamic_entity()
        uint32_t add_runtime_mesh(const EngineMesh& mesh, const EngineMaterial& material = {})
        {
            EngineModel model;
            model.meshes.push_back(mesh);
            model.meshes.back().materialIndex = 0;
            model.materials.push_back(material);
            auto asset = UploadModelAsset("@runtime/" + std::to_string(++mProceduralAssetId), std::move(model));
            mRuntimeMatIndex = asset->firstMaterial;
            const auto index = asset->firstMesh;
            mWorldModelAssets.push_back(std::move(asset));
            return index;
        }

#include "ModelAssetResources.inl"

        // returns the material descriptor index assigned to the last add_runtime_mesh() call
        uint32_t get_runtime_mat_index() const { return mRuntimeMatIndex; }

        uint32_t get_material_count() const
        {
            return static_cast<uint32_t>(mModel.materials.size());
        }

        const EngineMaterial* GetSourceMaterial(uint32_t index) const {
            if (index >= mMaterialDescriptors.size() || !mMaterialDescriptors[index]) return nullptr;
            return &mModel.materials[index];
        }

        void SetPortalPreview(
            const glm::mat4& surfaceTransform,
            const glm::vec3& cameraPosition,
            const glm::vec3& cameraTarget,
            const glm::vec3& cameraUp = glm::vec3(0.0f, 1.0f, 0.0f),
            float fovDegrees = 75.0f)
        {
            mPortalEnabled = true;
            mPortal2Enabled = false;
            mPortalPreviewPairLinked = false;
            mPortalSurfaceTransform = surfaceTransform;
            mPortalCameraPosition = cameraPosition;
            mPortalCameraTarget = cameraTarget;
            mPortalCameraUp = glm::dot(cameraUp, cameraUp) > 0.0001f ? glm::normalize(cameraUp) : glm::vec3(0.0f, 1.0f, 0.0f);
            mPortalCameraFovDegrees = std::clamp(fovDegrees, 20.0f, 120.0f);
        }

        void SetPortalPreviewPair(
            const glm::mat4& firstSurfaceTransform,
            const glm::vec3& firstCameraPosition,
            const glm::vec3& firstCameraTarget,
            const glm::mat4& secondSurfaceTransform,
            const glm::vec3& secondCameraPosition,
            const glm::vec3& secondCameraTarget,
            const glm::vec3& cameraUp = glm::vec3(0.0f, 1.0f, 0.0f),
            float fovDegrees = 75.0f)
        {
            SetPortalPreview(firstSurfaceTransform, firstCameraPosition, firstCameraTarget, cameraUp, fovDegrees);
            mPortal2Enabled = true;
            mPortalPreviewPairLinked = true;
            mPortal2SurfaceTransform = secondSurfaceTransform;
            mPortal2CameraPosition = secondCameraPosition;
            mPortal2CameraTarget = secondCameraTarget;
            mPortal2CameraUp = glm::dot(cameraUp, cameraUp) > 0.0001f ? glm::normalize(cameraUp) : glm::vec3(0.0f, 1.0f, 0.0f);
            mPortal2CameraFovDegrees = std::clamp(fovDegrees, 20.0f, 120.0f);
        }

        void DisablePortalPreview()
        {
            mPortalEnabled = false;
            mPortal2Enabled = false;
            mPortalPreviewPairLinked = false;
        }

        // Allow application to pass in the input system
        void SetInputSystem(engine::InputSystem* sys) { mInputSystem = sys; }
        void SetFocusVolume(const glsl::FocusVolumeParameters& volume) { mFocusVolume = volume; }
        void SetGameContentUiEnabled(bool enabled) { mGameContentUiEnabled = enabled; }
        bool IsGameContentUiEnabled() const { return mGameContentUiEnabled; }

        // Keep the animation system paired with the active scene.
        void set_animation_system(engine::AnimationSystem* anim) { mAnimationSystem = anim; }

        // Native content owns its own bindings. Document imports use SceneManager::LoadModel.
        flecs::entity load_animated_model(const char* path,
            const glm::mat4& initialTransform = glm::mat4(1.0f)) {
            auto asset = AcquireModelAsset(path);
            return mSceneManager->load_animated_model(asset->model, asset->firstMesh,
                asset->firstMaterial, asset, initialTransform);
        }

        void SetState(RendererStateView* state) { this->mState = state; }
        const RenderSettings& GetRenderSettings() const { return mState->render; }
        bool RequestPathTracingReference(const std::filesystem::path& file) {
            return mState->render.path == RenderPath::PathTracing &&
                mPathTracer.RequestReference(file, mState->render.pathTracing, mState->capabilities.pathTracing);
        }
        void CancelPathTracingReference() {
            mPathTracer.CancelReference(mState->capabilities.pathTracing);
        }
        RenderSettings GetSaveRenderSettings() const { return SettingsForSave(mState->render, mState->capabilities.skybox); }
        void SetRenderSettings(const RenderSettings& settings) { mState->render = settings; }
        void SetAudioSystem(AudioSystem* audioSystem) {
            this->mAudioSystem = audioSystem;
            if (mRuntimeUiController) {
                mRuntimeUiController->SetAudioSystem(audioSystem);
            }
        }
        AudioSystem* GetAudioSystem() const { return mAudioSystem; }
        // 在 RenderSystem.hpp 内部添加该辅助函数
        void UpdateShadowDescriptor() {
            VkDescriptorImageInfo image{mShadowSampler.handle, mShadowMap.mainArray.view,
                VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = mSceneDescriptors;
            write.dstBinding = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.descriptorCount = 1;
            write.pImageInfo = &image;
            vkUpdateDescriptorSets(mWindow.device, 1, &write, 0, nullptr);
        }

        void ResetPortalShadowResources() {
            mPortalFarShadowImages = {};
            mPortalFarShadowHistories = {};
            mPortalFarShadowInitialized = {};
            mPortalShadowResolutions = {};
        }

        void ConfigureShadowMap(bool& sceneResourcesIdle) {
            const uint32_t resolution = ValidatedShadowMapResolution(mState->render.shadowMapResolution);
            if (resolution == mShadowMap.resolution) return;
            // All views share this array and descriptor, including in-flight frames.
            WaitForSceneResources(sceneResourcesIdle);
            try {
                mShadowMap = create_shadow_map(mWindow, mAllocator, resolution);
            } catch (const lut::Error& error) {
                // The previous array and its bindings are intact on allocation failure.
                mState->render.shadowMapResolution = mShadowMap.resolution;
                std::fprintf(stderr, "Cannot switch shadow maps to %u. Keeping %u. %s\n",
                    resolution, mShadowMap.resolution, error.what());
                return;
            }
            mSunGpu = {};
            UpdateShadowDescriptor();
            ResetPortalShadowResources();
            ResetPerformanceHistory();
        }

        SkyEnvironment::Bindings SkyBindings() const {
            return {mCmdPool.handle, mSceneLayout.handle, mSkyboxDescLayout.handle,
                mSceneUBO.buffer, mShadowSampler.handle, mShadowMap.mainArray.view};
        }
    private:
        void ResetEyeAdaptation() {
            mEyeMeter.DiscardSamples();
            mEyeExposure.Reset();
            if (mState) {
                const float manualExposure = mState->render.bloomExposure;
                mState->renderStats.eyeAdaptation = {false, manualExposure, manualExposure, 0.0f};
            }
        }

        SsaoPass PrepareSsaoPass(int renderMode, bool restrictedPlayerView, bool gtao, const AoTraceParameters& parameters) {
            const auto& settings = mState->render;
            SsaoPass pass{{mSsaoRawImage.image, mSsaoRawImage.view}, gtao ? mGtaoPipe.handle : mSsaoPipe.handle,
                mSsaoPipeLayout.handle, mSsaoDescriptors[mFrameIndex], settings.ssaoEnabled, gtao, parameters};
            if (restrictedPlayerView && !settings.ssaoEnabled) {
                if (!mRestrictedViewAo.image) mRestrictedViewAo = create_ssao_raw_buffer(mWindow, mAllocator, mSceneExtent);
                pass.restrictedOutput = {mRestrictedViewAo.image, mRestrictedViewAo.view};
            }
            const bool drawsAo = renderMode == view_mode::SSAO ||
                (renderMode == view_mode::Default && (settings.ssaoEnabled || restrictedPlayerView));
            if (!drawsAo || !settings.ssaoHalfResolution) return pass;

            const VkExtent2D extent{(mSceneExtent.width + 1) / 2, (mSceneExtent.height + 1) / 2};
            if (!mSsaoUpsamplePipe.handle) {
                mSsaoUpsamplePipe = CreateFullscreenEffectPipeline(mWindow, mSsaoPipeLayout.handle,
                    "Assets/Shaders/spirv/ssao_upsample.frag.spv", VK_FORMAT_R8_UNORM, VK_COLOR_COMPONENT_R_BIT);
                mSsaoUpsampleDescriptor = lut::alloc_desc_set(mWindow, mDescPool.handle, mSsaoDescLayout.handle);
            }
            if (!mSsaoHalfImage.image) {
                mSsaoHalfImage = create_ssao_raw_buffer(mWindow, mAllocator, extent);
                UpdateSsaoDesc(mSsaoUpsampleDescriptor, mSsaoHalfImage.view);
            }
            pass.halfOutput = {mSsaoHalfImage.image, mSsaoHalfImage.view};
            pass.halfExtent = extent;
            pass.upsamplePipeline = mSsaoUpsamplePipe.handle;
            pass.upsampleDescriptor = mSsaoUpsampleDescriptor;
            return pass;
        }

        void EnsureRestrictedViewSnapshotLayout() {
            if (!mRestrictedViewSnapshotLayout.handle)
                mRestrictedViewSnapshotLayout = create_restricted_view_snapshot_layout(mWindow);
        }

        lut::Buffer CreateRestrictedViewSnapshotUniform(const glsl::RestrictedViewSnapshotParameters& parameters) {
            auto buffer = lut::create_buffer(mAllocator, sizeof(parameters), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            if (const auto result = vmaCopyMemoryToAllocation(mAllocator.allocator, &parameters,
                    buffer.allocation, 0, sizeof(parameters)); result != VK_SUCCESS) {
                throw lut::Error("Unable to upload restricted view snapshot: {}", lut::to_string(result));
            }
            return buffer;
        }

        void WriteRestrictedViewSnapshotDescriptor(VkDescriptorSet set, VkBuffer buffer, VkImageView depth) {
            const VkDescriptorBufferInfo parameters{buffer, 0, sizeof(glsl::RestrictedViewSnapshotParameters)};
            const VkDescriptorImageInfo depthInfo{mPostSampler.handle, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            const VkWriteDescriptorSet writes[]{
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1,
                    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &parameters, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &depthInfo, nullptr, nullptr}
            };
            vkUpdateDescriptorSets(mWindow.device, uint32_t(std::size(writes)), writes, 0, nullptr);
        }

        RestrictedViewDepthCapture AppendRestrictedViewSnapshot(const glsl::SceneUniform& camera, const glm::mat4& scanProjection) {
            EnsureRestrictedViewSnapshotLayout();
            RestrictedViewSnapshot snapshot{};
            snapshot.extent = mSceneExtent;
            snapshot.depth = create_depth_buffer(mWindow, mAllocator, snapshot.extent, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            // Match the depth raster's jitter when sampling and the left scan's projection when clipping.
            const glm::vec2 scanNdcOffset(camera.projection[2] - scanProjection[2]);
            snapshot.parameters = CreateRestrictedViewSnapshotUniform({camera.projCam,
                {-camera.projection[2][2], camera.projection[3][2], scanNdcOffset.x, scanNdcOffset.y},
                {glm::vec3(camera.cameraPos), SceneScanCapture::MaxRange()}});
            snapshot.pool = lut::create_descriptor_pool(mWindow, 1, 1);
            snapshot.descriptor = lut::alloc_desc_set(mWindow, snapshot.pool.handle, mRestrictedViewSnapshotLayout.handle);
            WriteRestrictedViewSnapshotDescriptor(snapshot.descriptor, snapshot.parameters.buffer, snapshot.depth.view);
            const RestrictedViewDepthCapture capture{{snapshot.depth.image, snapshot.depth.view}};
            mRestrictedViewSnapshots.push_back(std::move(snapshot));
            return capture;
        }

        ScanDroneFrame PrepareScanDrone(const CameraState& camera, VkExtent2D extent, bool restricted) {
            if (!mScanDroneLayout.handle) {
                mScanDroneDepthLayout = create_post_image_descriptor_layout(mWindow, VK_SHADER_STAGE_VERTEX_BIT);
                mScanDroneLayout = create_scan_drone_layout(mWindow, mScanDroneDepthLayout.handle, mPortalWaveDescLayout.handle);
                mScanDroneSets.resize(mCmdBuffers.size());
            }
            if (!mScanDronePipe.handle) mScanDronePipe = create_scan_drone_pipeline(mWindow, mScanDroneLayout.handle);
            auto& inputs = mScanDroneSets[mFrameIndex];
            if (!inputs) inputs = lut::alloc_desc_set(mWindow, mDescPool.handle, mScanDroneDepthLayout.handle);
            ScanDroneFrame frame{mScanDronePipe.handle, mScanDroneLayout.handle, inputs, camera.camera2world};
            // The scanner uses an infinite far plane. The fixed sample budget is
            // independent of output resolution, DLSS and the rider's clip planes.
            const float invTan = 1.0f / std::tan(glm::radians(camera.cameraFov) * 0.5f);
            frame.projection = glm::mat4(0.0f);
            frame.projection[0][0] = invTan * float(extent.height) / float(extent.width);
            frame.projection[1][1] = -invTan;
            frame.projection[2][2] = frame.projection[2][3] = -1.0f;
            frame.projection[3][2] = -camera.nearPlane;
            if (restricted) {
                if (!mDroneDepth.Depth().image)
                    mDroneDepth.Configure(mWindow, mAllocator, {640, 360}, mPipeLayout.handle, mSkinnedPipeLayout.handle);
                frame.terrain = &mDroneDepth;
                const auto view = frame.projection * glm::inverse(camera.camera2world);
                const auto revision = mSceneManager->StaticDrawRevision();
                frame.refresh = mDroneTerrainView != view || mDroneTerrainRevision != revision;
                if (frame.refresh) {
                    mDroneTerrainView = view;
                    mDroneTerrainRevision = revision;
                }
            }
            // Normal follow renders just the hull. Bind a valid unused depth view in that mode.
            const auto sceneDepth = mState->capabilities.dlssActive ? mDlss.Depth().view : mDepthBuffer.view;
            const VkDescriptorImageInfo depth{mPostSampler.handle, restricted ? mDroneDepth.Depth().view : sceneDepth,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, inputs, 0, 0, 1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &depth, nullptr, nullptr};
            vkUpdateDescriptorSets(mWindow.device, 1, &write, 0, nullptr);
            return frame;
        }

        RestrictedPlayerView PrepareRestrictedPlayerView(VkImageView ao, VkImageView scattering,
            VkExtent2D projectionExtent, bool& sceneResourcesIdle) {
            const auto samples = mState->render.path == RenderPath::Forward ? mMsaa.samples : VK_SAMPLE_COUNT_1_BIT;
            if (mRestrictedPlayerDepth.NeedsConfigure(mSceneOutputExtent, samples)) {
                if (mRestrictedPlayerDepth.Depth().image) WaitForSceneResources(sceneResourcesIdle);
                mRestrictedPlayerDepth.Configure(mWindow, mAllocator, mSceneOutputExtent,
                    mPipeLayout.handle, mSkinnedPipeLayout.handle, samples);
            }
            if (!mRestrictedPlayerViewLayout.handle) {
                EnsureRestrictedViewSnapshotLayout();
                mRestrictedPlayerViewInputsLayout = create_restricted_view_input_layout(mWindow);
                mRestrictedPlayerViewLayout = create_speed_post_pipeline_layout(mWindow, mPostImageLayout.handle,
                    mPortalWaveDescLayout.handle, mRestrictedPlayerViewInputsLayout.handle, mRestrictedViewSnapshotLayout.handle);
                mRestrictedPlayerViewInputSets.resize(mCmdBuffers.size());
            }
            if (!mRestrictedPlayerViewPipe.handle) {
                mRestrictedPlayerViewPipe = create_speed_post_pipeline(mWindow, mRestrictedPlayerViewLayout.handle,
                    "Assets/Shaders/spirv/restricted_player_view.frag.spv");
            }
            ImageAndView revealMask{};
            if (!mRestrictedViewSnapshots.empty()) {
                if (!mRestrictedViewMaskPipeline.handle)
                    mRestrictedViewMaskPipeline = create_restricted_view_snapshot_mask_pipeline(mWindow, mRestrictedPlayerViewLayout.handle);
                if (!mRestrictedViewMask.image || !SameExtent(mRestrictedViewMaskExtent, mSceneOutputExtent)) {
                    if (mRestrictedViewMask.image) WaitForSceneResources(sceneResourcesIdle);
                    mRestrictedViewMask = create_offscreen_buffer(mWindow, mAllocator, mSceneOutputExtent, 0, VK_FORMAT_R8_UNORM);
                    mRestrictedViewMaskExtent = mSceneOutputExtent;
                }
                revealMask = {mRestrictedViewMask.image, mRestrictedViewMask.view};
            }
            // The live scanner lens uses the same viewport as free flight, independently
            // of the rider's zoom, temporal jitter and previously recorded Y snapshots.
            glsl::TerrainScanFrustum frustum;
            if (const auto* scanner = mState->camera.FreeCameraState()) {
                const float tanHalfY = std::tan(glm::radians(scanner->cameraFov) * 0.5f);
                const float aspect = float(projectionExtent.width) / float(projectionExtent.height);
                frustum.viewFromWorld = glm::inverse(scanner->camera2world);
                frustum.tanHalfFovAndClip = {tanHalfY * aspect, tanHalfY, scanner->nearPlane, scanner->farPlane};
            }
            auto& [inputs, scanBuffer] = mRestrictedPlayerViewInputSets[mFrameIndex];
            if (!inputs) {
                scanBuffer = lut::create_buffer(mAllocator, sizeof(frustum), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
                inputs = lut::alloc_desc_set(mWindow, mDescPool.handle, mRestrictedPlayerViewInputsLayout.handle);
            }
            if (const auto result = vmaCopyMemoryToAllocation(mAllocator.allocator, &frustum,
                    scanBuffer.allocation, 0, sizeof(frustum)); result != VK_SUCCESS)
                throw lut::Error("Unable to upload terrain scan frustum: {}", lut::to_string(result));
            const auto playerDepth = mRestrictedPlayerDepth.Depth();
            const VkDescriptorImageInfo images[]{
                {mPostSampler.handle, ao, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {mPostSampler.handle, scattering, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {mPostSampler.handle, playerDepth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                {mPostSampler.handle, revealMask.view ? revealMask.view : ao, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
            };
            VkWriteDescriptorSet writes[std::size(images) + 1]{};
            for (uint32_t i = 0; i < std::size(images); ++i) {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = inputs;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                writes[i].pImageInfo = &images[i];
            }
            const VkDescriptorBufferInfo scanInfo{scanBuffer.buffer, 0, sizeof(frustum)};
            writes[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, inputs, 4, 0, 1,
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &scanInfo, nullptr};
            vkUpdateDescriptorSets(mWindow.device, uint32_t(std::size(writes)), writes, 0, nullptr);
            return {mRestrictedPlayerViewPipe.handle, mRestrictedPlayerViewLayout.handle, inputs,
                mState->player.State().position, &mRestrictedPlayerDepth, {}, {}, mRestrictedViewSnapshots,
                revealMask, mRestrictedViewMaskPipeline.handle};
        }

        struct PortalRenderTarget {
            VkExtent2D extent{};
            lut::ImageWithView color, bright, normal, depth;
            VolumetricLighting::PortalTarget volume;
            lut::DescriptorPool descriptors;
            VkDescriptorSet surfaceSet = VK_NULL_HANDLE;
            VkDescriptorSet waveSet = VK_NULL_HANDLE;
            VkDescriptorSet compositionSet = VK_NULL_HANDLE;
        };

        struct CachedPortalTarget {
            PortalRenderTarget target;
            uint64_t lastSubmission;
        };

        PortalRenderTarget CreatePortalTarget(VkExtent2D extent) {
            PortalRenderTarget target;
            target.extent = extent;
            target.color = create_offscreen_buffer(mWindow, mAllocator, extent, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            target.bright = create_offscreen_buffer(mWindow, mAllocator, extent);
            target.normal = create_normal_buffer(mWindow, mAllocator, extent);
            target.depth = create_depth_buffer(mWindow, mAllocator, extent);
            target.descriptors = lut::create_descriptor_pool(mWindow, kMaterialTextureCount + 20, 6);
            target.surfaceSet = lut::alloc_desc_set(mWindow, target.descriptors.handle, mObjectLayout.handle);
            WritePortalSurfaceDesc(target.surfaceSet, target.color.view, target.bright.view);
            target.waveSet = lut::alloc_desc_set(mWindow, target.descriptors.handle, mPortalWaveDescLayout.handle);
            WritePortalWaveDescriptor(target.waveSet, target.depth.view,
                mPortalViewSceneCopy.view ? mPortalViewSceneCopy.view : mPortalShardSceneCopy.view, mPortalGround);
            target.compositionSet = mComposition.CreatePortalViewSet(mWindow, target.descriptors.handle,
                {target.color.image, target.color.view}, {target.bright.image, target.bright.view});
            return target;
        }

        void PreparePortalTargets(const std::array<VkExtent2D, 4>& extents) {
            const auto matches = [](VkExtent2D a, VkExtent2D b) { return a.width == b.width && a.height == b.height; };
            for (std::size_t i = 0; i < extents.size(); ++i) {
                auto& target = mPortalTargets[i];
                if (target.color.image && !matches(target.extent, extents[i]))
                    mCachedPortalTargets.push_back({std::exchange(target, PortalRenderTarget{}), mLastModelSubmission});
            }
            for (std::size_t i = 0; i < extents.size(); ++i) {
                auto& target = mPortalTargets[i];
                const auto extent = extents[i];
                if (extent.width && extent.height && !target.color.image) {
                    const auto cached = std::find_if(mCachedPortalTargets.begin(), mCachedPortalTargets.end(),
                        [&](const auto& entry) { return matches(entry.target.extent, extent); });
                    if (cached == mCachedPortalTargets.end()) target = CreatePortalTarget(extent);
                    else {
                        // These descriptor sets are immutable. The graphics queue and image
                        // barriers order reuse even when the previous use has not retired yet.
                        target = std::move(cached->target);
                        mCachedPortalTargets.erase(cached);
                    }
                }
                mComposition.SetPortalView(uint32_t(i + 1), {target.color.image, target.color.view},
                    {target.bright.image, target.bright.view}, target.compositionSet);
            }
            // Keep a short, bounded cache for tier changes and quick reopen. In-flight
            // targets stay alive through their last graphics submission regardless of age.
            constexpr uint64_t cacheFrames = 48;
            std::size_t reusable = 0;
            std::erase_if(mCachedPortalTargets, [&](const auto& entry) {
                return entry.lastSubmission <= mCompletedModelSubmission &&
                    (mLastModelSubmission - entry.lastSubmission >= cacheFrames || ++reusable > extents.size());
            });
        }

        void AllocateSceneTargets() {
            mGpuStatic.ResetDepth();
            mDepthBuffer = create_depth_buffer(mWindow, mAllocator, mSceneExtent, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            mSsrDepthHierarchy.Configure(mWindow, mAllocator, {mDepthBuffer.image, mDepthBuffer.view}, mSceneExtent);
            mSsaoPortalDepth = create_depth_buffer(mWindow, mAllocator, mSceneExtent, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            mOffscreenImage = create_offscreen_buffer(mWindow, mAllocator, mSceneExtent,
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            mPortalTargets = {};
            mCachedPortalTargets.clear();
            mNormalImage = create_normal_buffer(mWindow, mAllocator, mSceneExtent);
            mSsrOutputImage = create_offscreen_buffer(mWindow, mAllocator, mSceneExtent);
            mBrightImage = create_offscreen_buffer(mWindow, mAllocator, mSceneExtent, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            VkFormatProperties gradeFormat{};
            vkGetPhysicalDeviceFormatProperties(mWindow.physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT, &gradeFormat);
            constexpr auto blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            mPortalGradeExtent = (gradeFormat.optimalTilingFeatures & blit) == blit
                ? VkExtent2D{(mSceneExtent.width + 3) / 4, (mSceneExtent.height + 3) / 4} : mSceneExtent;
            mPortalGradeMask = create_offscreen_buffer(mWindow, mAllocator, mPortalGradeExtent);
            mPortalGradeHandoff = {};
            mSsaoRawImage = create_ssao_raw_buffer(mWindow, mAllocator, mSceneExtent);
            mRestrictedViewAo = {};
            mSsaoHalfImage = {};
            const ImageAndView sceneHdr{mOffscreenImage.image, mOffscreenImage.view};
            const bool dlssActive = mState->capabilities.dlssActive;
            const auto resolvedHdr = dlssActive ? mDlss.Color() : sceneHdr;
            // Preserve narrow peaks before NGX, then stabilize Bloom with depth
            // and pixel motion from that same input grid for both Quality and DLAA.
            mBloom.Configure(mWindow, mAllocator, mSceneExtent, sceneHdr, {mBrightImage.image, mBrightImage.view},
                {mSsrOutputImage.image, mSsrOutputImage.view}, {mSsaoRawImage.image, mSsaoRawImage.view},
                dlssActive ? ImageAndView{mDepthBuffer.image, mDepthBuffer.view} : ImageAndView{},
                dlssActive ? mDlss.Motion() : ImageAndView{});
            mEyeMeter.Configure(mWindow, mAllocator, mCmdBuffers.size(), resolvedHdr, {mBrightImage.image, mBrightImage.view},
                {mSsrOutputImage.image, mSsrOutputImage.view}, {mSsaoRawImage.image, mSsaoRawImage.view});
            if (dlssActive)
                mPortalViewSceneCopy = create_offscreen_buffer(mWindow, mAllocator, mSceneExtent);
            else mPortalViewSceneCopy = {};
        }

        void WaitForSceneResources(bool& sceneResourcesIdle) {
            if (sceneResourcesIdle) return;
            vkDeviceWaitIdle(mWindow.device);
            sceneResourcesIdle = true;
        }

        static bool SameExtent(VkExtent2D a, VkExtent2D b) {
            return a.width == b.width && a.height == b.height;
        }

        VkExtent2D ViewportPixelExtent(bool game) const {
            if (!mState->editor.showEngineUi) return mWindow.swapchainExtent;
            if (game && !mState->editor.gameResolution.IsAutomatic()) {
                const auto resolution = mState->editor.gameResolution;
                return {uint32_t(resolution.width), uint32_t(resolution.height)};
            }
            const auto extent = game ? EngineUi::GetGameViewportPixelExtent() : EngineUi::GetSceneViewportPixelExtent();
            if (extent.width && extent.height) return extent;
            const auto scene = EngineUi::GetSceneViewportPixelExtent();
            return scene.width && scene.height ? scene : mSceneOutputExtent;
        }

        VkExtent2D ChooseViewportOutput() {
            const auto framebuffer = mWindow.swapchainExtent;
            if (!mState->editor.showEngineUi) return framebuffer;
            // Fixed Game targets may be larger than the host framebuffer and
            // must not be bucketed or clamped to the size of the dock panel.
            if (mRenderingGameViewport && !mState->editor.gameResolution.IsAutomatic())
                return ViewportPixelExtent(true);

            auto& size = mDockViewportSizes[mRenderingGameViewport ? 1 : 0];
            const bool visible = mRenderingGameViewport ? mState->editor.isGameViewportVisible :
                mState->editor.isSceneViewportVisible;
            if (!visible) {
                size.stableFrames = 0;
                const auto previous = size.current.width ? size.current : mSceneOutputExtent;
                return {std::min(previous.width, framebuffer.width), std::min(previous.height, framebuffer.height)};
            }

            const auto measured = ViewportPixelExtent(mRenderingGameViewport);
            constexpr uint32_t step = 32;
            const auto bucket = [](uint32_t pixels, uint32_t limit) {
                return std::min(((std::min(pixels, limit) + step - 1) / step) * step, limit);
            };
            const VkExtent2D candidate{bucket(measured.width, framebuffer.width), bucket(measured.height, framebuffer.height)};
            if (!size.current.width || !size.current.height || size.current.width > framebuffer.width ||
                size.current.height > framebuffer.height) {
                size.current = candidate;
                size.stableFrames = 0;
            } else if (SameExtent(size.current, candidate)) {
                size.stableFrames = 0;
            } else {
                if (!SameExtent(size.pending, candidate)) {
                    size.pending = candidate;
                    size.stableFrames = 0;
                }
                // Ignore transient tiers passed through while dragging a splitter.
                if (++size.stableFrames >= 3) size.current = candidate;
            }
            return size.current;
        }

        void AllocateSceneOutputTargets() {
            mCompositeOutputImage = create_offscreen_buffer(mWindow, mAllocator, mSceneOutputExtent,
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            mPortalShardSceneCopy = create_offscreen_buffer(mWindow, mAllocator, mSceneOutputExtent);
        }

        void AllocateViewportTexture() {
            mFinalScene = create_offscreen_buffer(mWindow, mAllocator, mSceneOutputExtent, 0, mWindow.swapchainFormat);
            mViewportTextureFormat = mWindow.swapchainFormat;
            if (!m_sceneViewportTexId) {
                m_sceneViewportTexId = ImGui_ImplVulkan_AddTexture(mDefaultSampler.handle, mFinalScene.view,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                return;
            }
            // Keep the ImGui Vulkan texture descriptor at binding 0 stable. The
            // current draw list already refers to it, and previous frames have retired.
            const VkDescriptorImageInfo image{mDefaultSampler.handle, mFinalScene.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
                m_sceneViewportTexId, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image};
            vkUpdateDescriptorSets(mWindow.device, 1, &write, 0, nullptr);
        }

        void UpdateViewportOutput(bool& sceneResourcesIdle) {
            const auto extent = ChooseViewportOutput();
            const bool resized = !SameExtent(mSceneOutputExtent, extent);
            if (!resized && mViewportTextureFormat == mWindow.swapchainFormat) return;
            WaitForSceneResources(sceneResourcesIdle);
            mSceneOutputExtent = extent;
            if (resized) {
                AllocateSceneOutputTargets();
                UpdatePostDescImage(mSpeedPostDescriptors, mCompositeOutputImage.view);
                WritePortalSurfaceDesc(mPortalShardSceneCopyDesc, mPortalShardSceneCopy.view);
            }
            AllocateViewportTexture();
        }

        void ConfigureSceneResolution(bool& sceneResourcesIdle) {
            auto& capabilities = mState->capabilities;
            const auto output = mSceneOutputExtent;
            const bool canUseNgx = capabilities.dlssAvailable && mState->render.path == RenderPath::Deferred &&
                (mRenderingGameViewport || !mState->editor.showEngineUi);
            const auto requested = canUseNgx ? mState->render.superResolution : SuperResolution::Off;
            const bool outputChanged = !SameExtent(mDlssConfiguredOutput, output);
            const bool reconfigure = requested != mDlssRequested || outputChanged;
            if (!reconfigure && !(capabilities.dlssActive && mDlss.Failed())) return;

            WaitForSceneResources(sceneResourcesIdle);
            const bool wasActive = capabilities.dlssActive;
            mDlss.Reset();
            mDlssRequested = requested;
            mDlssConfiguredOutput = output;
            const auto mode = requested == SuperResolution::Dlaa ? lut::DlssMode::Dlaa : lut::DlssMode::Quality;
            capabilities.dlssActive = reconfigure && requested != SuperResolution::Off &&
                mDlss.Configure(mWindow, mAllocator, mode, output);
            capabilities.dlssStatus = mDlss.Status();
            if (!outputChanged && !wasActive && !capabilities.dlssActive) return;

            mSceneExtent = capabilities.dlssActive ? mDlss.InputExtent() : output;
            mSceneTargetsDirty = true;
            AllocateSceneTargets();
            WritePortalSurfaceDesc(mPortalViewShardCopyDesc, mPortalViewSceneCopy.view ?
                mPortalViewSceneCopy.view : mPortalShardSceneCopy.view);
            WritePortalWaveDescriptors();
            UpdatePostDescImage(mPostDescriptors, mOffscreenImage.view);
            UpdatePostDescImage(mBufferViewDescriptors[0], mSsaoRawImage.view);
            UpdatePostDescImage(mBufferViewDescriptors[1], mSsrOutputImage.view);
            UpdatePostDescImage(mBufferViewDescriptors[2], mNormalImage.view);

            for (size_t i = 0; i < mCmdBuffers.size(); ++i) {
                UpdateCompositeDescriptors(i, mState->capabilities.dlssActive ? mDlss.Color().view : mOffscreenImage.view);

                UpdateSsrDesc(
                    mSsrDescriptors[i],
                    mOffscreenImage.view,
                    mDepthBuffer.view,
                    mNormalImage.view,
                    mSceneUBO.buffer
                );
                mSsrSources[i] = mOffscreenImage.view;

                UpdateSsaoDesc(mSsaoDescriptors[i], mDepthBuffer.view);
            }
            UpdateSsaoDesc(mSsaoPortalDescriptor, mSsaoPortalDepth.view);

            ResetTemporalHistory();
            ResetPerformanceHistory();
        }

        // Both effects use the same slab geometry and terrain sampler, but a
        // new beacon can be placed while a crossing is still animating.
        struct GroundWaveCache {
            const SceneRenderSource* scene = nullptr;
            PortalWaveVisual sample;
            float spacing = 0.0f;
            std::vector<float> heights;
            std::vector<glsl::PortalGroundMaterialMapping> mappings;
            std::vector<PortalGroundDraw> draws;
            lut::Buffer heightBuffer, materialBuffer;
            VkDescriptorSet descriptor = VK_NULL_HANDLE;
        };

        void WritePortalWaveDescriptors() {
            const auto depth = mState->capabilities.dlssActive ? mDlss.Depth().view : mDepthBuffer.view;
            for (const auto* ground : {&mPortalGround, &mCheckpointGround})
                WritePortalWaveDescriptor(ground->descriptor, depth, mPortalShardSceneCopy.view, *ground);
            // Binding 3 is refraction for the ground pass and history for camera post.
            // A regular frame must never bind the uninitialized snapshot for sampling.
            WritePortalWaveDescriptor(mCameraPostDesc, depth, mDefaultBlackView.handle, mPortalGround);
            WritePortalWaveDescriptor(mHandoffPostDesc, depth, mPortalGradeMask.view, mPortalGround);
        }

        void WritePortalWaveDescriptor(VkDescriptorSet descriptor, VkImageView depth, VkImageView sceneCopy,
            const GroundWaveCache& ground) {
            const VkDescriptorImageInfo images[] = {
                {mPostSampler.handle, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                {mDefaultSampler.handle, mPortalWaveMaskView.handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {mPostSampler.handle, sceneCopy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {mPostSampler.handle, mBrightImage.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            };
            const VkDescriptorBufferInfo heights{ground.heightBuffer.buffer, 0, VK_WHOLE_SIZE};
            const VkDescriptorBufferInfo slabs{mPortalGroundSlabBuffer.buffer, 0, VK_WHOLE_SIZE};
            const VkDescriptorBufferInfo materials{ground.materialBuffer.buffer, 0, VK_WHOLE_SIZE};
            const VkWriteDescriptorSet writes[] = {
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptor, 0, 0, 1,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[0], nullptr, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptor, 1, 0, 1,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[1], nullptr, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptor, 2, 0, 1,
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &heights, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptor, 3, 0, 1,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[2], nullptr, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptor, 4, 0, 1,
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &slabs, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptor, 5, 0, 1,
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &materials, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptor, 6, 0, 1,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[3], nullptr, nullptr},
            };
            vkUpdateDescriptorSets(mWindow.device, uint32_t(std::size(writes)), writes, 0, nullptr);
        }

        PortalGroundPass PrepareGroundPass(GroundWaveCache& cache, const PortalWaveVisual& wave,
            std::span<const RenderBatch> candidates, uint32_t riderBody) {
            PortalGroundPass pass{wave, cache.descriptor, cache.heightBuffer.buffer, cache.materialBuffer.buffer};
            if (wave.strength <= 0.0f || wave.groundLift <= 0.0f) {
                cache.scene = nullptr;
                return pass;
            }

            // Snapshot support geometry at impact so camera movement does not
            // rebuild or move the fragments. A replay or a changed range takes a new sample.
            auto* source = mSceneRenderer.Source();
            if (source != cache.scene || wave.origin != cache.sample.origin ||
                wave.maxRadius != cache.sample.maxRadius || wave.width != cache.sample.width ||
                wave.radius < cache.sample.radius) {
                cache.scene = source;
                cache.draws.clear();
                cache.spacing = 0.0f;
                cache.mappings.clear();
                if (mPortalGroundSurface.Build(wave, candidates, mModel, riderBody,
                    mPortalGroundMaterialPoints)) {
                    const auto& samples = mPortalGroundSurface.materials;
                    std::vector<uint32_t> order;
                    order.reserve(samples.size());
                    for (uint32_t i = 0; i < samples.size(); ++i) {
                        const auto material = samples[i].materialIndex;
                        if (material < mMaterialDescriptors.size() && mMaterialDescriptors[material])
                            order.push_back(i);
                    }
                    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
                        return samples[a].materialIndex < samples[b].materialIndex;
                    });
                    for (const auto slab : order) {
                        const auto& sample = samples[slab];
                        if (cache.draws.empty() || cache.draws.back().materialIndex != sample.materialIndex) {
                            cache.draws.push_back({sample.materialIndex,
                                static_cast<uint32_t>(cache.mappings.size()), 0});
                        }
                        ++cache.draws.back().slabCount;
                        cache.mappings.push_back({
                            {sample.uv.x, sample.uvPerX.x, sample.uvPerZ.x, float(slab)},
                            {sample.uv.y, sample.uvPerX.y, sample.uvPerZ.y, 0.0f}});
                    }
                    if (!cache.draws.empty()) {
                        // The second wave may reuse the sampler before command recording.
                        cache.heights.assign(mPortalGroundSurface.heights.begin(), mPortalGroundSurface.heights.end());
                        cache.spacing = mPortalGroundSurface.spacing;
                        pass.groundUpload = cache.heights;
                        pass.groundMaterialUpload = cache.mappings;
                    }
                }
            }
            cache.sample = wave;
            pass.groundSpacing = cache.spacing;
            pass.groundDraws = cache.draws;
            return pass;
        }

        struct PortalEffectsVisual {
            PortalFilterVisual filter;
            PortalWaveVisual wave;
            PortalWaveVisual checkpointGround;
        };

        void AppendCheckpointShards(float age) {
            static const auto settings = [] {
                PortalShardEmitter emitter;
                emitter.followRider = false;
                emitter.count = 8;
                emitter.worldLockedFraction = 0.0f;
                emitter.duration = 2.4f;
                emitter.emissionDuration = 0.48f;
                emitter.fadeIn = 0.12f;
                emitter.fadeOut = 0.85f;
                emitter.spawnRadius = {0.12f, 0.42f};
                emitter.spawnHeight = {-0.28f, 0.32f};
                emitter.travelDistance = {1.05f, 2.10f};
                emitter.riseDistance = {-0.78f, 1.15f};
                emitter.size = {0.46f, 0.98f};
                emitter.expansionSpeed = 2.9f;
                emitter.spinSpeed = {1.5f, 3.2f};
                return emitter;
            }();
            const float scale = std::clamp(mCheckpointReplica.radius * 0.48f, 0.60f, 1.45f);
            const auto transform = glm::scale(glm::translate(glm::mat4(1.0f), mCheckpointReplica.origin), glm::vec3(scale));
            AppendPortalShardVisuals(settings, age, transform, mPortalShardVisuals);
        }

        PortalEffectsVisual CollectPortalEffects(float dt, int renderMode, const glm::mat4& clipFromWorld,
            const PortalWaveTimeline& checkpointWave) {
            mPortalShardVisuals.clear();
            const auto openingSequence = mState->effects.portalOpeningSequence;
            const auto crossingSequence = mState->effects.portalShardCrossingSequence;
            const float elapsed = mState->effects.portalOpeningAge;
            const float crossingAge = mState->effects.portalCrossingShardAge;
            if (openingSequence != mPortalShardOpeningSequence || crossingSequence != mPortalShardCrossingSequence ||
                (elapsed < 0.0f && crossingAge < 0.0f)) {
                mPortalShardBursts.clear();
                mPortalShardOpeningSequence = openingSequence;
                mPortalShardCrossingSequence = crossingSequence;
            }
            if (!mSceneManager || renderMode != view_mode::Default) return {};
            const auto spawnView = [&](bool useExit = false) {
                const auto& camera = RenderCameraState();
                auto cameraWorld = camera.camera2world;
                auto spawnClip = clipFromWorld;
                // The rider can exit before the follow camera passes the portal.
                if (useExit && camera.portalCameraActive) {
                    cameraWorld = BuildLinkedPortalCameraWorldFromCamera(
                        camera.portalCameraEntrySurface, camera.portalCameraExitSurface, cameraWorld);
                    spawnClip = clipFromWorld * camera.camera2world * glm::inverse(cameraWorld);
                }
                return PortalShardSpawnView{spawnClip, glm::inverse(spawnClip),
                    glm::vec3(cameraWorld[3]), -glm::vec3(cameraWorld[2]), camera.nearPlane, camera.farPlane};
            };

            auto& world = mSceneManager->get_world();
            if (mState->editor.showEngineUi && !mRenderingGameViewport) {
                if (!mPortalShardPreview.entity) return {};
                const auto entity = world.entity(mPortalShardPreview.entity);
                if (!IsEntityAlive(entity) || !entity.has<PortalShardEmitter>() || !scene_hierarchy::Visible(entity)) {
                    StopPortalShardPreview();
                    return {};
                }
                const auto& emitter = entity.get<PortalShardEmitter>();
                if (!emitter.IsValid()) return {};
                // Preview the crossing shortly after the door finishes opening.
                constexpr float previewCrossing = kPortalOpeningDuration + 0.75f;
                const auto& filter = emitter.screenFilter;
                float duration = filter.enabled && filter.strength > 0.0f
                    ? std::max(emitter.duration, previewCrossing + filter.fadeOut) : emitter.duration;
                if (emitter.WorldLockedShardCount() > 0)
                    duration = std::max(duration, previewCrossing + emitter.duration);
                const auto& waveSettings = emitter.crossingWave;
                if (waveSettings.enabled && waveSettings.strength > 0.0f)
                    duration = std::max(duration, previewCrossing + waveSettings.duration);
                if (std::isfinite(dt) && dt > 0.0f) mPortalShardPreview.elapsed += dt;
                if (mPortalShardPreview.elapsed >= duration) {
                    if (!mPortalShardPreview.loop) {
                        StopPortalShardPreview();
                        return {};
                    }
                    mPortalShardPreview.elapsed = std::fmod(mPortalShardPreview.elapsed, duration);
                    mPortalShardPreview.burst = {++mPortalShardPreviewSequence};
                }
                const auto transform = scene_hierarchy::World(entity);
                const float seconds = mPortalShardPreview.elapsed;
                if (scene_hierarchy::Invertible(transform)) {
                    const auto view = spawnView();
                    AppendPortalShardVisuals(emitter, seconds, transform, mPortalShardVisuals,
                        view.position, &mPortalShardPreview.burst, &view, seconds - previewCrossing);
                }
                const PortalFilterTimeline timeline{glm::smoothstep(0.0f, kPortalOpeningDuration, seconds),
                    seconds - previewCrossing};
                return {{filter.Amount(timeline), seconds},
                    waveSettings.Visual({glm::vec3(transform[3]), seconds - previewCrossing})};
            }

            const auto& timeline = mState->effects.portalFilter;
            const auto& waveTimeline = mState->effects.portalWave;
            const bool hasShardPhase = elapsed >= 0.0f || crossingAge >= 0.0f;
            const bool checkpointActive = checkpointWave.age >= 0.0f && checkpointWave.age < kPortalWaveMaxDuration;
            if (!hasShardPhase && !checkpointActive && waveTimeline.age < 0.0f && timeline.Envelope(kPortalFilterMaxFade) <= 0.0f)
                return {};
            PortalEffectsVisual result;
            result.filter.time = mState->effects.portalEffectTime;
            result.filter.highSpeedCrossing = timeline.highSpeedCrossing;
            const auto view = hasShardPhase ? spawnView(crossingAge >= 0.0f) : PortalShardSpawnView{};
            const auto cameraPosition = glm::vec3(RenderCameraState().camera2world[3]);
            world.each([&](flecs::entity entity, const PortalShardEmitter& emitter) {
                if (!emitter.IsValid() || !scene_hierarchy::Visible(entity)) return;
                // Multiple emitters may contribute shards to the same portal.
                // A short authored fade can reach zero while the camera is still blending.
                result.filter.enabled |= timeline.opening > 0.0f && emitter.screenFilter.enabled &&
                    emitter.screenFilter.strength > 0.0f;
                result.filter.amount = std::max(result.filter.amount, emitter.screenFilter.Amount(timeline));
                const auto wave = emitter.crossingWave.Visual(waveTimeline);
                if (wave.strength > result.wave.strength) result.wave = wave;
                if (checkpointActive) {
                    const auto ground = emitter.crossingWave.Visual(checkpointWave);
                    if (ground.strength > result.checkpointGround.strength) result.checkpointGround = ground;
                }
                const bool openingActive = elapsed >= 0.0f && elapsed < emitter.duration;
                const bool crossingActive = crossingAge >= 0.0f && crossingAge < emitter.duration;
                if (!openingActive && !crossingActive) return;
                auto transform = scene_hierarchy::World(entity);
                if (emitter.followRider) transform[3] = glm::vec4(mState->player.State().position, 1.0f);
                if (scene_hierarchy::Invertible(transform)) {
                    const auto seed = openingSequence ^ portal_shards::Hash(uint32_t(entity.id()));
                    auto& burst = mPortalShardBursts.try_emplace(entity.id(), PortalShardBurst{seed}).first->second;
                    AppendPortalShardVisuals(emitter, elapsed, transform, mPortalShardVisuals, cameraPosition,
                        &burst, &view, crossingAge);
                }
            });
            return result;
        }

        void CreateDebugViewPipelines() {
            mState->capabilities.wireframeSupported = supports_wireframe(mWindow.physicalDevice);
            if (!mState->capabilities.wireframeSupported && mState->editor.renderMode == view_mode::Wireframe)
                mState->editor.renderMode = view_mode::Default;
            const char* fragments[view_mode::Count] = {
                nullptr, cfg::kDebugMipFragShaderPath, cfg::kDebugDepthFragShaderPath,
                cfg::kDebugDerivFragShaderPath, cfg::kOverdrawFragShaderPath, cfg::kOverdrawFragShaderPath,
                nullptr, nullptr, nullptr, cfg::kDebugWireframeFragShaderPath,
                cfg::kDebugAlbedoFragShaderPath, cfg::kDebugShadowFragShaderPath
            };
            for (int mode = 1; mode < view_mode::Count; ++mode) {
                if (!view_mode::IsGeometry(mode)) continue;
                const bool wireframe = mode == view_mode::Wireframe;
                if (wireframe && !mState->capabilities.wireframeSupported) continue;
                const bool accumulate = mode == view_mode::Overdraw || mode == view_mode::Overshading;
                const bool depthTest = mode != view_mode::Overdraw;
                mDebugViewPipes[mode] = create_debug_pipeline(mWindow, mPipeLayout.handle,
                    cfg::kDebugVertShaderPath, fragments[mode], VK_FORMAT_R16G16B16A16_SFLOAT,
                    false, accumulate, depthTest, wireframe);
                mSkinnedDebugViewPipes[mode] = create_debug_pipeline(mWindow, mSkinnedPipeLayout.handle,
                    cfg::kSkinnedVertShaderPath, fragments[mode], VK_FORMAT_R16G16B16A16_SFLOAT,
                    true, accumulate, depthTest, wireframe);
            }
        }

        static std::optional<glm::vec4> ProjectPortalAperture(
            const glm::mat4& surfaceTransform, const glsl::SceneUniform& sceneUniform)
        {
            const glm::vec4 cameraLocal = glm::inverse(surfaceTransform) * sceneUniform.cameraPos;
            if (!std::isfinite(cameraLocal.z) || cameraLocal.z < 0.0f) return std::nullopt;

            const auto clipFromPortal = sceneUniform.projCam * surfaceTransform;
            glm::vec2 min(std::numeric_limits<float>::infinity());
            glm::vec2 max(-std::numeric_limits<float>::infinity());
            bool crossesEye = false;
            bool inFrontOfEye = false;
            bool visibleDepth = false;
            for (const glm::vec2 corner : {glm::vec2(-0.5f, -0.5f), glm::vec2(0.5f, -0.5f),
                glm::vec2(0.5f, 0.5f), glm::vec2(-0.5f, 0.5f)}) {
                const auto clip = clipFromPortal * glm::vec4(corner, 0.0f, 1.0f);
                if (clip.w <= 0.0001f) {
                    crossesEye = true;
                    continue;
                }
                inFrontOfEye = true;
                visibleDepth |= clip.z <= clip.w;
                const glm::vec2 uv = glm::vec2(clip) * (0.5f / clip.w) + 0.5f;
                min = glm::min(min, uv);
                max = glm::max(max, uv);
            }
            if (!inFrontOfEye) return std::nullopt;
            // The portal vertex shader keeps the quad at the near plane during
            // camera handoff. Keep an eye-plane intersection conservative.
            if (crossesEye) return glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
            if (!visibleDepth) return std::nullopt;
            min = glm::max(min, glm::vec2(0.0f));
            max = glm::min(max, glm::vec2(1.0f));
            if (min.x >= max.x || min.y >= max.y) return std::nullopt;
            return glm::vec4(min, max);
        }

        void CreatePortalSurfaceMesh()
        {
            constexpr float kPortalHalfDepth = cfg::kPortalSurfaceHalfDepth;

            EngineMesh mesh{};
            // Keep one logical portal plane. Near-plane safety is handled in
            // portal.vert and by the camera handoff; two separated caps switch
            // apparent size near the viewer and still leave a clipped gap.
            mesh.positions = {
                {-0.5f, -0.5f, 0.0f},
                { 0.5f, -0.5f, 0.0f},
                { 0.5f,  0.5f, 0.0f},
                {-0.5f,  0.5f, 0.0f}
            };
            mesh.texcoords = {
                {0.0f, 1.0f},
                {1.0f, 1.0f},
                {1.0f, 0.0f},
                {0.0f, 0.0f}
            };
            mesh.normals = {
                {0.0f, 0.0f, 1.0f},
                {0.0f, 0.0f, 1.0f},
                {0.0f, 0.0f, 1.0f},
                {0.0f, 0.0f, 1.0f}
            };
            mesh.indices = {
                0, 1, 2, 2, 3, 0
            };
            mesh.localAabbMin = glm::vec3(-0.5f, -0.5f, -kPortalHalfDepth);
            mesh.localAabbMax = glm::vec3(0.5f, 0.5f, kPortalHalfDepth);

            // The same immutable quad serves every play/editor world. Keep its
            // lease across scene switches so opening a gate never submits a
            // synchronous mesh upload or invalidates the camera history.
            EngineModel model;
            mesh.materialIndex = 0;
            model.meshes.push_back(std::move(mesh));
            model.materials.emplace_back();
            mPortalSurfaceAsset = UploadModelAsset("@runtime/portal-surface", std::move(model));
        }

        VkDescriptorSet BuildPortalSurfaceDesc(VkImageView portalView)
        {
            // Portal targets belong to the renderer and survive scene swaps.
            // Their descriptors must outlive the scene's material pool as well.
            VkDescriptorSet ds = lut::alloc_desc_set(mWindow, mDescPool.handle, mObjectLayout.handle);
            WritePortalSurfaceDesc(ds, portalView);
            return ds;
        }

        void WritePortalSurfaceDesc(VkDescriptorSet ds, VkImageView portalView, VkImageView sceneMask = VK_NULL_HANDLE)
        {
            if (ds == VK_NULL_HANDLE || portalView == VK_NULL_HANDLE) {
                return;
            }

            VkDescriptorImageInfo imgs[6]{};
            imgs[0] = { mDefaultSampler.handle, portalView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[1] = { mDefaultSampler.handle, sceneMask ? sceneMask : mDefaultBlackView.handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[2] = { mDefaultSampler.handle, mDefaultGrayView.handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[3] = { mDefaultSampler.handle, mDefaultBlackView.handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[4] = { mDefaultSampler.handle, mDefaultNormalView.handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            imgs[5] = { mDefaultSampler.handle, mDefaultGrayView.handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

            VkWriteDescriptorSet writes[6]{};
            for (uint32_t i = 0; i < 6; ++i) {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = ds;
                writes[i].dstBinding = i;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                writes[i].descriptorCount = 1;
                writes[i].pImageInfo = &imgs[i];
            }

            vkUpdateDescriptorSets(mWindow.device, 6, writes, 0, nullptr);
        }

        glsl::SceneUniform BuildPortalSceneUniform(glsl::SceneUniform const& baseUniform, float width, float height) const
        {
            if (mPortalPreviewPairLinked && mState) {
                glsl::SceneUniform portalUniform = BuildPortalSceneUniformForCameraTransform(
                    baseUniform,
                    width,
                    height,
                    BuildLinkedPortalCameraWorld(mPortalSurfaceTransform, mPortal2SurfaceTransform),
                    LivePortalFovDegrees(mPortalCameraFovDegrees));
                portalUniform.portalClipPlane = BuildPortalClipPlane(mPortal2SurfaceTransform);
                return portalUniform;
            }

            return BuildPortalSceneUniformForCamera(
                baseUniform,
                width,
                height,
                mPortalCameraPosition,
                mPortalCameraTarget,
                mPortalCameraUp,
                mPortalCameraFovDegrees);
        }

        glsl::SceneUniform BuildPortal2SceneUniform(glsl::SceneUniform const& baseUniform, float width, float height) const
        {
            if (mPortalPreviewPairLinked && mState) {
                glsl::SceneUniform portalUniform = BuildPortalSceneUniformForCameraTransform(
                    baseUniform,
                    width,
                    height,
                    BuildLinkedPortalCameraWorld(mPortal2SurfaceTransform, mPortalSurfaceTransform),
                    LivePortalFovDegrees(mPortal2CameraFovDegrees));
                portalUniform.portalClipPlane = BuildPortalClipPlane(mPortalSurfaceTransform);
                return portalUniform;
            }

            return BuildPortalSceneUniformForCamera(
                baseUniform,
                width,
                height,
                mPortal2CameraPosition,
                mPortal2CameraTarget,
                mPortal2CameraUp,
                mPortal2CameraFovDegrees);
        }

        glsl::SceneUniform BuildPortalSceneUniformForCamera(
            glsl::SceneUniform const& baseUniform,
            float width,
            float height,
            const glm::vec3& cameraPosition,
            const glm::vec3& cameraTarget,
            const glm::vec3& cameraUp,
            float fovDegrees) const
        {
            glsl::SceneUniform portalUniform = baseUniform;
            const float aspect = std::max(width, 1.0f) / std::max(height, 1.0f);
            const float fov = glm::radians(fovDegrees);

            glm::vec3 target = cameraTarget;
            if (glm::dot(target - cameraPosition, target - cameraPosition) < 0.0001f) {
                target = cameraPosition + glm::vec3(0.0f, 0.0f, -1.0f);
            }

            portalUniform.camera = glm::lookAt(cameraPosition, target, cameraUp);
            portalUniform.projection = glm::perspectiveRH_ZO(fov, aspect,
                RenderCameraState().nearPlane, RenderCameraState().farPlane);
            portalUniform.projection[1][1] *= -1.0f;
            portalUniform.projCam = portalUniform.projection * portalUniform.camera;
            portalUniform.cameraPos = glm::vec4(cameraPosition, 1.0f);
            portalUniform.renderMode = 0;
            portalUniform.portalClipPlane = glm::vec4(0.0f);
            portalUniform.occlusionTargetAndRadius = glm::vec4(0.0f);

            return portalUniform;
        }

        static glm::vec3 NormalizeOr(const glm::vec3& value, const glm::vec3& fallback)
        {
            const float lenSq = glm::dot(value, value);
            if (lenSq < 0.0001f) {
                return fallback;
            }
            return value / std::sqrt(lenSq);
        }

        static glm::mat4 PortalRigidFrame(const glm::mat4& surface)
        {
            glm::mat4 frame(1.0f);
            frame[0] = glm::vec4(NormalizeOr(glm::vec3(surface[0]), glm::vec3(1.0f, 0.0f, 0.0f)), 0.0f);
            frame[1] = glm::vec4(NormalizeOr(glm::vec3(surface[1]), glm::vec3(0.0f, 1.0f, 0.0f)), 0.0f);
            frame[2] = glm::vec4(NormalizeOr(glm::vec3(surface[2]), glm::vec3(0.0f, 0.0f, 1.0f)), 0.0f);
            frame[3] = glm::vec4(glm::vec3(surface[3]), 1.0f);
            return frame;
        }

        static glm::mat4 PortalHalfTurn()
        {
            return glm::rotate(glm::mat4(1.0f), glm::pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f));
        }

        glm::vec4 BuildPortalClipPlane(const glm::mat4& destinationSurface) const
        {
            const glm::mat4 destinationFrame = PortalRigidFrame(destinationSurface);
            const glm::vec3 normal = NormalizeOr(glm::vec3(destinationFrame[2]), glm::vec3(0.0f, 0.0f, 1.0f));
            // Match the rider's cut while it straddles the opening. A biased
            // view clip here would discard the first 3 cm of the exit half.
            const bool straddling = mPortalPreviewPairLinked && mState && mState->effects.portalTransition.active;
            const glm::vec3 point = glm::vec3(destinationFrame[3]) + normal * (straddling ? 0.0f : 0.03f);
            return glm::vec4(normal, -glm::dot(normal, point));
        }

        glm::mat4 BuildLinkedPortalCameraWorld(const glm::mat4& sourceSurface, const glm::mat4& destinationSurface) const
        {
            return BuildLinkedPortalCameraWorldFromCamera(sourceSurface, destinationSurface, RenderCameraState().camera2world);
        }

        glm::mat4 BuildLinkedPortalCameraWorldFromCamera(
            const glm::mat4& sourceSurface,
            const glm::mat4& destinationSurface,
            const glm::mat4& cameraWorld) const
        {
            const glm::mat4 sourceFrame = PortalRigidFrame(sourceSurface);
            const glm::mat4 destinationFrame = PortalRigidFrame(destinationSurface);
            return destinationFrame * PortalHalfTurn() * glm::inverse(sourceFrame) * cameraWorld;
        }

        void ProjectRiderLights(glsl::SceneUniform& view, const SceneLightingData& lighting,
            const glm::mat4& entry, const glm::mat4& exit) const
        {
            const glm::vec3 local = glm::vec3(glm::inverse(entry) * glm::vec4(mState->player.State().position, 1.0f));
            const float reach = 1.0f - glm::smoothstep(1.5f, 7.0f, std::abs(local.z));
            const float alignment = 1.0f - glm::smoothstep(0.5f, 0.8f, std::max(std::abs(local.x), std::abs(local.y)));
            if (reach * alignment <= 0.0f) return;
            const auto map = BuildLinkedPortalCameraWorldFromCamera(entry, exit, glm::mat4(1.0f));
            auto& world = mSceneManager->get_world();
            for (uint32_t i = 0; i < view.lightCount; ++i) {
                auto& light = view.lights[i];
                if (light.position.w == float(LightType::Directional)) continue;
                const auto entity = world.entity(lighting.lightEntityIds[i]);
                if (entity.parent().id() != mState->effects.subjectEntityId) continue;
                const auto position = map * glm::vec4(glm::vec3(light.position), 1.0f);
                light.position = glm::vec4(glm::vec3(position), light.position.w);
                light.direction = glm::vec4(glm::mat3(map) * glm::vec3(light.direction), light.direction.w);
                light.color.w *= reach * alignment;
                // Sample the existing spotlight depth in its original coordinates.
                if (light.params.w == 2.0f) view.lightVP[3] *= glm::inverse(map);
            }
        }

        float LivePortalFovDegrees(float fallbackFovDegrees) const
        {
            if (!mState) {
                return fallbackFovDegrees;
            }
            return std::clamp(RenderCameraState().cameraFov, 10.0f, 120.0f);
        }

        glsl::SceneUniform BuildPortalSceneUniformForCameraTransform(
            glsl::SceneUniform const& baseUniform,
            float width,
            float height,
            const glm::mat4& cameraWorld,
            float fovDegrees) const
        {
            const glm::vec3 cameraPosition = glm::vec3(cameraWorld[3]);
            const glm::vec3 cameraForward = NormalizeOr(
                glm::vec3(cameraWorld * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)),
                glm::vec3(0.0f, 0.0f, -1.0f));
            const glm::vec3 cameraUp = NormalizeOr(
                glm::vec3(cameraWorld * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f)),
                glm::vec3(0.0f, 1.0f, 0.0f));

            return BuildPortalSceneUniformForCamera(
                baseUniform,
                width,
                height,
                cameraPosition,
                cameraPosition + cameraForward,
                cameraUp,
                fovDegrees);
        }

        RendererStateView* mState = nullptr;

        engine::InputSystem* mInputSystem = nullptr;

        bool TryGetDebugBodyID(flecs::entity entity, uint32_t& outBodyID) const
        {
            if (entity.has<PhysicsBody>()) {
                outBodyID = entity.get<PhysicsBody>().bodyID;
                return true;
            }

            if (entity.has<CompoundParent>()) {
                outBodyID = entity.get<CompoundParent>().bodyID;
                return true;
            }

            return false;
        }

        // (Bloom/Composite members moved below mAllocator for correct RAII destruction order)
        
#include "MaterialResources.inl"

        // 【新增】：加载并初始化整个天空盒
        void InitSkybox() {
            constexpr float skyboxVertices[] = {
                -1.0f,  1.0f, -1.0f,  -1.0f, -1.0f, -1.0f,   1.0f, -1.0f, -1.0f,
                 1.0f, -1.0f, -1.0f,   1.0f,  1.0f, -1.0f,  -1.0f,  1.0f, -1.0f,
                -1.0f, -1.0f,  1.0f,  -1.0f, -1.0f, -1.0f,  -1.0f,  1.0f, -1.0f,
                -1.0f,  1.0f, -1.0f,  -1.0f,  1.0f,  1.0f,  -1.0f, -1.0f,  1.0f,
                 1.0f, -1.0f, -1.0f,   1.0f, -1.0f,  1.0f,   1.0f,  1.0f,  1.0f,
                 1.0f,  1.0f,  1.0f,   1.0f,  1.0f, -1.0f,   1.0f, -1.0f, -1.0f,
                -1.0f, -1.0f,  1.0f,  -1.0f,  1.0f,  1.0f,   1.0f,  1.0f,  1.0f,
                 1.0f,  1.0f,  1.0f,   1.0f, -1.0f,  1.0f,  -1.0f, -1.0f,  1.0f,
                -1.0f,  1.0f, -1.0f,   1.0f,  1.0f, -1.0f,   1.0f,  1.0f,  1.0f,
                 1.0f,  1.0f,  1.0f,  -1.0f,  1.0f,  1.0f,  -1.0f,  1.0f, -1.0f,
                -1.0f, -1.0f, -1.0f,  -1.0f, -1.0f,  1.0f,   1.0f, -1.0f, -1.0f,
                 1.0f, -1.0f, -1.0f,  -1.0f, -1.0f,  1.0f,   1.0f, -1.0f,  1.0f
            };
            lut::UploadBatch upload(mWindow, mCmdPool.handle, mAllocator);
            mSkyboxVBO = upload.UploadBuffer(skyboxVertices, sizeof(skyboxVertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            upload.Finish();
            mSkyboxDescLayout = create_skybox_descriptor_layout(mWindow);
            mSkyboxPipeLayout = create_skybox_pipeline_layout(mWindow, mSkyboxDescLayout.handle);
            mSkyboxPipe = create_skybox_pipeline(mWindow, mSkyboxPipeLayout.handle, VK_FORMAT_R16G16B16A16_SFLOAT);
        }

        void UploadSingleMesh(lut::UploadBatch& batch, const EngineMesh& mesh, uint32_t meshIdx,
                              VkBufferUsageFlags rayUsage) {
            mMeshPositions[meshIdx] = batch.UploadBuffer(mesh.positions.data(),
                mesh.positions.size() * sizeof(glm::vec3), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rayUsage);
            mMeshTexCoords[meshIdx] = batch.UploadBuffer(mesh.texcoords.data(),
                mesh.texcoords.size() * sizeof(glm::vec2), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rayUsage);
            mMeshNormals[meshIdx] = batch.UploadBuffer(mesh.normals.data(),
                mesh.normals.size() * sizeof(glm::vec3), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rayUsage);
            mMeshIndices[meshIdx] = batch.UploadBuffer(mesh.indices.data(),
                mesh.indices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT | rayUsage);
            if (rayUsage) RegisterRayQueryGeometry({&meshIdx, 1});
        }

        void UploadSkinningBuffers(lut::UploadBatch& batch, const EngineMesh& mesh, uint32_t meshIdx, bool ray) {
            if (mesh.jointIndices.empty() || mesh.jointWeights.empty()) return;
            const VkBufferUsageFlags usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                (ray ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : 0);
            mMeshJointIndices.emplace(meshIdx, batch.UploadBuffer(mesh.jointIndices.data(),
                mesh.jointIndices.size() * sizeof(glm::uvec4), usage));
            mMeshJointWeights.emplace(meshIdx, batch.UploadBuffer(mesh.jointWeights.data(),
                mesh.jointWeights.size() * sizeof(glm::vec4), usage));
        }

        VkDescriptorSet BuildPostDesc(VkImageView imageView, VkBuffer mosaicBuf)
        {
            VkDescriptorSet ds = lut::alloc_desc_set(
                mWindow, mDescPool.handle, mPostLayout.handle);

            VkDescriptorImageInfo ii{};
            ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            ii.imageView = imageView;
            ii.sampler = mPostSampler.handle;

            VkDescriptorBufferInfo bi{ mosaicBuf, 0, VK_WHOLE_SIZE };

            VkWriteDescriptorSet w[2]{};
            w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[0].dstSet = ds; w[0].dstBinding = 0;
            w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[0].descriptorCount = 1; w[0].pImageInfo = &ii;

            // Mosaic UBO Binding
            w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[1].dstSet = ds; w[1].dstBinding = 1;
            w[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            w[1].descriptorCount = 1; w[1].pBufferInfo = &bi;

            vkUpdateDescriptorSets(mWindow.device, 2, w, 0, nullptr);
            return ds;
        }

        void UpdatePostDescImage(std::vector<VkDescriptorSet>& sets, VkImageView newView)
        {
            VkDescriptorImageInfo ii{};
            ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            ii.imageView = newView;
            ii.sampler = mPostSampler.handle;

            for (auto ds : sets) {
                VkWriteDescriptorSet w{};
                w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w.dstSet = ds; w.dstBinding = 0;
                w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w.descriptorCount = 1; w.pImageInfo = &ii;
                vkUpdateDescriptorSets(mWindow.device, 1, &w, 0, nullptr);
            }
        }

        //UserState  mState{};

        CpuFrameTimings mFrameTimings;
        bool mPresentedFrame = false;
        int mLastFrameRenderMode = -1;
        bool mLastFrameRenderedGame = false;
        lut::GpuFrameTimer mGpuTimer;
        MsaaSupport mMsaaSupport;
        MsaaTargets mMsaa;
        TemporalAntiAliasing mTemporalAa;
        DeferredRendering mDeferred;
        bool mSceneScannerEnabled = false;
        bool mDayNightCycleShortcutEnabled = false;
        bool mRestrictedPlayerViewAvailable = false;
        bool mRestrictedPlayerViewEnabled = false;
        std::string mRestrictedHeadlightPath;
        std::string mRestrictedPlayerPath;
        std::vector<RestrictedViewSnapshot> mRestrictedViewSnapshots;
        bool mRoundScanNeedsPress = false;
        std::chrono::steady_clock::time_point mGaussianScanReadyAt{};
        float mSceneScanDelay = 0.0f;
        VkFormat mSceneScanOutputFormat = VK_FORMAT_UNDEFINED;
        SceneScanCapture mSceneScanCapture;
        ScanPointCloudDraw mSceneScanDraw;
        SceneScanSmoothing mSceneScanSmoothing;
        ScreenSpaceGi mScreenSpaceGi;
        RtgiTrace mRtgi;
        bool mRtgiWasActive{}, mCacheWasActive{};
        RayQueryScene mRayQueryScene;
        RayReflections mRayReflections;
        PathTracer mPathTracer;
        // Inactive RT must differ from the default Hybrid settings, so that
        // toggling the master switch or falling back to SSR resets history.
        static constexpr ReflectionSettings kNoRayReflections{.mode = ReflectionMode::Ssr};
        unsigned mLastRayVisibility{};
        ReflectionSettings mLastReflections = kNoRayReflections;
        ContactShadowSettings mLastContactShadows;
        uint32_t mLastLocalVisibility{}, mLastLocalQuality{};
        float mLastLocalDistance{};
        DdgiRenderer mDdgi;
        StaticEmitterRenderer mEmitters;
        bool mHadIndependentEmitters{}, mEmitterPreview{};
        float mEmitterIntensity{};
        enum class EmitterPath { ProbeHits, Explicit, RestirV1, RestirV2, Unified, AdaptiveUnified, Enhanced, Stable };
        EmitterPath mLastEmitterPath{};
        bool mDdgiWasActive{}, mHadDeferredSky{}, mDdgiHadNearGrid{};
        std::uint32_t mDdgiView{}, mDdgiMarkerMode{};
        GiLightingSettings mLastGiLighting{};
        ScreenSpaceGiMethod mLastScreenGiMethod{};
        SceneComposition mComposition;
        DlssPass mDlss;
        VkExtent2D mSceneExtent{}, mSceneOutputExtent{}, mDlssConfiguredOutput{};
        VkFormat mViewportTextureFormat = VK_FORMAT_UNDEFINED;
        struct DockViewportSize {
            VkExtent2D current{}, pending{};
            unsigned stableFrames = 0;
        };
        std::array<DockViewportSize, 2> mDockViewportSizes{};
        SuperResolution mDlssRequested = SuperResolution::Off;
        bool mSceneTargetsDirty = false;
        CameraMode mDlssCameraMode{};
        uint32_t mDlssCrossingSequence = 0;
        std::array<TemporalAntiAliasing, 2> mPortalTemporal;
        std::array<bool, 2> mPortalTemporalAllocated{};
        std::array<bool, 2> mReducedPortalResolution{};
        RenderPath mLastRenderPath = RenderPath::Forward;
        VkExtent2D mAaExtent{};
        bool mTemporalAllocated = false;
        bool       mRecreateSwapchain = false;
        std::size_t mFrameIndex = 0;

        RenderWorker mRenderWorker, mSunWorker;
        bool mThreadedFrame = false;
        UiCommandStream mUiCommands;
        lut::CommandPool    mCmdPool;
        lut::DescriptorPool mDescPool;
        lut::DescriptorPool mParticleDescPool;

        std::vector<VkCommandBuffer>  mCmdBuffers;
        std::vector<lut::Fence>       mFrameDone;
        std::vector<lut::Semaphore>   mImageAvailable;
        std::vector<lut::Semaphore>   mRenderFinished;

        lut::DescriptorSetLayout mSceneLayout, mObjectLayout, mPostLayout;
        lut::PipelineLayout      mPipeLayout, mPostPipeLayout;

        lut::Pipeline mPipe;
        lut::Pipeline mInstancedPipe, mInstancedShadowPipe, mGpuShadowPipe;
        GpuStaticDraw mGpuStatic;
        SunGpuDraw mSunGpu;
        std::vector<RigidDrawStream> mRigidStreams;
        uint32_t mMaxDrawIndirectCount = 0;
        lut::Pipeline mPortalSurfacePipe;
        std::array<lut::Pipeline, view_mode::Count> mDebugViewPipes;
        std::array<lut::Pipeline, view_mode::Count> mSkinnedDebugViewPipes;
        lut::Pipeline mPostProcPipe, mVisResolvePipe;
        lut::Pipeline mShadowPipe;
        lut::Pipeline mShadowSkinnedPipe;
        lut::Pipeline mParticlePipe;


        EngineModel                    mModel;
        std::vector<lut::Image>        mModelTextures;
        std::vector<lut::ImageView>    mModelTextureViews;

        lut::Image     mDefaultGrayTex;
        lut::ImageView mDefaultGrayView;
        lut::Image     mDefaultBlackTex;
        lut::ImageView mDefaultBlackView;

        lut::Image     mDefaultNormalTex;  // 【新增】：正确的法线占位图
        lut::ImageView mDefaultNormalView; // 【新增】


        // =========================================================
        // 天空盒资源 (Skybox Resources)
        // =========================================================
        std::filesystem::path    mSkyboxPath = "Assets/Skybox/StandardCubeMap.png";
        AtmosphereClock          mAtmosphereClock;
        SkyEnvironment           mSkyEnvironment;
        lut::Buffer              mSkyboxVBO;
        lut::DescriptorSetLayout mSkyboxDescLayout;
        lut::PipelineLayout      mSkyboxPipeLayout;
        lut::Pipeline            mSkyboxPipe;

        lut::Pipeline mThumbnailAlphaPipe;

        // Samplers
        lut::Sampler mDefaultSampler, mDebugSampler;
        lut::Sampler mPostSampler, mShadowSampler, mFlareDepthSampler;

        // Mesh GPU buffers
        std::vector<lut::Buffer> mMeshPositions;
        std::vector<lut::Buffer> mMeshTexCoords;
        std::vector<lut::Buffer> mMeshNormals;
        std::vector<lut::Buffer> mMeshIndices;

        // Skinning vertex buffers 
        std::unordered_map<uint32_t, lut::Buffer> mMeshJointIndices;
        std::unordered_map<uint32_t, lut::Buffer> mMeshJointWeights;

        // Skeletal animation / skinning GPU resources
        static constexpr size_t kMaxBoneMatrices = 2048; // shared across distinct visible palettes
        struct BoneFrame {
            lut::Buffer buffer;
            VkDeviceAddress address{};
            VkDescriptorSet descriptor = VK_NULL_HANDLE;
        };
        std::vector<BoneFrame> mBoneFrames;
        lut::DescriptorSetLayout mBoneLayout;
        lut::PipelineLayout      mSkinnedPipeLayout;
        lut::Pipeline            mSkinnedPipe;

        // UBOs
        lut::Buffer              mSceneUBO;
        std::vector<lut::Buffer> mMosaicUBOs;

        // Descriptor sets
        VkDescriptorSet                mSceneDescriptors = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet>   mMaterialDescriptors;
        std::vector<VkDescriptorSet>   mDebugMaterialDescriptors;
        std::vector<VkDescriptorSet>   mPostDescriptors;

        // Render targets
        lut::ImageWithView mDepthBuffer;
        lut::ImageWithView mOffscreenImage;
        std::array<PortalRenderTarget, 4> mPortalTargets;
        std::vector<CachedPortalTarget> mCachedPortalTargets;
        std::shared_ptr<const ModelAsset> mPortalSurfaceAsset;
        bool               mPortalEnabled = false;
        bool               mPortalPreviewPairLinked = false;
        glm::mat4          mPortalSurfaceTransform = glm::mat4(1.0f);
        glm::vec3          mPortalCameraPosition = glm::vec3(0.0f, 10.0f, 0.0f);
        glm::vec3          mPortalCameraTarget = glm::vec3(0.0f, 10.0f, -1.0f);
        glm::vec3          mPortalCameraUp = glm::vec3(0.0f, 1.0f, 0.0f);
        float              mPortalCameraFovDegrees = 75.0f;
        bool               mPortal2Enabled = false;
        glm::mat4          mPortal2SurfaceTransform = glm::mat4(1.0f);
        glm::vec3          mPortal2CameraPosition = glm::vec3(0.0f, 10.0f, 0.0f);
        glm::vec3          mPortal2CameraTarget = glm::vec3(0.0f, 10.0f, -1.0f);
        glm::vec3          mPortal2CameraUp = glm::vec3(0.0f, 1.0f, 0.0f);
        float              mPortal2CameraFovDegrees = 75.0f;
        ShadowMapResources mShadowMap;
        std::array<lut::ImageWithView, 2> mPortalFarShadowImages;
        std::array<PortalFarShadowHistory, 2> mPortalFarShadowHistories;
        std::array<bool, 2> mPortalFarShadowInitialized{};
        std::array<uint32_t, 2> mPortalShadowResolutions{};

        // Particles
        std::vector<std::unique_ptr<ParticleSystem>> allParticles;
        std::vector<lut::Image> particleImages;
        std::vector<lut::ImageView> particleImageViews;
        std::unordered_map<std::string, VkDescriptorSet> particleTextureDict;

        //===========================UI System================================
        // UI System 保存当前选中的实体 ID saved selected entity ID for UI system
        EditorSceneAdapter mEditorScene;
        EditorProjectActions mEditorProjectActions;
        EditorPlayController* mEditorPlayController = nullptr;
        bool mRenderingGameViewport = false;
        FrameGraph mFrameGraph, mRecordingFrameGraph;
        labut2::GpuPassTimer mPassTimer;
        std::optional<double> mCompletedGpuMs;
        std::optional<lut::GpuPassTimer::Result> mCompletedPasses;
        std::optional<RenderWorker::Ticket> mSlotReady;

        void ReclaimSlot(std::size_t slot) {
            if (auto res = vkWaitForFences(mWindow.device, 1, &mFrameDone[slot].handle,
                VK_TRUE, std::numeric_limits<std::uint64_t>::max()); VK_SUCCESS != res)
                throw lut::Error("vkWaitForFences: {}", lut::to_string(res));
            mCompletedGpuMs = mGpuTimer.ConsumeCompleted(static_cast<uint32_t>(slot));
            mCompletedPasses = mPassTimer.ConsumeCompleted(static_cast<uint32_t>(slot));
        }

        void JoinSlotJob() {
            if (!mSlotReady) return;
            mSlotReady->Wait();
            mSlotReady.reset();
        }

        FrameGraphProfiling mProfileHistory;
        std::vector<std::optional<FrameGraph>> mPassGraphs;
        std::string mProfileDeviceName;
        bool mForceFrameGraphCapture = false;
        UIManager* mRuntimeUiManager = nullptr;
        bool mEditorAvailable = true;
        bool mShowEditorInitially = false;
        bool mRuntimeUiEnabled = true;
        bool mGameContentUiEnabled = true;
        GameHudDraw mGameHudDraw;
        std::function<void()> mGameHudReset;
        // RenderSystem ?????? UI ?????????? RuntimeUiController?
        std::shared_ptr<ImGuiPreviewRenderer> mRuntimeUiRenderer;
        std::unique_ptr<RuntimeUiController> mRuntimeUiController;
        UIElementId mRuntimeUiDebugSelectedElementId = 0;
        std::string mRuntimeUiDebugSelectedScreenName;
        bool mRuntimeUiDebugEnablePicking = false;
        bool mRuntimeUiDebugShowLivePreview = false;
        bool mRuntimeUiDebugShowStack = false;
        bool mRuntimeUiDebugShowBounds = false;
        bool mRuntimeUiDebugShowHitRects = false;
        bool mRuntimeUiDebugShowBindingValues = true;
        bool mRuntimeUiDebugShowAnimationDebug = false;
        //===========================UI System================================

        // 最终 3D 画面相纸
        lut::ImageWithView mFinalScene;
        // 给 ImGui 用的 UI 贴纸 ID
        VkDescriptorSet m_sceneViewportTexId = VK_NULL_HANDLE;

        // UI System 预览专用的照片和描述符集
        struct ThumbnailAsset {
            lut::Image image;
            lut::ImageView view;
            VkDescriptorSet guiSet;
        };

       
        lut::Pipeline mDebugLinePipe;

        // Index of most recently added runtime mesh's material descriptor
        uint32_t mRuntimeMatIndex = 0;

        //
        // Bloom/Composite Handle Members
        //
        // inserted here (bottom of class) so they correctly destruct BEFORE mAllocator
        lut::ImageWithView mBrightImage;
        Bloom mBloom;
        VolumetricLighting mVolumetricLighting;
        std::optional<VolumetricLightingSettings> mLastVolumeSettings;
        EyeAdaptationMeter mEyeMeter;
        EyeExposureController mEyeExposure;
        bool mEyeAdaptationActive = false;

        lut::Pipeline mCompositePipe;
        lut::PipelineLayout mCompPipeLayout;

        lut::DescriptorSetLayout mPostImageLayout;
        lut::DescriptorSetLayout mCompDescLayout;

        std::array<std::vector<VkDescriptorSet>, 2> mCompositeDescriptors;
        // =========================================================
        // (Speed Post-Process) 的句柄和资源
        // =========================================================
        lut::ImageWithView mCompositeOutputImage; // 存放 Composite 合成结果的中间缓冲
        struct PortalShardPreview {
            flecs::entity_t entity = 0;
            float elapsed = 0.0f;
            bool loop = false;
            PortalShardBurst burst;
        };
        PortalShardPreview mPortalShardPreview;
        CheckpointReplica mCheckpointReplica;
        uint32_t mCheckpointBodyId = UINT32_MAX;
        float mCheckpointReplicaStartedAt = 0.0f;
        uint32_t mCheckpointWaveSequence = 0;
        bool mCheckpointSurfaceDirty = false;
        lut::Buffer mCheckpointSurfaceBuffer;
        lut::Pipeline mCheckpointSurfacePipe;
        VkDescriptorSet mCheckpointSurfaceDesc = VK_NULL_HANDLE;
        uint32_t mPortalShardPreviewSequence = 0;
        uint32_t mPortalShardOpeningSequence = 0;
        uint32_t mPortalShardCrossingSequence = 0;
        std::unordered_map<flecs::entity_t, PortalShardBurst> mPortalShardBursts;
        std::vector<PortalShardVisual> mPortalShardVisuals;
        lut::ImageWithView mPortalShardSceneCopy, mPortalViewSceneCopy;
        lut::Pipeline mPortalShardPipe, mPortalBackfacePipe, mPortalBackfaceDepthPipe;
        VkDescriptorSet mPortalShardSceneCopyDesc = VK_NULL_HANDLE;
        VkDescriptorSet mPortalViewShardCopyDesc = VK_NULL_HANDLE;
        lut::Image mPortalWaveMask;
        lut::ImageView mPortalWaveMaskView;
        lut::DescriptorSetLayout mPortalWaveDescLayout;
        VkDescriptorSet mCameraPostDesc = VK_NULL_HANDLE;
        VkDescriptorSet mHandoffPostDesc = VK_NULL_HANDLE;
        lut::ImageWithView mPortalGradeMask;
        VkExtent2D mPortalGradeExtent{};
        PortalGradeHandoff mPortalGradeHandoff;
        PortalGroundSurface mPortalGroundSurface;
        GroundWaveCache mPortalGround, mCheckpointGround;
        lut::Buffer mPortalGroundSlabBuffer;
        std::vector<glm::vec2> mPortalGroundMaterialPoints;
        lut::PipelineLayout mPortalGroundLayout;
        lut::Pipeline mPortalGroundPipe;
        lut::Pipeline mPortalWaveSurfacePipe;
        lut::Pipeline mSpeedPostPipe;
        lut::Pipeline mFocusVolumePipe;
        glsl::FocusVolumeParameters mFocusVolume;
        lut::Pipeline mRestrictedPlayerViewPipe;
        lut::PipelineLayout mRestrictedPlayerViewLayout;
        lut::DescriptorSetLayout mRestrictedPlayerViewInputsLayout;
        lut::DescriptorSetLayout mRestrictedViewSnapshotLayout;
        lut::Pipeline mRestrictedViewMaskPipeline;
        lut::ImageWithView mRestrictedViewMask;
        VkExtent2D mRestrictedViewMaskExtent{};
        struct RestrictedViewInputs {
            VkDescriptorSet set{};
            lut::Buffer scanFrustum;
        };
        std::vector<RestrictedViewInputs> mRestrictedPlayerViewInputSets;
        RestrictedPlayerDepth mRestrictedPlayerDepth;
        RestrictedPlayerDepth mDroneDepth;
        std::optional<glm::mat4> mDroneTerrainView;
        uint64_t mDroneTerrainRevision{};
        lut::DescriptorSetLayout mScanDroneDepthLayout;
        std::vector<VkDescriptorSet> mScanDroneSets;
        lut::PipelineLayout mScanDroneLayout;
        lut::Pipeline mScanDronePipe;
        lut::Pipeline mBufferViewPipe;
        std::array<std::vector<VkDescriptorSet>, 3> mBufferViewDescriptors;
        lut::PipelineLayout mSpeedPostPipeLayout;
        std::vector<VkDescriptorSet> mSpeedPostDescriptors;

		// =========================================================
		//ssr资源
		// =========================================================
        // =========================================================
        // SSR (Screen Space Reflection) 资源
        // =========================================================
        lut::ImageWithView mNormalImage;        // 存法线和粗糙度的 G-Buffer
        lut::ImageWithView mSsrOutputImage;     // 存 SSR 计算出的反射画面
        lut::DescriptorSetLayout mSsrDescLayout;
        lut::PipelineLayout mSsrPipeLayout;
        lut::Pipeline mSsrPipe;
        std::vector<VkDescriptorSet> mSsrDescriptors;
        std::vector<VkImageView> mSsrSources;
        SsrDepthHierarchy mSsrDepthHierarchy;

        // =========================================================
        // 【新增】SSAO (Screen Space Ambient Occlusion) 资源
        // =========================================================
        // 创建 SSAO 的单通道 R8_UNORM 渲染目标
       

        lut::ImageWithView mSsaoRawImage, mSsaoHalfImage, mSsaoPortalDepth;
        lut::ImageWithView mRestrictedViewAo;
        lut::DescriptorSetLayout mSsaoDescLayout;
        lut::PipelineLayout mSsaoPipeLayout;
        lut::Pipeline mSsaoPipe, mGtaoPipe, mSsaoUpsamplePipe;
        AmbientOcclusionMode mLastAmbientOcclusionMode = AmbientOcclusionMode::Ssao;
        std::vector<VkDescriptorSet> mSsaoDescriptors;
        VkDescriptorSet mSsaoUpsampleDescriptor = VK_NULL_HANDLE;
        VkDescriptorSet mSsaoPortalDescriptor = VK_NULL_HANDLE;


        // 【新增】：构建 SSR 的描述符
        VkDescriptorSet BuildSsrDesc(VkImageView colorView, VkImageView depthView, VkImageView normalView, VkBuffer uboBuffer) {
            VkDescriptorSet ds = lut::alloc_desc_set(mWindow, mDescPool.handle, mSsrDescLayout.handle);
            UpdateSsrDesc(ds, colorView, depthView, normalView, uboBuffer);
            return ds;
        }
        VkDescriptorSet BuildSsaoDesc(VkImageView secondaryView) {
            VkDescriptorSet ds = lut::alloc_desc_set(mWindow, mDescPool.handle, mSsaoDescLayout.handle);
            UpdateSsaoDesc(ds, secondaryView);
            return ds;
        }
        private:
            // 存储每个模型专属的照片
            std::unordered_map<std::string, ThumbnailAsset> mThumbnailAssets;
            std::unordered_map<std::string, ThumbnailAsset> mContentBrowserImageAssets; //缓存内容浏览器按路径加载的普通图片

            // 共用的深度缓冲
            lut::Image mThumbnailDepthImg;
            lut::ImageView mThumbnailDepthView;

            // 缓存渲染批次
            std::unordered_map<std::string, std::vector<RenderBatch>> m_previewPrefabCache;

            // 预览状态
            std::string m_previewModelPath = "";
            glm::mat4   m_previewTransform = glm::mat4(1.0f);


            void InitThumbnailPipeline();
            void GenerateModelThumbnail(const std::string& modelPath);
            bool TryLoadModelThumbnailFromCache(const std::string& modelPath);
            void WarmModelThumbnailCache();
            void PreloadModelForPreview(const std::string& path);

            // 【新增】：为极速特效构建 Descriptor Set
            VkDescriptorSet BuildSpeedDesc(VkImageView inputView) {
                VkDescriptorSet ds = lut::alloc_desc_set(mWindow, mDescPool.handle, mPostImageLayout.handle);

                VkDescriptorImageInfo ii{};
                ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                ii.imageView = inputView;
                ii.sampler = mPostSampler.handle;

                VkWriteDescriptorSet w{};
                w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w.dstSet = ds;
                w.dstBinding = 0;
                w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w.descriptorCount = 1;
                w.pImageInfo = &ii;

                vkUpdateDescriptorSets(mWindow.device, 1, &w, 0, nullptr);
                return ds;
            }

    public:

        VkDescriptorSet GetModelThumbnail(const std::string& modelPath);
        VkDescriptorSet GetContentBrowserThumbnail(const std::string& assetPath);
        void SetModelPreview(const std::string& path, const glm::mat4& transform);
        void ClearModelPreview();
        DebugRenderer mDebugRenderer;
        // trigger


    private:
        std::function<void(DebugRenderer&)> mSceneDebugDraw;
        std::function<bool(size_t)> mParticleGroupTriggerQuery;
        std::function<void(size_t)> mParticleGroupRemovedCallback;
        std::function<bool(size_t)> mParticleGroupOwnershipQuery;
    
    };

#include "../UI/RenderSystemRuntimeUi.inl"
} // namespace engine

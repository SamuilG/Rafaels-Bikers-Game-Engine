#pragma once

#include "../Renderer/RenderUtilities/setup.hpp" 
#include <backends/imgui_impl_vulkan.h>
#undef Bool
#include <flecs.h>
#include <glm/glm.hpp>
#include <string>
#include <imgui.h>
#include <format>
#include <print>


namespace engine {

    namespace editor_camera_gizmo { struct CameraView; }

    class RenderSystem;
    class SceneManager;
    class EditorSceneAdapter;
    class AudioSystem;
    class CameraController;
    class EditorPlayController;
    class FrameGraph;
    struct PlayerState;
    struct EditorState;
    struct RenderSettings;
    struct RenderOverrides;
    struct RenderStatistics;
    struct RenderCapabilities;
    struct EyeAdaptationStatus;

    class EngineUi {
    public:
        //================Logging System 日志系统=============================
        //printf
        static void LogPrintf(const char* fmt, ...);
        //std::print
        template <typename... Args>
        static void LogPrint(std::string_view fmt, Args&&... args) {
            std::string msg = std::vformat(fmt, std::make_format_args(args...));
            PushLogMessage(msg);
        }
		//推送到控制台的底层接口//push to console underlying interface
        static void PushLogMessage(const std::string& msg);


        //================Editor workspace and scene snapshots================
		// 绘制顶部主菜单栏//Draw the top main menu bar
        static void DrawMainMenuBar(RenderSystem* renderSys, SceneManager* sceneManager, EditorState& editor, RenderSettings& render, const RenderCapabilities& capabilities, bool& appRunning, EditorPlayController* play = nullptr);

        static void DrawEditorWorkspace();
        static void ResetForNewProject();
		
        // Save named entity transforms, particles and rendering settings in a snapshot.
        static bool SaveProject(SceneManager* sceneManager, RenderSystem* renderSys, const std::string& filepath);
		
        // Restore a scene snapshot onto the currently loaded scene (Ctrl+Shift+O).
        static bool LoadProject(SceneManager* sceneManager, RenderSystem* renderSys, const std::string& filepath,
            bool restoreRenderSettings = true);


        //================Notification System 提示通知=========================
		// 创建一个提示消息窗口//Create a toast message window
        static void ShowToast(const std::string& message);

		// 绘制提示消息窗口//Draw the toast message window
        static void DrawToast(float dt);


        //================Scene Viewport 场景视口==============================
		//视口拖拽接收器//viewport drag-and-drop receiver
        static void DrawViewportDropTarget(RenderSystem* renderSys, SceneManager* sceneManager, const glm::mat4& view, const glm::mat4& proj);
		
        static ImVec2 GetSceneViewportSize();//获取视口在 UI 中的实时尺寸//Get the real-time size of the viewport in the UI
        static VkExtent2D GetSceneViewportPixelExtent();
		
        static ImVec2 GetSceneViewportPos();//获取视口在 UI 中的实时位置//Get the real-time position of the viewport in the UI
        
		//绘制 3D 渲染画面、图标、Gizmo 坐标轴//Draw the 3D rendered scene, icons, and Gizmo axes
        static ImDrawList* GetSceneViewportDrawList();
        static bool DrawLightGizmos(EditorSceneAdapter& scene, const glm::mat4& sceneViewProjection,
            EditorState& editor);
        // Draw after camera updates, using the same scene pose as this frame's render.
        static void DrawPlayerCameraGizmo(VkDescriptorSet icon, const editor_camera_gizmo::CameraView& camera,
            const glm::mat4& sceneViewProjection, EditorState& editor,
            flecs::entity_t cameraEntityId = 0, flecs::entity_t* selectedId = nullptr, bool allowSelection = true);
        static ImVec2 GetGameViewportSize();
        static VkExtent2D GetGameViewportPixelExtent();
        static ImVec2 GetGameViewportPos();
        static ImDrawList* GetGameViewportDrawList();
        static bool IsGameViewportVisible();
        static void DrawGameViewport(VkDescriptorSet gameTexId, EditorState& editor, bool playing, bool paused, bool freeCameraPreview = false);
        static void DrawSceneViewport(VkDescriptorSet sceneTexId, RenderSystem* renderSys, SceneManager* sceneManager, EditorSceneAdapter& editorScene, glm::mat4& view, glm::mat4& proj, flecs::entity_t& selected_id, EditorState& editor, const RenderSettings& render);


        //================Editor Panels 编辑器面板=============================
		//内容浏览器面板（显示 Assets 资源）//Content Browser panel (showing Assets)
        static void DrawContentBrowser(RenderSystem* renderSys, SceneManager* sceneManager, EditorState& editor);

        // Independent editor tools; each owns its visibility/close button.
        static void DrawRenderSettings(RenderSettings& render, const RenderOverrides& overrides, EditorState& editor,
            const RenderCapabilities& capabilities, const EyeAdaptationStatus& eyeStatus, bool sceneScannerAvailable,
            RenderSystem* renderSys = nullptr);
        static void DrawParticlePanel(RenderSettings& render, EditorState& editor, RenderSystem* renderSys, flecs::entity_t& selected_id);
        static void DrawConsole(EditorState& editor);

        //light UI灯光调节面板
        static void DrawLightPanel(SceneManager* sceneManager, EditorState& editor);

        //camera UI相机调节面板
        static void DrawCameraPanel(CameraController& controller, const PlayerState& player, EditorState& editor);
		//调试信息面板//Debug info panel
        static void DrawDebugPanel(EditorState& editor, const RenderStatistics& statistics, const RenderCapabilities& capabilities);
        static void DrawFrameGraph(EditorState& editor, const FrameGraph& graph);
        static void ResetFrameGraphPanel();
		//音频系统面板//Audio system panel
        static void DrawAudioPanel(EditorState& editor, AudioSystem* audioSystem);

		// 场景层级面板与属性检查器（Inspector）//Scene Hierarchy panel with property inspector (Inspector)
        static void DrawSceneHierarchy(RenderSystem* renderSys, SceneManager* sceneManager, EditorSceneAdapter& editorScene, const glm::mat4& view, const glm::mat4& proj, flecs::entity_t& selected_id, EditorState& editor);
		

    private:
        static bool SyncTransformCache(flecs::entity_t id, const glm::mat4& matrix);
        // 编辑器 UI 的状态缓存当前选中的实体、位移、旋转、缩放的数值
		// State cache for the editor UI: currently selected entity, translation, rotation, and scale values
        inline static flecs::entity_t m_current_inspected_id = 0;
        inline static float m_ui_translation[3] = { 0.0f, 0.0f, 0.0f };
        inline static float m_ui_rotation[3] = { 0.0f, 0.0f, 0.0f };
        inline static float m_ui_scale[3] = { 1.0f, 1.0f, 1.0f };
        inline static flecs::entity_t m_selected_light_id = 0;

        //粒子图标显示
        // 用于存储图标贴图的 Vulkan 资源描述符集合 (Vulkan Descriptor Set)
        static VkDescriptorSet s_ParticleIconTexId;
        

    };

} // namespace engine

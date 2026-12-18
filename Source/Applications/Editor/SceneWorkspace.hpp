#pragma once

#include "Runtime/Project/GenericProject.hpp"
#include "Runtime/Project/ProjectStorage.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include <optional>

namespace engine::apps {

// The current and next workspace live for the entire Application loop. UI
// callbacks queue a replacement only when the editing world needs rebuilding.
struct SceneWorkspace {
    std::optional<ProjectDescriptor> project;
    std::string editingScene;

    static SceneWorkspace PrepareOpen(ProjectDescriptor candidate, std::string sceneId,
        const std::function<void(const ProjectDescriptor&, const std::string&)>& validateSelection = {}) {
        if (sceneId.empty()) sceneId = candidate.startupScene;
        if (validateSelection) validateSelection(candidate, sceneId);
        if (candidate.scenes.empty()) {
            if (sceneId != candidate.startupScene) throw std::runtime_error("Unknown project scene: " + sceneId);
            ProjectDescriptor::ValidateOptionalSnapshot(candidate.snapshotPath);
        } else {
            const auto& entry = candidate.Scene(sceneId);
            if (entry.nativeSnapshot) ProjectDescriptor::ValidateOptionalSnapshot(entry.path);
            else PreflightSceneDocumentResources(candidate.ReadScene(sceneId), candidate.assetRoot);
        }
        return {std::move(candidate), std::move(sceneId)};
    }

    void Describe(EditorProjectActions& actions) const {
        if (!project) return;
        actions.projectName = project->name;
        actions.projectFile = ProjectPathText(project->filePath);
        actions.snapshotFile = ProjectPathText(project->snapshotPath);
        actions.activeScene = editingScene;
        actions.startupScene = project->startupScene;
        if (project->scenes.empty()) return;
        actions.snapshotFile = ProjectPathText(project->Scene(editingScene).path);
        actions.scenes.clear();
        for (const auto& entry : project->scenes) actions.scenes.push_back({entry.id, entry.name});
        actions.error.clear();
    }

    void Bind(ProjectDescriptor saved, std::string id, RenderSystem& renderer) {
        project = std::move(saved);
        editingScene = std::move(id);
        renderer.SetSkyboxPath(SceneSkyboxPath("Assets", project->Scene(editingScene).path));
        Describe(renderer.ProjectActions());
        const auto title = GenericProjectOptions(*project, true, editingScene).windowTitle;
        glfwSetWindowTitle(renderer.GetGLFWWindow(), title.c_str());
    }

    void Configure(EditorProjectActions& actions, RenderSystem& renderer, SceneWorkspace& next,
        const std::filesystem::path& activeAssets,
        std::function<void(const ProjectDescriptor&, const std::string&)> validateSelection = {}) {
        actions.genericScene = !project || project->contentModule == "scene";
        Describe(actions);
        if (!actions.genericScene && project->scenes.empty()) return;
        actions.openScene = [this, &next, validateSelection](const std::string& id) -> std::string {
            if (!project) return "Save your project first.";
            auto candidate = ProjectDescriptor::LoadMetadata(project->filePath);
            if (candidate.contentModule != project->contentModule)
                return "The project module changed on disk. Reopen the project.";
            next = PrepareOpen(std::move(candidate), id, validateSelection);
            return {};
        };
        if (!actions.genericScene) {
            if (!project->Scene(editingScene).nativeSnapshot) {
                actions.saveProject = [this](const std::string& path, const nlohmann::json& scene) -> std::string {
                    if (path != ProjectPathText(project->filePath)) return "Save this level in its original project.";
                    project_storage::SaveNativeScene(*project, editingScene, scene);
                    return {};
                };
            }
            return;
        }
        // After a project Save As the live renderer still uses its original
        // mount until a new world is opened. Keep syncing that mount on save.
        actions.saveProject = [this, &renderer, activeAssets](const std::string& path, const nlohmann::json& scene) -> std::string {
            const auto id = project ? editingScene : "main";
            Bind(project_storage::Save(std::filesystem::u8path(path), activeAssets, scene,
                project ? &*project : nullptr, id), id, renderer);
            return {};
        };
        actions.newScene = [this, &next, activeAssets](const std::string& name) -> std::string {
            if (!project) return "Save your project first.";
            auto saved = project_storage::AddScene(*project, activeAssets, name, NewSceneDocument());
            const auto id = saved.scenes.back().id;
            next = {std::move(saved), id};
            return {};
        };
        actions.saveSceneAs = [this, &renderer, activeAssets](const std::string& name, const nlohmann::json& scene) -> std::string {
            if (!project) return "Save your project first.";
            auto [saved, pinnedSkybox] = project_storage::SaveSceneAs(*project, activeAssets, editingScene, name, scene);
            if (!pinnedSkybox.empty() && renderer.GetRenderSettings().environment.skyboxAsset.empty()) {
                auto settings = renderer.GetRenderSettings();
                settings.environment.skyboxAsset = std::move(pinnedSkybox);
                renderer.SetRenderSettings(settings);
            }
            const auto id = saved.scenes.back().id;
            Bind(std::move(saved), id, renderer);
            return {};
        };
        actions.setStartupScene = [this, &renderer]() -> std::string {
            if (!project) return "Save your project first.";
            Bind(project_storage::SetStartupScene(*project, editingScene), editingScene, renderer);
            return {};
        };
    }
};

} // namespace engine::apps

#include "../ApplicationPaths.hpp"
#include "RecentProjects.hpp"
#include "SceneWorkspace.hpp"
#include "GamePackager.hpp"
#include "LocalPlayWindows.hpp"
#include "Runtime/Core/Application.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Project/EditorProjectActions.hpp"
#include "../SceneProjectOptions.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Scene/blank.hpp"
#include "Projects/Bikers/BikersProject.hpp"
#include <cstdlib>
#include <optional>
#include <print>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {
namespace fs = std::filesystem;

fs::path RecentProjectsPath(const fs::path& engineDirectory) {
#ifdef _WIN32
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (size) {
        std::wstring directory(size, L'\0');
        const DWORD written = GetEnvironmentVariableW(L"LOCALAPPDATA", directory.data(), size);
        if (written && written < size) {
            directory.resize(written);
            return fs::path(directory) / "Steer Engine" / "RecentProjects.json";
        }
    }
#else
    if (const char* directory = std::getenv("XDG_CONFIG_HOME"); directory && *directory)
        return fs::path(directory) / "Steer Engine" / "RecentProjects.json";
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::path(home) / ".config" / "Steer Engine" / "RecentProjects.json";
#endif
    return engineDirectory / "Intermediate/Layouts/RecentProjects.json";
}

engine::ApplicationOptions ProjectOptions(const engine::ProjectDescriptor& project, const std::string& editingScene = {}) {
    // Executable-owned registry: Engine has no dependency on native game modules.
    if (project.contentModule == "bikers") return engine::bikers::CreateOptions(project, true, editingScene);
    if (project.contentModule == "scene") return engine::apps::SceneProjectOptions(project, true, editingScene);
    throw std::runtime_error("This editor has no registered content module: " + project.contentModule);
}

#ifdef _WIN32
std::wstring DemoCommand(const fs::path& executable, const engine::ProjectDescriptor& project,
    const std::string& editingScene) {
    // No shell is involved; project paths are passed directly to the executable.
    std::wstring command = L"\"" + executable.wstring() + L"\" --project \"" + project.filePath.wstring() + L"\"";
    if (!project.scenes.empty() && (project.contentModule == "bikers" || project.runtimeModule == "badminton"))
        command += L" --scene " + fs::path(project.Scene(editingScene).id).wstring();
    return command;
}
#endif

std::string RunProject(const fs::path& executable, const engine::ProjectDescriptor& project,
    const std::string& editingScene, engine::GameResolution resolution = {}) {
    if (!fs::is_regular_file(executable))
        return "Build the Demo target for this configuration before running the project.";
#ifdef _WIN32
    auto command = DemoCommand(executable,project,editingScene);
    if (resolution.IsValid() && !resolution.IsAutomatic())
        command += L" --resolution " + std::to_wstring(resolution.width) + L"x" + std::to_wstring(resolution.height);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const auto directory = executable.parent_path().wstring();
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, directory.c_str(), &startup, &process))
        return "Could not start Demo (Windows error " + std::to_string(GetLastError()) + ").";
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return {};
#else
    return "Run Demo --project <project file> from the command line on this platform.";
#endif
}
}

int main(int argc, char** argv) try {
    const auto arguments = engine::apps::CommandLinePaths(argc, argv);
    const auto executable = fs::absolute(arguments.front());
    std::optional<fs::path> initialProject;
    if (arguments.size() == 2) initialProject = fs::absolute(arguments[1]);
    else if (arguments.size() == 3 && arguments[1] == "--project") initialProject = fs::absolute(arguments[2]);
    else if (arguments.size() != 1) throw std::runtime_error("Usage: Editor [--project] <file.steerproj>");
    engine::apps::UseRepositoryAssets(arguments.front());
    const auto engineDirectory = fs::current_path();
    engine::apps::RecentProjects history(RecentProjectsPath(engineDirectory));
    const auto exampleProject = engineDirectory / "Projects/Bikers/Bikers.steerproj";
#ifdef _WIN32
    const auto demoExecutable = executable.parent_path() / "Demo.exe";
    engine::apps::GamePackager packager(engineDirectory);
#else
    const auto demoExecutable = executable.parent_path() / "Demo";
#endif
    engine::apps::SceneWorkspace workspace;
    auto& currentProject = workspace.project;
    if (initialProject) {
        currentProject = engine::ProjectDescriptor::Load(*initialProject);
        ProjectOptions(*currentProject);
    }

    for (;;) {
        engine::apps::SceneWorkspace next;
#ifdef _WIN32
        engine::apps::LocalPlayWindows localPlay;
#endif
        bool closeProject = false;
        engine::ApplicationOptions options;
        if (currentProject) {
            if (workspace.editingScene.empty()) workspace.editingScene = currentProject->startupScene;
            options = ProjectOptions(*currentProject, workspace.editingScene);
            fs::current_path(currentProject->assetRoot.parent_path());
        } else {
            fs::current_path(engineDirectory);
            options.createScene = [] { return std::make_unique<engine::blank>(); };
            options.windowTitle = "Steer Engine - Editor";
            options.imguiIniPath = (engineDirectory / "Intermediate/Layouts/Editor.ini").string();
            options.editorAvailable = true;
            options.showEditorInitially = true;
            options.editingProject = true;
            options.genericScene = true;
            options.playInEditorAvailable = true;
        }
        auto configureContent = std::move(options.configureRenderer);
        options.configureRenderer = [&, configureContent = std::move(configureContent)](engine::RenderSystem& renderer) {
            if (configureContent) configureContent(renderer);
            engine::EditorProjectActions actions;
            workspace.Configure(actions, renderer, next, fs::current_path() / "Assets", ProjectOptions);
#ifdef _WIN32
            packager.Configure(actions, currentProject);
            if (currentProject && currentProject->runtimeModule=="badminton" &&
                (workspace.editingScene=="main" || workspace.editingScene=="level2")) {
                actions.startLocalPlay = [&, window=renderer.GetGLFWWindow()] {
                    int x=0,y=0,w=0,h=0;
                    glfwGetWindowPos(window,&x,&y);
                    glfwGetWindowSize(window,&w,&h);
                    return localPlay.start(demoExecutable,
                        DemoCommand(demoExecutable,*currentProject,workspace.editingScene),{x+w/2,y+h/2});
                };
                actions.stopLocalPlay = [&] { localPlay.stop(); };
                actions.pollLocalPlay = [&] { return localPlay.poll(); };
            }
#endif
            if (fs::is_regular_file(exampleProject)) actions.exampleProjectFile = engine::ProjectPathText(exampleProject);
            actions.listRecentProjects = [&] { return history.Projects(); };
            actions.openProject = [&](const std::string& path, const std::string& sceneId) -> std::string {
                try {
                    next = engine::apps::SceneWorkspace::PrepareOpen(
                        engine::ProjectDescriptor::LoadMetadata(fs::u8path(path)), sceneId, ProjectOptions);
                    return {};
                } catch (const std::exception& error) {
                    return error.what();
                }
            };
            if (actions.genericScene && actions.saveProject) {
                actions.saveProject = [&, save = std::move(actions.saveProject)](const std::string& path, const nlohmann::json& scene) {
                    const auto previous = currentProject ? currentProject->filePath : fs::path{};
                    const auto error = save(path, scene);
                    if (error.empty() && currentProject && currentProject->filePath != previous)
                        history.Record(currentProject->filePath);
                    return error;
                };
            }
            actions.closeProject = [&] { closeProject = true; };
            actions.runProject = [&, renderSystem = &renderer] {
                const auto display = renderSystem->GetDisplaySettings();
                const engine::GameResolution resolution{display.width, display.height};
                return currentProject ? RunProject(demoExecutable, *currentProject, workspace.editingScene,
                    resolution.IsValid() ? resolution : engine::GameResolution{}) :
                    "Save this project before running it in a separate window.";
            };
            renderer.SetEditorProjectActions(std::move(actions));
        };
        {
            // Destroy device/world resources before switching asset directories.
            engine::Application app(std::move(options));
            if (currentProject) history.Record(currentProject->filePath);
            app.ShowMainWindow();
#ifdef _WIN32
            // Keep the tools responsive without drawing a third uncapped scene.
            app.Run([&](bool focused) {
                return localPlay.active() ? (focused ? 60u : 12u) : 0u;
            });
#else
            app.Run();
#endif
        }
        if (!next.project && !closeProject) break;
        workspace = std::move(next);
    }
    return 0;
}
catch (const std::exception& error) {
    std::print(stderr, "Editor startup failed: {}\n", error.what());
#ifdef _WIN32
    MessageBoxA(nullptr, error.what(), "Steer Engine - Project Error", MB_OK | MB_ICONERROR);
#endif
    return 1;
}

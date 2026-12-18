#include "Projects/Bikers/BikersProject.hpp"
#include "Runtime/Core/Application.hpp"
#include "Runtime/LoadEngineSplash/StartupSplash.hpp"
#include "Runtime/Project/GenericProject.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "../ApplicationPaths.hpp"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {
int RunPlayer(bool validate) {
    namespace fs = std::filesystem;
    // Never fall back to the working directory or the engine's source tree.
    std::wstring executable(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, executable.data(), DWORD(executable.size()));
    if (!length || length >= executable.size()) throw std::runtime_error("Cannot locate the game executable.");
    executable.resize(length);
    fs::current_path(fs::path(executable).parent_path());

    const auto project = engine::ProjectDescriptor::Load("Game.json");
    if (project.assetRoot != project.filePath.parent_path() / "Assets" || project.scenes.size() != 1)
        throw std::runtime_error("Game.json must reference local Assets and exactly one scene.");
    if (!fs::is_regular_file(project.snapshotPath))
        throw std::runtime_error("Missing packaged scene: " + engine::ProjectPathText(project.snapshotPath));
    labut2::set_engine_asset_directory(project.assetRoot);
    auto options = project.contentModule == "scene"
        ? engine::GenericProjectOptions(project, false)
        : engine::bikers::CreateOptions(project, false);
    options.imguiIniPath.clear();
    // The exporter invokes the packaged executable with redirected streams.
    // Descriptor, scene and module checks don't need a GPU or a visible window.
    if (validate) return 0;

    engine::StartupSplash splash;
    splash.SetTitleText(project.name);
    splash.SetVersionText(project.scenes.front().name);
    splash.Show();
    engine::Application app(std::move(options), [&splash](float progress, std::string_view stage) {
        splash.SetProgress(progress, stage);
    });
    splash.Close();
    app.ShowMainWindow();
    app.Run();
    return 0;
}
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    // Keep std::print usable from Explorer without swallowing redirected errors.
    if (!GetStdHandle(STD_OUTPUT_HANDLE)) std::freopen("NUL", "w", stdout);
    if (!GetStdHandle(STD_ERROR_HANDLE)) std::freopen("NUL", "w", stderr);
    bool validate = false;
    try {
        const auto args = engine::apps::CommandLinePaths(0, nullptr);
        validate = args.size() == 2 && args[1] == "--validate";
        return RunPlayer(validate);
    } catch (const std::exception& error) {
        const auto message = error.what();
        std::fprintf(stderr, "Player startup failed: %s\n", message);
        if (!validate) {
            std::wstring text(std::strlen(message) + 1, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, message, -1, text.data(), int(text.size()));
            MessageBoxW(nullptr, text.c_str(), L"Steer Player", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}

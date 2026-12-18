#include "Projects/Bikers/BikersProject.hpp"
#include "Runtime/Core/Application.hpp"
#include "Runtime/LoadEngineSplash/StartupSplash.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Rhi/load.hpp"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) try {
    namespace fs = std::filesystem;
    // The windowed host has no console. Keep std::print usable on launch
    // from Explorer while allowing redirected output for smoke tests.
    if (!GetStdHandle(STD_OUTPUT_HANDLE)) std::freopen("NUL", "w", stdout);
    if (!GetStdHandle(STD_ERROR_HANDLE)) std::freopen("NUL", "w", stderr);

    std::wstring executable(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, executable.data(), DWORD(executable.size()));
    if (!length || length >= executable.size()) throw std::runtime_error("Cannot locate BikersDemo.exe.");
    executable.resize(length);
    fs::current_path(fs::path(executable).parent_path());
    labut2::set_engine_asset_directory("Assets");

    engine::ProjectDescriptor project;
    project.name = "Rafael's Bikers";
    project.contentModule = "bikers";
    project.startupScene = "level1";
    project.assetRoot = "Assets";
    project.snapshotPath = "Assets/Scenes/Main.snapshot.json";
    if (!fs::is_regular_file(project.snapshotPath))
        throw std::runtime_error("Missing Level 1. Extract the entire ZIP before starting the game.");
    auto options = engine::bikers::CreateOptions(project, false);

    engine::StartupSplash splash;
    splash.SetTitleText(project.name);
    splash.SetVersionText("Level 1");
    splash.Show();
    engine::Application app(std::move(options), [&splash](float progress, std::string_view stage) {
        splash.SetProgress(progress, stage);
    });
    splash.Close();
    app.ShowMainWindow();
    app.Run();
    return 0;
} catch (const std::exception& error) {
    const auto message = error.what();
    std::wstring text(std::strlen(message) + 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, message, -1, text.data(), int(text.size()));
    MessageBoxW(nullptr, text.c_str(), L"Bikers Demo", MB_OK | MB_ICONERROR);
    return 1;
}

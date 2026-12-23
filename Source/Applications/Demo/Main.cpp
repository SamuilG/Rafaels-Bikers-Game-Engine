#include "../ApplicationPaths.hpp"
#include "Projects/Bikers/BikersProject.hpp"
#include "Runtime/Core/Application.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "../SceneProjectOptions.hpp"
#include "Runtime/LoadEngineSplash/StartupSplash.hpp"
#include <charconv>
#include <filesystem>
#include <print>
#include <stdexcept>
#include <string_view>

namespace {
engine::GameResolution ParseResolution(std::string_view text) {
    const auto separator = text.find_first_of("xX");
    engine::GameResolution resolution;
    if (separator != std::string_view::npos) {
        const auto* begin = text.data();
        const auto* end = begin + text.size();
        const auto width = std::from_chars(begin, begin + separator, resolution.width);
        const auto height = std::from_chars(begin + separator + 1, end, resolution.height);
        if (width.ec == std::errc{} && width.ptr == begin + separator &&
            height.ec == std::errc{} && height.ptr == end &&
            resolution.IsValid() && !resolution.IsAutomatic()) return resolution;
    }
    throw std::runtime_error("--resolution requires WIDTHxHEIGHT, from 640x360 through 7680x4320.");
}
}

int main(int argc, char** argv) try {
    namespace fs = std::filesystem;
    const auto arguments = engine::apps::CommandLinePaths(argc, argv);
    fs::path projectPath;
    std::string sceneId;
    engine::GameResolution windowResolution;
    // Resolve arguments before discovery or the project asset mount changes cwd.
    for (std::size_t index = 1; index < arguments.size(); ++index) {
        auto argument = arguments[index];
        if (argument == "--resolution") {
            if (!windowResolution.IsAutomatic() || ++index >= arguments.size())
                throw std::runtime_error("Specify one window size with --resolution WIDTHxHEIGHT.");
            windowResolution = ParseResolution(engine::ProjectPathText(arguments[index]));
            continue;
        }
        if (argument == "--scene") {
            if (!sceneId.empty() || ++index >= arguments.size() || arguments[index].empty())
                throw std::runtime_error("Specify one project scene ID with --scene.");
            sceneId = engine::ProjectPathText(arguments[index]);
            continue;
        }
        if (argument == "--project") {
            if (++index >= arguments.size()) throw std::runtime_error("--project requires a project file.");
            argument = arguments[index];
        }
        else if (!argument.empty() && argument.native().front() == '-') {
            throw std::runtime_error("Unknown Demo argument: " + engine::ProjectPathText(argument));
        }
        if (argument.empty() || !projectPath.empty())
            throw std::runtime_error("Specify one project file: Demo.exe [--project] <file.steerproj>.");
        projectPath = fs::absolute(argument);
    }

    engine::apps::UseRepositoryAssets(arguments.front());
    if (projectPath.empty())
        projectPath = fs::current_path() / "Projects/Bikers/Bikers.steerproj";
    auto project = sceneId.empty() ? engine::ProjectDescriptor::Load(projectPath)
                                        : engine::ProjectDescriptor::LoadMetadata(projectPath);
    if (!sceneId.empty() && project.contentModule=="scene") {
        project.snapshotPath=project.Scene(sceneId).path;
        project.startupScene=sceneId; // command-line override, never saved to the project
    }
    auto options = project.contentModule == "scene"
        ? engine::apps::SceneProjectOptions(project, false)
        : engine::bikers::CreateOptions(project, false, sceneId);
    options.windowResolution = windowResolution;
    if (!sceneId.empty()) {
        if (options.genericScene) project.ReadScene(sceneId);
        else engine::ProjectDescriptor::ValidateOptionalSnapshot(std::filesystem::u8path(options.sceneSnapshotPath));
    }
    fs::current_path(project.assetRoot.parent_path());

    engine::StartupSplash splash;
    splash.SetVideoPath(L"Assets/Splash/video.mp4");
    splash.Show();
    engine::Application app(std::move(options), [&splash](float progress, std::string_view stage) {
        splash.SetProgress(progress, stage);
    });
    splash.Close();
    app.ShowMainWindow();
    app.Run();
    return 0;
}
catch (const std::exception& error) {
    std::print(stderr, "Demo startup failed: {}\n", error.what());
    return 1;
}

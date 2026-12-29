#include "../ApplicationPaths.hpp"
#include "Projects/Bikers/BikersProject.hpp"
#include "Runtime/Core/Application.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "../SceneProjectOptions.hpp"
#include "Runtime/LoadEngineSplash/StartupSplash.hpp"
#ifdef _WIN32
#include "../LocalPlayChannel.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <imm.h>
#pragma comment(lib,"imm32.lib")
#endif
#include <charconv>
#include <filesystem>
#include <print>
#include <stdexcept>
#include <string_view>

namespace {
#ifdef _WIN32
void ConfigureLocalPlay(engine::ApplicationOptions& options, const engine::ProjectDescriptor& project,
                        const std::wstring& session, bool host) {
    using Channel=engine::apps::LocalPlayChannel;
    if (project.runtimeModule!="badminton" || (project.startupScene!="main" && project.startupScene!="level2"))
        throw std::runtime_error("This scene does not support a local match.");
    const auto channel=Channel::Map(session,false);
    const auto work=channel->workArea;
    const int slot=(work.right-work.left)/2;
    const int width=std::clamp(std::min(slot-24,int(work.bottom-work.top-72)*16/9),640,960);
    options.windowResolution={width,width*9/16};
    options.windowTitle+=host?"  |  1 - Host":"  |  2 - Guest";
    // These are disposable instances. Never share the runtime layout file.
    options.imguiIniPath.clear();
    options.configureRenderer=[work,slot,host,channel](engine::RenderSystem& renderer) {
        ImGui::GetIO().IniFilename=nullptr;
        auto* window=renderer.GetGLFWWindow();
        int w=0,h=0;
        glfwGetWindowSize(window,&w,&h);
        const int x=work.left+(host?0:slot)+(slot-w)/2;
        glfwSetWindowPos(window,x,work.top+(work.bottom-work.top-h)/2);
        const auto native=glfwGetWin32Window(window);
        // These two game-only windows have no text fields. A pending IME
        // composition otherwise consumes movement, serve and switch keys.
        ImmAssociateContext(native,nullptr);
        channel->registerWindow(host?0:1,native);
    };
    const bool second=project.startupScene=="level2";
    options.createRuntimeScene=[channel,host,second] {
        return badminton::createLocalScene(second,{
            host,
            [channel] { return static_cast<std::uint16_t>(Channel::read(channel->port)); },
            [channel](std::uint16_t port) { InterlockedExchange(&channel->port,port); },
            [channel,host](bool joined) { InterlockedExchange(&channel->players[host?0:1],joined?1:-1); },
            [channel,host](bool captured) { return channel->switchWindow(host?0:1,captured); },
            [channel,host] {
                const int side=host?0:1;
                const LONG mode=InterlockedExchange(&channel->handoff[side],0);
                if (mode==1) {
                    const auto window=static_cast<HWND>(LongToHandle(Channel::read(channel->windows[side])));
                    RECT rect{};
                    if (GetForegroundWindow()==window && GetClientRect(window,&rect)) {
                        POINT centre{rect.right/2,rect.bottom/2};
                        if (ClientToScreen(window,&centre)) SetCursorPos(centre.x,centre.y);
                    }
                }
                return mode==2;
            }
        });
    };
}
#endif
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
    bool localPlay=false;
#ifdef _WIN32
    bool host=false;
    std::wstring session;
#endif
    // Resolve arguments before discovery or the project asset mount changes cwd.
    for (std::size_t index = 1; index < arguments.size(); ++index) {
        auto argument = arguments[index];
#ifdef _WIN32
        if (argument=="--local-play") {
            if (localPlay || index+2>=arguments.size() ||
                (arguments[index+1]!="host" && arguments[index+1]!="guest"))
                throw std::runtime_error("Expected --local-play host|guest SESSION.");
            localPlay=true;
            host=arguments[++index]=="host";
            session=arguments[++index].wstring();
            continue;
        }
#endif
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
#ifdef _WIN32
    if (localPlay) ConfigureLocalPlay(options,project,session,host);
#endif
    if (!sceneId.empty()) {
        if (options.genericScene) project.ReadScene(sceneId);
        else engine::ProjectDescriptor::ValidateOptionalSnapshot(std::filesystem::u8path(options.sceneSnapshotPath));
    }
    fs::current_path(project.assetRoot.parent_path());

    engine::StartupSplash splash;
    splash.SetVideoPath(L"Assets/Splash/video.mp4");
    if (!localPlay) splash.Show();
    engine::Application app(std::move(options), [&splash](float progress, std::string_view stage) {
        splash.SetProgress(progress, stage);
    });
    splash.Close();
    app.ShowMainWindow();
    if (localPlay) {
        // Give both Vulkan queues room to present, including the inactive peer.
        app.Run([](bool focused) { return focused ? 120u : 60u; });
    } else app.Run();
    return 0;
}
catch (const std::exception& error) {
    std::print(stderr, "Demo startup failed: {}\n", error.what());
    return 1;
}

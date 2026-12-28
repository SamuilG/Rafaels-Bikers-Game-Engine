#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/UserState/UserState.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/UI/EditorLayout.hpp"
#include "Applications/ApplicationPaths.hpp"
#include <iostream>
#include <stdexcept>

using namespace engine;

namespace {
    void Require(bool condition, const char* message) {
        if (!condition) throw std::runtime_error(message);
    }

    void RunResolutionRegression() {
        bool running = true;
        UserState state;
        auto renderState = state.Renderer();
        auto sceneState = state.Scene();
        PhysicsSystem physics;
        physics.Init();
        SceneManager scene(&physics);
        scene.SetState(&sceneState);
        scene.Init();
        RenderSystem renderer(running, &scene);
        renderer.SetState(&renderState);
        renderer.ConfigureHost(true, true, false);
        renderer.Init();
        // A real hidden Vulkan/GLFW editor window, with no user layout writes.
        ImGui::GetIO().IniFilename = nullptr;
        EditorPlayController play;
        play.Configure(true);
        renderer.SetEditorPlayController(&play);
        renderer.SetFrameGraphProfiling(true);
        state.editor.focusGameViewport = true;
        state.editor.showFrameGraph = false;
        state.editor.showRenderSettings = false;
        state.render.superResolution = SuperResolution::Off;
        state.render.taaEnabled = true;
        const auto native = renderer.GetGLFWWindow();
        int originalWidth = 0, originalHeight = 0;
        glfwGetWindowSize(native, &originalWidth, &originalHeight);

        auto frame = [&]() {
            glfwPollEvents();
            renderer.BeginGameFrame();
            scene.Update(1.0f / 60.0f);
            renderer.Update(1.0f / 60.0f);
            Require(running, "Renderer stopped during resolution changes");
        };
        auto settle = [&](auto predicate, const char* failure) {
            for (int index = 0; index < 20; ++index) {
                frame();
                if (renderer.HasPresentedFrame() && predicate()) return;
            }
            const auto& graph = renderer.GetFrameGraph();
            const auto pixels = EngineUi::GetGameViewportPixelExtent();
            std::cerr << "Captured view=" << graph.view << " profile=" << graph.profileContext.width << 'x'
                << graph.profileContext.height << " GameVisible=" << state.editor.isGameViewportVisible
                << " SceneVisible=" << state.editor.isSceneViewportVisible << " canvas=" << pixels.width << 'x' << pixels.height << '\n';
            for (const auto& texture : graph.textures) std::cerr << texture.name << ' ' << texture.desc.width << 'x' << texture.desc.height << '\n';
            throw std::runtime_error(failure);
        };
        auto matches = [&](const char* name, uint32_t width, uint32_t height) {
            const auto& textures = renderer.GetFrameGraph().textures;
            return std::any_of(textures.begin(), textures.end(), [&](const auto& texture) {
                return texture.name == name && texture.desc.width == width && texture.desc.height == height;
            });
        };
        auto gameExtent = [&](uint32_t width, uint32_t height) {
            const auto& graph = renderer.GetFrameGraph();
            const auto pixels = EngineUi::GetGameViewportPixelExtent();
            return state.editor.isGameViewportVisible && graph.view.starts_with("Game viewport") &&
                pixels.width == width && pixels.height == height &&
                graph.profileContext.width == width && graph.profileContext.height == height &&
                matches("Viewport output", width, height) && matches("Scene depth", width, height) &&
                matches("TAA history A", width, height);
        };
        auto checkNative = [&](int expectedWidth, int expectedHeight) {
            int width, height;
            glfwGetWindowSize(native, &width, &height);
            Require(width == expectedWidth && height == expectedHeight,
                "Embedded game resolution resized the editor's native window");
        };
        const auto activate = [&](ImGuiID id) {
            ImGui::ActivateItemByID(id);
            frame();
            frame();
        };
        const auto settingsControl = [&](const char* label) -> ImGuiID {
            auto* panel = ImGui::FindWindowByName(editor_layout::kRenderSettings);
            Require(panel && panel->Active && !panel->SkipItems, "Render Settings is not visible");
            const auto output = panel->GetID("##RenderOutputBody");
            for (auto* child : panel->DC.ChildWindows)
                if (child->ChildId == output && child->Active && !child->SkipItems)
                    return child->GetID(label);
            throw std::runtime_error("Render Settings must open on the Output page");
        };
        const auto chooseGameSize = [&](const char* label) {
            activate(settingsControl("###GameResolution"));
            const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
            Require(!popups.empty() && popups.back().Window, "Render Settings did not open the Game resolution selector");
            activate(popups.back().Window->GetID(label));
        };
        const auto enterDimension = [&](const char* control, const char* text) {
            const auto id = settingsControl(control);
            activate(id);
            Require(ImGui::GetActiveID() == id, "Game resolution dimension is not editable");
            auto& io = ImGui::GetIO();
            io.AddInputCharactersUTF8(text);
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, true);
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, false);
            frame();
        };

        // Initial docking intentionally chooses Scene. Select Game after the
        // layout exists, exactly as a user selecting its tab would do.
        for (int index = 0; index < 4; ++index) frame();
        state.editor.focusGameViewport = true;
        settle([&] { return state.editor.isGameViewportVisible; }, "Game Viewport did not open in automatic mode");
        auto* game = ImGui::FindWindowByName(editor_layout::kGameViewport);
        const auto origin = EngineUi::GetGameViewportPos();
        Require(game && origin.x == game->DC.CursorStartPos.x && origin.y == game->DC.CursorStartPos.y,
            "Automatic Game preview lost canvas pixels to an extra UI row");
        activate(game->GetID("##GameResolution"));
        Require(ImGui::GetCurrentContext()->OpenPopupStack.empty(), "Game resolution selector is still present in Game Viewport");

        state.editor.showRenderSettings = true;
        state.editor.showEntityInspector = false;
        frame(); frame();
        chooseGameSize("1280 x 720");
        settle([&] { return gameExtent(1280, 720); }, "Embedded 720p did not allocate exact output/depth/TAA/profile extents");
        checkNative(originalWidth, originalHeight);
        Require(renderer.GetDisplaySettings().width == 1280 && renderer.GetDisplaySettings().height == 720,
            "Embedded display query reported editor window size instead of game size");
        std::cout << "PASS resolution selector lives in Render Settings; 720p preset produces exact embedded render extents\n";

        enterDimension("###GameResolutionWidth", "1000");
        enterDimension("###GameResolutionHeight", "700");
        activate(settingsControl("###ApplyGameResolution"));
        settle([&] { return gameExtent(1000, 700); }, "Custom output was bucketed or clamped to its dock rectangle");
        checkNative(originalWidth, originalHeight);
        glfwSetWindowSize(native, 640, 480);
        settle([&] {
            int width, height;
            glfwGetFramebufferSize(native, &width, &height);
            return gameExtent(1000, 700) && matches("Swapchain", uint32_t(width), uint32_t(height));
        }, "Smaller editor framebuffer changed the fixed game output or failed to recreate its swapchain");
        checkNative(640, 480);
        const auto size = EngineUi::GetGameViewportSize();
        Require(size.x > 1 && size.y > 1 && size.x < 1000 && size.y < 700,
            "Fixed target must fit as a smaller image inside the editor");
        Require(std::abs(size.x / size.y - 1000.0f / 700.0f) < 0.002f,
            "Custom game target was stretched in its docked preview");
        const auto previous = state.editor.gameResolution;
        Require(!renderer.ApplyDisplaySettings({1280, 720, true}), "Embedded fullscreen request must not take over editor");
        Require(!renderer.ApplyDisplaySettings({0, 720, false}) && !renderer.ApplyDisplaySettings({9000, 9000, false}),
            "Invalid resolution requests reached render target allocation");
        Require(state.editor.gameResolution == previous, "Rejected display settings changed the accepted game size");
        std::cout << "PASS exact custom resolution survives smaller editor framebuffer; invalid/fullscreen requests preserve state\n";

        state.editor.focusSceneViewport = true;
        settle([&] {
            const auto& graph = renderer.GetFrameGraph();
            return state.editor.isSceneViewportVisible && graph.view.starts_with("Scene viewport") &&
                (graph.profileContext.width != 1000 || graph.profileContext.height != 700);
        }, "Fixed Game resolution leaked into the Scene render route");
        Require(state.editor.gameResolution == previous, "Switching to Scene lost the selected game resolution");
        std::cout << "PASS Scene render route remains independent of fixed Game output\n";

        state.editor.focusGameViewport = true;
        frame();
        chooseGameSize("Auto (fit Game panel)");
        settle([&] {
            const auto& graph = renderer.GetFrameGraph();
            const auto pixels = EngineUi::GetGameViewportPixelExtent();
            int width, height;
            glfwGetFramebufferSize(native, &width, &height);
            return state.editor.isGameViewportVisible && graph.view.starts_with("Game viewport") &&
                pixels.width > 0 && pixels.height > 0 &&
                graph.profileContext.width <= uint32_t(width) && graph.profileContext.height <= uint32_t(height) &&
                (graph.profileContext.width != 1000 || graph.profileContext.height != 700);
        }, "Automatic Game size did not resume following the dock/framebuffer extent");
        const auto automatic = renderer.GetDisplaySettings();
        const auto pixels = EngineUi::GetGameViewportPixelExtent();
        Require(automatic.width == int(pixels.width) && automatic.height == int(pixels.height),
            "Automatic display query does not match actual canvas pixels");
        std::cout << "PASS automatic sizing resumes after fixed resolution\n";

        renderer.SetEditorPlayController(nullptr);
        state.editor.showEngineUi = false;
        Require(renderer.ApplyDisplaySettings({800, 600, false}), "Standalone windowed resize request was rejected");
        settle([&] {
            int width, height;
            glfwGetFramebufferSize(native, &width, &height);
            const auto& profile = renderer.GetFrameGraph().profileContext;
            return profile.width == uint32_t(width) && profile.height == uint32_t(height) &&
                matches("Swapchain", uint32_t(width), uint32_t(height));
        }, "Standalone resize did not recreate the swapchain and rendered output");
        checkNative(800, 600);
        const auto standalone = renderer.GetDisplaySettings();
        Require(standalone.width == 800 && standalone.height == 600 && !standalone.fullscreen,
            "Standalone display query did not report the resized native window");
        std::cout << "PASS actual standalone native resize, display readback and swapchain recreation\n";

        renderer.Shutdown();
        scene.Shutdown();
        physics.Shutdown();
    }
}

int main(int argc, char** argv) {
    try {
        const auto paths = engine::apps::CommandLinePaths(argc, argv);
        engine::apps::UseRepositoryAssets(paths.front());
        RunResolutionRegression();
        std::cout << "6 game resolution Vulkan integration groups passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

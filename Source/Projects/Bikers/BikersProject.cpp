#include "BikersProject.hpp"

#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Scene/blank.hpp"
#include "Runtime/Scene/level1.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include "Runtime/UI/GameUi.hpp"
#include <algorithm>
#include <filesystem>
#include <numbers>
#include <stdexcept>

namespace engine::bikers {

ApplicationOptions CreateOptions(const ProjectDescriptor& project, bool editor, const std::string& sceneId) {
    if (project.contentModule != "bikers")
        throw std::runtime_error("Bikers project cannot load content module: " + project.contentModule);
    const auto& id = sceneId.empty() ? project.startupScene : sceneId;
    const auto* entry = project.scenes.empty() ? nullptr : &project.Scene(id);
    const bool leeds = id == "level2";
    if ((leeds && (!entry || entry->nativeSnapshot)) ||
        (!leeds && (id != "level1" || (entry && !entry->nativeSnapshot))))
        throw std::runtime_error("Unsupported Bikers scene or scene kind: " + id);

    // Check core content before constructing Vulkan/physics systems.
    for (const auto* relative : {
        "Models/tbikeWithAnchor.glb", "Models/character.glb",
        "ui/MainMenu.ui.json", "ui/HUD.ui.json",
        "ui/AbilityUnlock.ui.json", "ui/PauseMenu.ui.json", "ui/Settings.ui.json",
        "ui/Win.ui.json", "ui/RespawnPrompt.ui.json", "Sounds/BikeChain.mp3" }) {
        const auto path = project.assetRoot / relative;
        if (!std::filesystem::is_regular_file(path))
            throw std::runtime_error("Bikers project asset is missing: " + ProjectPathText(path));
    }

    ApplicationOptions options;
    options.windowTitle = editor ? "Steer Engine - " + project.name : project.name + " - Demo";
    if (entry) options.windowTitle += " / " + entry->name;
#ifndef STEER_PLAYER_ONLY
    options.imguiIniPath = (project.filePath.parent_path() / ".steer" /
        (editor ? "Editor.ini" : "Demo.ini")).string();
#endif
    options.editorAvailable = editor;
    options.showEditorInitially = editor;
    options.runtimeUiEnabled = true;
    options.startPlaying = leeds && !editor;
    options.editingProject = editor;
    options.playInEditorAvailable = editor;
    options.sceneSnapshotPath = ProjectPathText(entry ? entry->path : project.snapshotPath);
    if (leeds) {
        options.genericScene = true;
        options.createScene = [] { return std::make_unique<blank>(); };
        options.createRuntimeScene = [] {
            // Start above the asphalt, looking down the road in +Z.
            constexpr float leedsBikeScale = 0.75f;
            return std::make_unique<level>(glm::vec3(0.8f, 0.20f, 38.0f), std::numbers::pi_v<float>, leedsBikeScale);
        };
        options.editorCameraPosition = {0.8f, 3.2f, 31.0f};
        options.editorCameraTarget = {0.8f, 0.4f, 44.0f};
    } else {
        if (!std::filesystem::is_regular_file(project.assetRoot / "Models/Level.glb"))
            throw std::runtime_error("Bikers Level 1 requires Models/Level.glb.");
        options.createScene = [] { return std::make_unique<level>(); };
        options.editorCameraPosition = {-145.0f, 10.0f, -72.0f};
        options.editorCameraTarget = {-152.0f, 3.0f, -84.0f};
    }
    options.configureRenderer = [](RenderSystem& renderer) {
        renderer.EnableDayNightCycleShortcut();
#ifndef STEER_PLAYER_ONLY
        renderer.EnableSceneScanner();
        renderer.EnableRestrictedPlayerView("Bike_0::headlight", "Bike_0");
#endif
        renderer.SetGameHudCallbacks(
            [&renderer, warmed = false](const HudData& hud, const ImVec2& position, const ImVec2& size) mutable {
                // Toast glyphs use the default font. Batch their initial atlas
                // upload with the HUD so a new checkpoint/gate cannot stall it.
                if (!warmed) {
                    auto* font = ImGui::GetFontBaked();
                    for (int c = 32; c < 127; ++c) font->FindGlyph(static_cast<ImWchar>(c));
                    warmed = true;
                }
                GameUi::DrawHud(hud, position, size,
                    [&renderer](const char* path) {
                        return (ImTextureID)renderer.GetContentBrowserThumbnail(path);
                    });
            }, [] { GameUi::ResetTransientState(); });
    };
    options.preloadRuntimeUi = [](RuntimeUiController& ui) {
        for (const auto* path : {
            "Assets/ui/MainMenu.ui.json", "Assets/ui/HUD.ui.json",
            "Assets/ui/AbilityUnlock.ui.json", "Assets/ui/PauseMenu.ui.json",
            "Assets/ui/Settings.ui.json", "Assets/ui/Win.ui.json" }) {
            if (!ui.PreloadWidget(path))
                throw std::runtime_error(std::string("Cannot load Bikers UI: ") + path);
        }
    };
    options.initializeAudio = [](AudioSystem& audio) {
        audio.LoadSound("BikeChain", "Assets/Sounds/BikeChain.mp3");
        audio.SetVolume("BikeChain", 0.2f);
        audio.SetRuntimeVolume("BikeChain", 0.0f);
        audio.SetPitch("BikeChain", 1.0f);
        audio.PlayLoop("BikeChain");
        audio.LoadSound("Chain", "Assets/Sounds/BikeChain.mp3");
    };
    options.updateAudio = [](AudioSystem& audio, const PlayerState& player,
        const FrameExecution& frame) {
        const float speed = frame.runSimulationSystems
            ? std::clamp(player.ReferenceSpeed() / 40.0f, 0.0f, 1.0f) : 0.0f;
        audio.SetRuntimeVolume("BikeChain", speed);
        audio.SetPitch("BikeChain", 0.75f + speed * 1.25f);
    };
    return options;
}

}

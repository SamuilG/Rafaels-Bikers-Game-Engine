#include "Runtime/UI/GameViewportCanvas.hpp"
#include "Runtime/UserState/GameResolution.hpp"
#include <imgui_internal.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

namespace viewport = engine::editor_viewport;

namespace {
    void Require(bool condition, const std::string& message) {
        if (!condition) {
            std::fprintf(stderr, "FAIL: %s\n", message.c_str());
            std::exit(1);
        }
    }

    void Near(float actual, float expected, const char* message) {
        Require(std::isfinite(actual) && std::abs(actual - expected) <= 0.002f,
            std::string(message) + " actual=" + std::to_string(actual) + " expected=" + std::to_string(expected));
    }

    void CheckCanvas(const viewport::GameCanvasLayout& canvas, ImVec2 expectedSize,
        ImVec2 expectedOffset, glm::uvec2 expectedPixels) {
        Near(canvas.size.x, expectedSize.x, "preview width");
        Near(canvas.size.y, expectedSize.y, "preview height");
        Near(canvas.offset.x, expectedOffset.x, "preview horizontal centering");
        Near(canvas.offset.y, expectedOffset.y, "preview vertical centering");
        Require(canvas.pixels == expectedPixels, "render pixels must match the requested output");
    }

    void TestResolutionValidation() {
        Require(engine::GameResolution{}.IsAutomatic() && engine::GameResolution{}.IsValid(),
            "automatic resolution must be the backward-compatible default");
        for (const auto resolution : engine::kGameResolutions) {
            Require(resolution.IsValid() && !resolution.IsAutomatic(), "every selectable preset must be valid");
        }
        Require(engine::kGameResolutions.front() == engine::GameResolution{1280, 720} &&
            engine::kGameResolutions.back() == engine::GameResolution{3840, 2160},
            "presets must include 720p through 4K");
        Require(engine::GameResolution{640, 360}.IsValid(), "minimum custom size must be supported");
        Require(engine::GameResolution{7680, 4320}.IsValid(), "maximum custom size must be supported");
        for (const engine::GameResolution resolution : {
            engine::GameResolution{0, 720}, {1280, 0}, {-1, -1}, {639, 360}, {640, 359},
            {7681, 4320}, {7680, 4321}, {std::numeric_limits<int>::max(), std::numeric_limits<int>::max()}}) {
            Require(!resolution.IsValid(), "invalid custom sizes must not reach GPU allocation");
        }
        std::puts("PASS resolution defaults, presets and custom size validation");
    }

    void TestAutomaticAndFixedCanvas() {
        CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, {1, 1}, {}),
            {1000, 700}, {0, 0}, {1000, 700});
        CheckCanvas(viewport::ComputeGameCanvas({641.4f, 347.2f}, {1.25f, 1.5f}, {}),
            {641.4f, 347.2f}, {0, 0}, {802, 521});
        CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, {1, 1}, {1920, 1080}),
            {1000, 562.5f}, {0, 68.75f}, {1920, 1080});
        CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, {2, 2}, {1920, 1080}),
            {1000, 562.5f}, {0, 68.75f}, {1920, 1080});
        CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, {1.25f, 1.5f}, {1920, 1080}),
            {1000, 468.75f}, {0, 115.625f}, {1920, 1080});
        // The preview can be smaller than a physical monitor or larger than the
        // selected resolution. Neither case may change the fixed render extent.
        CheckCanvas(viewport::ComputeGameCanvas({480, 300}, {1, 1}, {3840, 2160}),
            {480, 270}, {0, 15}, {3840, 2160});
        CheckCanvas(viewport::ComputeGameCanvas({2400, 1600}, {1, 1}, {1280, 720}),
            {2400, 1350}, {0, 125}, {1280, 720});
        std::puts("PASS automatic sizing, fixed render extent and per-axis framebuffer scaling");
    }

    void TestAspectRatiosAndBadCanvas() {
        CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, {1, 1}, {720, 1280}),
            {393.75f, 700}, {303.125f, 0}, {720, 1280});
        CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, {1, 1}, {3440, 1440}),
            {1000, 418.60465f}, {0, 140.69767f}, {3440, 1440});
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float infinity = std::numeric_limits<float>::infinity();
        for (const ImVec2 available : {ImVec2(0, 500), ImVec2(500, 0), ImVec2(1, 500),
            ImVec2(500, 1), ImVec2(-1, 500), ImVec2(nan, 500), ImVec2(500, infinity)}) {
            CheckCanvas(viewport::ComputeGameCanvas(available, {1, 1}, {1920, 1080}), {}, {}, {});
            CheckCanvas(viewport::ComputeGameCanvas(available, {1, 1}, {}), {}, {}, {});
        }
        for (const ImVec2 scale : {ImVec2(0, 1), ImVec2(1, 0), ImVec2(-1, 1),
            ImVec2(nan, 1), ImVec2(1, infinity)}) {
            CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, scale, {1920, 1080}), {}, {}, {});
        }
        CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, {1, 1}, {0, 1080}), {}, {}, {});
        CheckCanvas(viewport::ComputeGameCanvas({1000, 700}, {1, 1}, {9000, 9000}), {}, {}, {});
        std::puts("PASS portrait/ultrawide letterboxing and invalid/collapsed canvases");
    }

    struct HeadlessCanvas {
        ImGuiContext* context = ImGui::CreateContext();
        engine::GameResolution resolution{1920, 1080};
        ImVec2 windowSize{640, 600};
        ImVec2 origin{};
        ImVec2 itemMin{};
        ImVec2 itemMax{};
        viewport::GameCanvasLayout layout{};
        viewport::CanvasInput input{};
        bool clicked[3]{};

        HeadlessCanvas() {
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            io.DisplaySize = {1280, 900};
            io.DeltaTime = 1.0f / 60.0f;
            unsigned char* pixels;
            int width, height;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            Require(pixels && width > 0 && height > 0, "real ImGui atlas must be available");
            for (int frame = 0; frame < 3; ++frame) Frame();
        }

        ~HeadlessCanvas() { ImGui::DestroyContext(context); }

        void Frame() {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({80, 80}, ImGuiCond_Always);
            ImGui::Begin("Inspector", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
            ImGui::TextUnformatted("Edit");
            ImGui::End();

            ImGui::SetNextWindowPos({100, 100}, ImGuiCond_Always);
            ImGui::SetNextWindowSize(windowSize, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::Begin("Game Resolution", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            const ImVec2 panelOrigin = ImGui::GetCursorScreenPos();
            layout = viewport::ComputeGameCanvas(ImGui::GetContentRegionAvail(), ImGui::GetIO().DisplayFramebufferScale, resolution);
            origin = {panelOrigin.x + layout.offset.x, panelOrigin.y + layout.offset.y};
            ImGui::SetCursorScreenPos(origin);
            input = viewport::DrawGameCanvas((ImTextureID)1, layout.size);
            itemMin = ImGui::GetItemRectMin();
            itemMax = ImGui::GetItemRectMax();
            for (int button = 0; button < 3; ++button) clicked[button] = ImGui::IsItemClicked(button);
            ImGui::End();
            ImGui::PopStyleVar(2);
            ImGui::Render();
        }

        void Move(ImVec2 position) {
            ImGui::GetIO().AddMousePosEvent(position.x, position.y);
            Frame();
            Frame();
        }

        void CheckLetterboxClick(ImVec2 position) {
            Move(position);
            Require(!input.hovered, "letterbox must not report Game canvas hover");
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            Frame();
            Require(!input.hovered && !clicked[0], "letterbox press must not be forwarded as a Game click");
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            Frame();
        }
    };

    void TestLetterboxInputAndResizing() {
        HeadlessCanvas fixture;
        CheckCanvas(fixture.layout, {640, 360}, {0, 120}, {1920, 1080});
        fixture.CheckLetterboxClick({400, 150});
        fixture.CheckLetterboxClick({400, 650});
        ImGui::FocusWindow(ImGui::FindWindowByName("Inspector"));
        fixture.Move({420, 400});
        Require(fixture.input.hovered && !fixture.input.focused, "Game image must be hoverable before focusing it");
        for (const auto button : {ImGuiMouseButton_Left, ImGuiMouseButton_Right, ImGuiMouseButton_Middle}) {
            ImGui::GetIO().AddMouseButtonEvent(button, true);
            fixture.Frame();
            Require(fixture.input.hovered && fixture.input.focused && fixture.clicked[button],
                "first click on the image must focus Game and reach the canvas");
            fixture.Frame();
            Require(fixture.input.hovered && !fixture.clicked[button], "holding a canvas button must not create another press");
            ImGui::GetIO().AddMouseButtonEvent(button, false);
            fixture.Frame();
            Require(fixture.input.hovered && ImGui::IsMouseReleased(button), "canvas button release must remain observable");
        }

        fixture.resolution = {720, 1280};
        fixture.Frame();
        fixture.Frame();
        fixture.CheckLetterboxClick({150, 400});
        fixture.CheckLetterboxClick({690, 400});
        fixture.Move({420, 400});
        Require(fixture.input.hovered, "portrait image must retain its centered hit region");
        Near(fixture.itemMin.x, fixture.origin.x, "hit rectangle left matches fitted image");
        Near(fixture.itemMin.y, fixture.origin.y, "hit rectangle top matches fitted image");
        Near(fixture.itemMax.x - fixture.itemMin.x, fixture.layout.size.x, "hit rectangle width matches fitted image");
        Near(fixture.itemMax.y - fixture.itemMin.y, fixture.layout.size.y, "hit rectangle height matches fitted image");

        fixture.resolution = {3840, 2160};
        fixture.windowSize = {800, 450};
        ImGui::GetIO().DisplayFramebufferScale = {2, 2};
        fixture.Frame();
        fixture.Frame();
        CheckCanvas(fixture.layout, {800, 450}, {0, 0}, {3840, 2160});
        fixture.resolution = {};
        fixture.Frame();
        fixture.Frame();
        CheckCanvas(fixture.layout, {800, 450}, {0, 0}, {1600, 900});
        std::puts("PASS real ImGui image hit regions exclude black bars, preserve first-click focus and update after resolution/DPI changes");
    }
}

int main() {
    TestResolutionValidation();
    TestAutomaticAndFixedCanvas();
    TestAspectRatiosAndBadCanvas();
    TestLetterboxInputAndResizing();
    std::puts("4 game resolution regression groups passed.");
}

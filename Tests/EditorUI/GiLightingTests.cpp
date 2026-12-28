#include "Runtime/UI/EditorTheme.hpp"
#include "Runtime/UI/EngineUi.hpp"
#include "Runtime/UI/SwitchLanguage.hpp"
#include "Runtime/UserState/EditorState.hpp"
#include "Runtime/UserState/RenderSettings.hpp"
#include <imgui_internal.h>
#include <cfloat>
#include <iostream>
#include <stdexcept>

namespace {
using namespace engine;

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Run the production ImGui window without a swapchain. Use the real labels for
// hit testing in each language, including labels changed by the mode switch.
void CheckPanel(Language language) {
    Translator::SetLanguage(language);
    ImGui::CreateContext();
    editor_theme::Apply();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {360, 4096};
    io.DeltaTime = 1.f / 60.f;
    Require(io.Fonts->AddFontFromFileTTF("Assets/Fonts/simhei.ttf", 16.f, nullptr,
        io.Fonts->GetGlyphRangesChineseFull()) != nullptr, "Editor font missing");
    unsigned char* data = nullptr;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&data, &width, &height);
    io.Fonts->SetTexID(ImTextureID(1));

    EditorState editor;
    editor.showRenderSettings = true;
    RenderCapabilities caps;
    caps.rayQueryEnabled = caps.ddgi.active = true;
    RenderSettings r;
    r.giEnabled = r.ddgi.enabled = r.ssgi.enabled = true;
    r.ddgi.intensity = 6.f;
    r.ssgi.intensity = 2.f;
    r.environment.diffuseIntensity = 0.25f;
    const auto authored = r;
    ImGuiWindow* panel = nullptr;
    float rowHeight = 0.f;
    auto frame = [&](const char* label = nullptr) {
        ImGui::NewFrame();
        rowHeight = ImGui::GetTextLineHeightWithSpacing();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        if (label) {
            auto& g = *ImGui::GetCurrentContext();
            g.NavId = panel->GetID(_SL(label));
            g.NavWindow = panel;
            g.NavLayer = ImGuiNavLayer_Main;
            panel->NavRectRel[0] = ImRect(-1, -1, -1, -1);
        }
        EngineUi::DrawRenderSettings(r, RenderOverrides{}, editor, caps, EyeAdaptationStatus{}, false);
        panel = ImGui::FindWindowByName("###RenderSettings");
        Require(panel != nullptr, "Missing Render Settings panel");
        ImGui::Render();
    };
    auto click = [&](float x, float y) {
        io.AddMousePosEvent(x, y);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        frame();
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        frame();
    };
    auto edit = [&](const char* label, int choice = -1, float offset = 10.f) {
        frame(label);
        const auto rect = ImGui::WindowRectRelToAbs(panel, panel->NavRectRel[0]);
        Require(rect.GetHeight() > 0 && panel->InnerRect.Contains(rect.GetCenter()), label);
        click(rect.Min.x + offset, rect.GetCenter().y);
        if (choice < 0) return;
        const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
        Require(!popups.empty() && popups.back().Window, label);
        const auto* menu = popups.back().Window;
        click(menu->DC.CursorStartPos.x + 10, menu->DC.CursorStartPos.y + (choice + .5f) * rowHeight);
    };

    frame();
    frame();
    edit("GI calibration", 1);
    Require(r.giLighting.mode == GiLightingMode::Unified, "Cannot select Unified");
    edit("GI quality", 2);
    Require(r.giLighting.quality == GiQuality::High, "Cannot select High");
    edit("Bounce gain");
    edit("Sky diffuse");
    Require(r.giLighting.intensity < 1 && r.giLighting.skyIntensity < 1, "Gains did not change");
    edit("Multiple diffuse bounces");
    Require(!r.giLighting.multiBounce, "Bounce switch inactive");
    edit("GI debug", 4);
    Require(ResolveGiLighting(r).ddgi.DebugView() == 4, "Missing DDGI gains view");
    caps.ddgi.active = false;
    edit("##GiMethod", 2);
    Require(!r.ddgi.enabled && r.ssgi.method == ScreenSpaceGiMethod::RadianceCascades &&
        ResolveGiLighting(r).ssgi.DebugView() == 4, "RC lost shared calibration");
    edit("##GiMethod", 0);
    edit("##GiMethod", 3);
    caps.ddgi.active = true;
    edit("Reset unified GI");
    GiLightingSettings expected;
    expected.mode = GiLightingMode::Unified;
    Require(r.giLighting == expected, "Reset changed the mode or left overrides");
    edit("GI calibration", 0);
    Require(r.giLighting == authored.giLighting && r.giEnabled == authored.giEnabled &&
        r.ddgi == authored.ddgi && r.ssgi == authored.ssgi &&
        r.environment.diffuseIntensity == authored.environment.diffuseIntensity,
        "Round-trip through Unified changed authored GI settings");

    // Start with Legacy DDGI and its screen fallback disabled. RTGI must
    // inherit neither the old gain nor that backend's fallback switch.
    r.ssgi.enabled = false;
    caps.ddgi.active = false;
    edit("##GiMethod", 4);
    Require(UsesRtgi(r) && !r.ddgi.enabled && !r.ssgi.enabled && UsesScreenSpaceGi(r) &&
        r.giLighting.mode == GiLightingMode::Legacy && ResolveGiLighting(r).ssgi.unifiedLighting,
        "RTGI did not select Unified independently");
    edit("SSGI method", 1);
    edit("Fallback quality", 0);
    Require(r.ssgi.method == ScreenSpaceGiMethod::RayMarch && r.giLighting.quality == GiQuality::Low &&
        ResolveGiLighting(r).ssgi.enabled && !r.ssgi.enabled, "Wrong RTGI fallback");
    edit("Enable SSGI fallback");
    Require(!UsesScreenSpaceGi(r) && !r.rtgi.fallback && !r.ssgi.enabled, "Fallback switches coupled");
    caps.rtgi.active = true;
    caps.rtgi.width = 640;
    caps.rtgi.height = 360;
    caps.rtgi.rayBudget = 640 * 360;
    edit("Half-resolution RTGI");
    edit("Sun shadows at hits");
    edit("Samples per pixel", -1, 106.f);
    edit("GI ray distance");
    edit("Origin bias");
    edit("Radiance limit");
    edit("RTGI history");
    Require(!r.rtgi.halfResolution && !r.rtgi.sunShadows && r.rtgi.samples > 1 &&
        r.rtgi.maxDistance < authored.rtgi.maxDistance && r.rtgi.normalBias < authored.rtgi.normalBias &&
        r.rtgi.radianceClamp < authored.rtgi.radianceClamp && r.rtgi.historyWeight < authored.rtgi.historyWeight,
        "RTGI tracing controls did not update");
    edit("Bounce gain");
    edit("Sky diffuse");
    edit("GI debug", 4);
    Require(r.giLighting.debugView == GiDebugView::Gains && r.giLighting.intensity < 1 &&
        r.giLighting.skyIntensity < 1, "Missing RTGI gain controls");
    edit("Reset RTGI tracing");
    auto reset = RtgiSettings{};
    reset.enabled = true;
    reset.fallback = false;
    Require(r.rtgi == reset && r.giLighting.intensity < 1, "Tracing reset overwrote other settings");
    edit("Reset GI gains");
    Require(r.giLighting.intensity == 1 && r.giLighting.skyIntensity == 1 &&
        r.giLighting.quality == GiQuality::Low && r.giLighting.mode == GiLightingMode::Legacy,
        "Reset gains overwrote calibration or quality");
    edit("Enable GI");
    edit("Enable GI");
    Require(UsesRtgi(r) && !r.ssgi.enabled && !r.rtgi.fallback, "GI toggle enabled an unwanted fallback");
    edit("##GiMethod", 3);
    Require(!r.rtgi.enabled && UsesDdgi(r) && r.ddgi == authored.ddgi && !r.ssgi.enabled &&
        r.giLighting.mode == GiLightingMode::Legacy && ResolveGiLighting(r).ddgi == authored.ddgi,
        "RTGI changed Legacy DDGI settings");
    ImGui::DestroyContext();
}
}

int main() try {
    CheckPanel(engine::Language::English);
    CheckPanel(engine::Language::Chinese);
    std::cout << "PASS English and Chinese GI calibration, RTGI tracing, diagnostics, fallback and reset\n";
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "FAIL " << ex.what() << '\n';
    return 1;
}

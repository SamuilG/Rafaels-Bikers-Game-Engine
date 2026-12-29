#include "Runtime/Renderer/RenderUtilities/ViewMode.hpp"
#include "Runtime/UI/EditorTheme.hpp"
#include "Runtime/UI/EngineUi.hpp"
#include "Runtime/UI/NumericFields.hpp"
#include "Runtime/UI/SwitchLanguage.hpp"
#include "Runtime/UserState/EditorState.hpp"
#include "Runtime/UserState/RenderSettings.hpp"
#include <imgui_internal.h>
#include <cfloat>
#include <iostream>
#include <stdexcept>
#include <string>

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
    numeric_edit::ResetAll();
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
    ImGuiWindow* body = nullptr;
    float rowHeight = 0.f;
    bool inReflections = false;
    auto frame = [&](const char* label = nullptr) {
        ImGui::NewFrame();
        rowHeight = ImGui::GetTextLineHeightWithSpacing();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        if (label) {
            auto& g = *ImGui::GetCurrentContext();
            g.NavId = inReflections ? ImHashStr(_SL(label), 0, body->GetID("ReflectionSettings"))
                                    : body->GetID(_SL(label));
            g.NavWindow = body;
            g.NavLayer = ImGuiNavLayer_Main;
            body->NavRectRel[0] = ImRect(-1, -1, -1, -1);
        }
        EngineUi::DrawRenderSettings(r, RenderOverrides{}, editor, caps, EyeAdaptationStatus{}, true);
        panel = ImGui::FindWindowByName("###RenderSettings");
        Require(panel && panel->DC.ChildWindows.Size == 1, "Expected a single active Render Settings page");
        body = panel->DC.ChildWindows[0];
        ImGui::Render();
        Require(ImGui::GetCurrentContext()->ErrorCountCurrentFrame == 0, "Render Settings ImGui stack mismatch");
    };
    auto activate = [&](ImGuiID id) {
        ImGui::ActivateItemByID(id);
        frame();
        frame();
    };
    auto openPage = [&](const std::string& name) {
        activate(panel->GetID(("###Render" + name).c_str()));
        Require(body->ChildId == panel->GetID(("##Render" + name + "Body").c_str()), name.c_str());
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
        const auto rect = ImGui::WindowRectRelToAbs(body, body->NavRectRel[0]);
        Require(rect.GetHeight() > 0 && body->InnerRect.Contains(rect.GetCenter()), label);
        click(rect.Min.x + offset, rect.GetCenter().y);
        if (choice < 0) return;
        const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
        Require(!popups.empty() && popups.back().Window, label);
        const auto* menu = popups.back().Window;
        click(menu->DC.CursorStartPos.x + 10, menu->DC.CursorStartPos.y + (choice + .5f) * rowHeight);
    };

    frame();
    frame();
    Require(body->ChildId == panel->GetID("##RenderOutputBody"), "Expected Output as the initial page");
    for (const auto* page : {"Geometry", "Lighting", "Post", "Rays", "Output", "Gi"}) openPage(page);
    Translator::SetLanguage(language == Language::English ? Language::Chinese : Language::English);
    frame();
    Require(body->ChildId == panel->GetID("##RenderGiBody"), "Language change switched render page");
    Translator::SetLanguage(language);
    r.path = RenderPath::Forward;
    activate(body->GetID(_SL("Enable GI")));
    Require(r.giEnabled && r.ddgi == authored.ddgi, "Forward modified unavailable GI settings");
    r.path = RenderPath::Deferred;
    frame();
    edit("GI calibration", 1);
    Require(r.giLighting.mode == GiLightingMode::Unified, "Cannot select Unified");
    edit("GI quality", 2);
    Require(r.giLighting.quality == GiQuality::High, "Cannot select High");
    edit("Bounce gain");
    edit("Sky diffuse");
    Require(r.giLighting.intensity < 1 && r.giLighting.skyIntensity < 1, "Gains did not change");
    const float savedGain = r.giLighting.intensity;
    numeric_edit::Checkpoint(numeric_edit::Domain::Scene);
    edit("Bounce gain", -1, 75.f);
    Require(r.giLighting.intensity != savedGain, "Bounce gain did not change after saving");
    openPage("Lighting");
    openPage("Gi");
    const auto gainId = body->GetID(_SL("Bounce gain"));
    activate(ImHashStr("##RestoreSaved", 0, body->GetID(static_cast<int>(gainId))));
    Require(r.giLighting.intensity == savedGain, "Switching pages lost the saved numeric value");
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
    const auto& rt = r.rtgi;
    const auto standalone = r.ddgi;
    const auto fallback = r.ssgi;
    Require(!rt.Guided() && !rt.ddgiCache && !rt.cacheOnly && !ResolveRtgiCache(r).enabled,
        "Classic RTGI enabled guidance or cache by default");
    io.DisplaySize.x = 304;
    edit("DDGI world cache");
    Require(rt.ddgiCache && ResolveRtgiCache(r).enabled && !UsesDdgi(r), "Classic cache unavailable");
    edit("Cache strength", -1, 1.f);
    Require(rt.ddgiCache && rt.cacheStrength == 0.f && !ResolveRtgiCache(r).enabled,
        "Zero strength did not suspend the cache");
    edit("Cache strength", -1, 45.f);
    edit("Probes per frame", -1, 106.f);
    edit("Rays per probe", -1, 75.f);
    edit("Cache feedback");
    const auto cache = ResolveRtgiCache(r);
    Require(cache.enabled && cache.intensity == rt.cacheStrength && rt.cacheStrength < authored.rtgi.cacheStrength &&
        cache.feedback == rt.cacheFeedback && rt.cacheFeedback < authored.rtgi.cacheFeedback,
        "Cache strength or feedback did not update");
    Require(cache.probesPerFrame == rt.cacheProbesPerFrame && rt.cacheProbesPerFrame > authored.rtgi.cacheProbesPerFrame &&
        cache.raysPerProbe == rt.cacheRaysPerProbe && rt.cacheRaysPerProbe > authored.rtgi.cacheRaysPerProbe,
        "Cache budget did not follow the sliders");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Classic cache overflowed narrow dock");
    auto cached = rt;
    edit("DDGI world cache");
    Require(!rt.ddgiCache && !ResolveRtgiCache(r).enabled, "Cache stayed active after disabling");
    edit("DDGI world cache");
    Require(rt == cached && r.ddgi == standalone && r.ssgi == fallback, "Cache toggle lost settings or changed other GI");
    edit("RTGI technique", 1);
    cached.technique = RtgiTechnique::VarianceGuided;
    Require(rt == cached, "Switching to Guided changed cache settings");
    edit("Show cache only");
    Require(rt.Guided() && rt.cacheOnly && ResolveRtgiCache(r).enabled && !UsesDdgi(r), "Guided cache view unavailable");
    edit("Preview EV", -1, 69.f);
    Require(rt.cachePreviewEv > 0 && ResolveRtgiCache(r).intensity == rt.cacheStrength,
        "Preview exposure changed the cache strength or did not respond");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Guided cache overflowed narrow dock");
    edit("Show cache only");
    Require(!rt.cacheOnly, "Cache view stayed active");
    io.DisplaySize.x = 360;
    frame();
    edit("RTGI debug", 6);
    edit("Variance filter");
    edit("Emitter budget", 2);
    edit("Light candidates");
    edit("Motion response");
    edit("Stable pixel rate", 0);
    Require(r.rtgi.stableRate == 1, "Stable pixel rate");
    // The preceding combo's first row overlaps this slider. Click well
    // away from its selection to avoid opening numeric text input.
    edit("Noise threshold", -1, 106.f);
    Require(rt.Guided() && rt.debug == RtgiDebug::Sampling && rt.UnitlessView(), "Guided work view unavailable");
    Require(rt.varianceStrength < 1.f, "Variance filter slider");
    Require(rt.emitterRate == 3 && rt.emitterCandidates < 4, "Emitter budget and candidates");
    Require(rt.poseResponse < .75f, "Motion response slider");
    Require(rt.noiseThreshold > .18f, "Noise threshold");
    Require(r.giLighting.debugView == GiDebugView::Gains, "Guided view changed the shared GI debug view");
    edit("Sample small emitters");
    edit("RTGI character bounce");
    edit("RTGI character occlusion");
    edit("Adaptive RTGI");
    Require(!rt.sampleEmitters && !rt.skinnedBounce && !rt.UsesSkins() && !rt.adaptive,
        "Guided RTGI switches did not update");
    const auto modified = rt;
    edit("RTGI technique", 0);
    Require(!rt.Guided() && !rt.Inspecting() && !rt.UsesSkins(), "Classic path retained guided work");
    edit("RTGI technique", 1);
    Require(rt == modified, "Technique switch overwrote RTGI options");
    edit("Reset RTGI tracing");
    auto reset = RtgiSettings{};
    reset.enabled = true;
    reset.fallback = false;
    reset.technique = RtgiTechnique::VarianceGuided;
    Require(rt == reset && !ResolveRtgiCache(r).enabled && r.giLighting.intensity < 1,
        "Tracing reset left cache overrides or changed GI gains");
    Require(r.ddgi == standalone && r.ssgi == fallback, "Guided cache or tracing reset changed DDGI or SSGI");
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

    caps.rtgi.active = false;
    caps.ddgi.active = true;
    edit("Static emitter sampling", 1);
    Require(r.ddgi.restirDi, "Legacy DDGI cannot select ReSTIR DI");
    edit("GI calibration", 1);
    edit("ReSTIR candidates");
    edit("ReSTIR history");
    edit("ReSTIR radius", -1, 80.f);
    edit("ReSTIR neighbors");
    const auto sampled = ResolveGiLighting(r).ddgi;
    const DdgiSettings defaults{};
    Require(sampled.restirDi && sampled.restirCandidates < defaults.restirCandidates && sampled.restirHistory < defaults.restirHistory &&
        sampled.restirNeighbors < defaults.restirNeighbors && sampled.restirRadius > defaults.restirRadius, "Unified DDGI lost ReSTIR controls");
    edit("Static emitter sampling", 0);
    Require(!ResolveGiLighting(r).ddgi.restirDi && r.ddgi.restirRadius == sampled.restirRadius,
        "Switching back to legacy sampling lost ReSTIR tuning");

    openPage("Lighting");
    r.path = RenderPath::Deferred;
    r.ssrEnabled = caps.reflections.active = true;
    r.reflections = {};
    inReflections = true;
    edit("##Technique", 3);
    auto& reflections = r.reflections;
    Require(reflections.Stabilized() && reflections.hybridSteps == 64, "Cannot select stabilized Hybrid");
    edit("Reflection filters");
    edit("Stable history limit");
    edit("History clip sigma");
    edit("RT motion response");
    edit("SSR transition");
    Require(reflections.HistoryLimit() < 12 && reflections.historySigma < 1.f &&
        reflections.motionResponse < .25f && reflections.screenStability < .25f, "Stabilization controls did not respond");
    const auto tuned = reflections;
    edit("RT temporal filter");
    Require(!reflections.temporal, "Temporal switch failed");
    edit("RT temporal filter");
    edit("Reflection debug", 7);
    Require(reflections.debug == ReflectionDebug::Combined, "Missing combined reflection view");
    edit("##Technique", 2);
    Require(reflections.technique == ReflectionTechnique::Ggx && reflections.HistoryLimit() == 12 &&
        reflections.debug == ReflectionDebug::Off, "Original GGX settings or diagnostics changed");
    edit("##Technique", 3);
    Require(reflections == tuned, "Lost stabilized options across technique switch");
    edit("Reset stabilization");
    auto stabilized = ReflectionSettings{};
    stabilized.technique = ReflectionTechnique::StabilizedGgx;
    Require(reflections == stabilized, "Stabilization reset changed unrelated settings");
    inReflections = caps.reflections.active = false;

    // Check a narrow dock with a scrollbar and the extra scene scanner controls.
    io.DisplaySize = {304, 780};
    editor.showEngineUi = editor.isSceneViewportVisible = true;
    r.path = RenderPath::Deferred;
    r.volumetricLighting.enabled = r.ssaoEnabled = r.ssrEnabled = true;
    for (const auto* page : {"Output", "Lighting", "Post", "Rays", "Gi", "Geometry"}) {
        openPage(page);
        frame();
        frame();
        Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, page);
    }
    r.reflections.mode = ReflectionMode::Ssr;

    const auto toggle = [&](const char* key) { activate(body->GetID(_SL(key))); };
    r.frustumCullingEnabled = false;
    r.gpuInstancingEnabled = r.gpuDrivenEnabled = true;
    toggle("GPU static culling + Hi-Z");
    Require(r.gpuDrivenEnabled, "Disabled GPU culling changed a saved preference");
    toggle("Frustum Culling");
    toggle("GPU static culling + Hi-Z");
    Require(r.frustumCullingEnabled && !r.gpuDrivenEnabled, "GPU culling did not unlock");

    openPage("Post");
    r.bloomEnabled = true;
    editor.renderMode = view_mode::Depth;
    toggle("Enable Bloom");
    Require(r.bloomEnabled, "Depth view enabled post processing edits");
    activate(panel->GetID(_SL("Return to Default shading")));
    Require(editor.renderMode == view_mode::Default, "Cannot exit scene diagnostics");
    r.reflections.mode = ReflectionMode::Hybrid;
    r.reflections.debug = ReflectionDebug::Source;
    caps.reflections.active = true;
    toggle("Enable Bloom");
    Require(r.bloomEnabled, "Active reflection diagnostics enabled bloom edits");
    caps.reflections.active = false;
    toggle("Enable Bloom");
    Require(!r.bloomEnabled, "Inactive RT reflections blocked bloom on fallback");
    editor.rayQueryView = RayQueryView::Distance;
    activate(panel->GetID(_SL("Turn off ray view")));
    Require(editor.rayQueryView == RayQueryView::Off, "Cannot exit ray diagnostics");
    ImGui::DestroyContext();
}
}

int main() try {
    CheckPanel(engine::Language::English);
    CheckPanel(engine::Language::Chinese);
    std::cout << "PASS English and Chinese render pages, narrow dock, GI, RTGI, diagnostics, fallback and reset\n";
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "FAIL " << ex.what() << '\n';
    return 1;
}

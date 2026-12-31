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
    activate(body->GetID(_SL("Independent emitters")));
    Require(!r.independentEmitters, "Forward enabled independent emitters");
    r.path = RenderPath::Deferred;
    caps.rayQueryEnabled = false;
    activate(body->GetID(_SL("Independent emitters")));
    Require(!r.independentEmitters, "Independent emitters enabled without Ray Query");
    caps.rayQueryEnabled = true;
    frame();
    edit("Independent emitters");
    frame("Specular importance");
    Require(r.independentEmitters && r.unifiedDi && r.adaptiveUnifiedDi && r.enhancedEmitterDi && r.stableEmitterDi &&
        body->NavRectRel[0].GetHeight() > 0 && r.ddgi == authored.ddgi, "First activation must use Stable highlights");
    edit("Independent emitters");
    Require(r == authored, "Toggling default independent lighting changed the integrated sampler");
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
    edit("Plane tolerance", -1, 92.f);
    edit("Normal threshold");
    const auto tunedRtgi = r.rtgi;
    Require(tunedRtgi.geometryUpsampling && tunedRtgi.planeTolerance > authored.rtgi.planeTolerance &&
        tunedRtgi.upsampleNormalThreshold < authored.rtgi.upsampleNormalThreshold, "RTGI upsampling controls did not update");
    edit("RTGI upsampling", 0);
    frame("Plane tolerance");
    Require(!r.rtgi.geometryUpsampling && body->NavRectRel[0].GetHeight() <= 0,
        "Legacy RTGI upsampling exposed geometry controls");
    edit("RTGI upsampling", 1);
    Require(r.rtgi == tunedRtgi, "Switching RTGI upsampling lost tuning or changed tracing");
    edit("Half-resolution RTGI");
    frame("RTGI upsampling");
    Require(body->NavRectRel[0].GetHeight() <= 0, "Full-resolution RTGI exposed upsampling");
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
    edit("RTGI technique", 2);
    auto reused = modified;
    reused.technique = RtgiTechnique::RestirGi;
    Require(rt == reused && rt.Restir() && rt.Guided(), "ReSTIR GI lost guided options");
    edit("Show cache only");
    edit("Hybrid multi-bounce");
    Require(rt.Hybrid() && !rt.cacheOnly && rt.ddgiCache, "Hybrid retained the cache preview or lost the cache selection");
    edit("Hybrid multi-bounce");
    Require(rt == reused, "Hybrid did not restore the enabled cache preference");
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
    frame("Hybrid multi-bounce");
    Require(body->NavRectRel[0].GetHeight() <= 0, "Guided RTGI exposed Hybrid");
    edit("RTGI technique", 2);
    io.DisplaySize.x = 304;
    frame();
    edit("Hybrid multi-bounce");
    Require(rt.Hybrid() && !rt.ddgiCache && ResolveRtgiCache(r).enabled, "Hybrid did not automatically enable DDGI");
    frame("Show cache only");
    Require(body->NavRectRel[0].GetHeight() <= 0, "Hybrid exposed the old cache preview");
    edit("Cache strength");
    edit("Bounce 2 budget");
    edit("Bounce 2 history");
    edit("Bounce 2 gain");
    Require(rt.cacheStrength < reset.cacheStrength && rt.secondBounceBudget < 25 && rt.secondBounceHistory < .90f &&
        rt.secondBounceGain < 1.f, "Hybrid controls did not respond");
    edit("RTGI debug", 1);
    edit("Bounce view", 2);
    Require(rt.bounceView == RtgiBounceView::Second && rt.BounceInspecting() && !rt.Inspecting(), "Bounce view did not override RTGI debug");
    caps.rtgi.secondBounceCountValid = true;
    caps.rtgi.secondBounceRays = 12345;
    edit("RTGI debug", 3);
    Require(rt.debug == RtgiDebug::Emission && rt.bounceView == RtgiBounceView::Combined, "RTGI debug retained bounce view");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Hybrid overflowed narrow dock");
    edit("Hybrid multi-bounce");
    Require(!rt.Hybrid() && !rt.ddgiCache && !ResolveRtgiCache(r).enabled, "Hybrid left the automatic cache enabled");
    io.DisplaySize.x = 360;
    frame();
    edit("RTGI technique", 1);
    edit("Reset RTGI tracing");
    Require(rt == reset, "Tracing reset retained hybrid tuning");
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
    edit("##StaticEmitterSampling", 1);
    Require(r.ddgi.restirDi && !r.ddgi.restirV2, "Legacy DDGI cannot select ReSTIR DI v1");
    edit("GI calibration", 1);
    edit("ReSTIR candidates");
    edit("ReSTIR history");
    edit("ReSTIR radius", -1, 80.f);
    edit("ReSTIR neighbors");
    const auto sampled = ResolveGiLighting(r).ddgi;
    const DdgiSettings defaults{};
    Require(sampled.restirDi && sampled.restirCandidates < defaults.restirCandidates && sampled.restirHistory < defaults.restirHistory &&
        sampled.restirNeighbors < defaults.restirNeighbors && sampled.restirRadius > defaults.restirRadius, "Unified DDGI lost ReSTIR controls");
    edit("##StaticEmitterSampling", 0);
    Require(!ResolveGiLighting(r).ddgi.restirDi && !r.ddgi.restirV2 && r.ddgi.restirRadius == sampled.restirRadius,
        "Switching back to legacy sampling lost ReSTIR tuning");

    io.DisplaySize.x = 304;
    if (language == Language::Chinese) {
        for (const auto* label : {"Explicit static emitter sampling", "Auto", "On", "Off", "No eligible static emitters found.",
             "Explicit static emitter sampling is off."})
            Require(std::string(_SL(label)) != label, label);
        for (const auto* label : {"Emitter sampling method", "Adaptive candidates", "Min candidates", "Energy correction", "Motion recovery"})
            Require(std::string(_SL(label)) != label, label);
    }
    edit("##StaticEmitterPolicy", 1);
    Require(r.ddgi.emitterPolicy == DdgiEmitterPolicy::On && !r.ddgi.restirDi &&
        ResolveGiLighting(r).ddgi.UsesExplicitEmitters(false), "Cannot force legacy sampling in small scenes");
    edit("##StaticEmitterPolicy", 0);
    Require(r.ddgi.emitterPolicy == DdgiEmitterPolicy::Auto && !r.ddgi.UsesExplicitEmitters(false),
        "Auto did not restore legacy sampling rules");
    edit("##StaticEmitterSampling", 2);
    Require(r.ddgi.restirDi && r.ddgi.restirV2 && r.ddgi.restirAdaptive &&
        r.ddgi.restirCandidates == sampled.restirCandidates && r.ddgi.restirHistory == sampled.restirHistory &&
        r.ddgi.restirNeighbors == sampled.restirNeighbors && r.ddgi.restirRadius == sampled.restirRadius,
        "DI 2 did not retain the shared ReSTIR controls");
    edit("Min candidates", -1, 70.f);
    edit("ReSTIR candidates", -1, 1.f);
    edit("Energy correction", -1, 40.f);
    edit("Motion recovery");
    const auto adaptive = ResolveGiLighting(r).ddgi;
    Require(adaptive.restirDi && adaptive.restirV2 && adaptive.restirAdaptive && adaptive.restirCandidates == 1 &&
        adaptive.restirMinCandidates > defaults.restirMinCandidates && adaptive.restirCorrection < 1.f &&
        adaptive.restirRecovery < adaptive.restirCorrection, "Unified DI 2 sliders did not respond independently");
    edit("Adaptive candidates");
    Require(!ResolveGiLighting(r).ddgi.restirAdaptive && r.ddgi.restirMinCandidates == adaptive.restirMinCandidates,
        "Disabling adaptive sampling lost the saved minimum");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "DI 2 overflowed narrow dock");
    const auto tunedDi = r.ddgi;
    caps.ddgi.largeScene = true;
    edit("##StaticEmitterPolicy", 2);
    auto disabledDi = tunedDi;
    disabledDi.emitterPolicy = DdgiEmitterPolicy::Off;
    Require(r.ddgi == disabledDi && !ResolveGiLighting(r).ddgi.UsesExplicitEmitters(true), "Off lost DI 2 tuning");
    for (const auto* label : {"##StaticEmitterSampling", "ReSTIR candidates", "Adaptive candidates"}) {
        frame(label);
        Require(body->NavRectRel[0].GetHeight() <= 0, "Off left emitter controls visible");
    }
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Emitter policy overflowed narrow dock");
    if (language == Language::Chinese) {
        for (const auto* label : {"Direct emitter lighting", "Independent emitters", "Emitter intensity", "Emitter lighting only",
             "Unified ReSTIR DI", "Local light share", "Unified lighting only", "Unified DI active", "Unified DI inactive",
             "Adaptive unified DI (12.3)", "DI importance", "DI stability", "Visibility budget",
             "Enhanced emitters (12.4)", "Emitter range", "Emitter direction", "Emitter specular", "Emitter roughness", "Area calibration",
             "Stable highlights (12.5)", "Specular importance", "Specular history", "Highlight response",
             "Local RT visibility (12.6)", "Local RT distance", "Local RT budget", "Local occlusion only",
             "Local shadow mode", "Per-pixel hard shadows (12.6)", "Adaptive hard shadows (12.7)", "Soft shadows (12.8)",
             "Adaptive penumbra (12.9)", "Angle cutoff (deg)", "Refine penumbra",
             "Lights below this angular radius use fewer initial samples. Raise it to save work. Zero keeps all initial samples.",
             "Use up to 8 samples for partial shadows. Turning this off limits sampling to 4.",
             "Visibility reuse", "Local light radius (m)",
             "Higher values allow wider reuse of visibility results. Zero tests every pixel.",
             "All local lights share this radius. Larger lights widen the penumbra. Zero restores adaptive hard shadows.",
             "Red means occluded, green means visible. Mixed colors indicate a penumbra or multiple lights.",
             "For shadow-casting point lights and spotlights, specular and diffuse lighting share the same ray-traced visibility.",
             "Maximum distance from the camera to the receiving surface.",
             "Maximum number of shadow-casting local lights. Selected lights beyond this budget keep the previous visibility method.",
             "Favor static emitters that are likely to produce a specular highlight.",
             "Maximum history in frames for static emitter highlights.",
             "Higher values discard history faster during motion or brightness changes.",
             "Scales the influence radius of static emitters only.",
             "Weights static emission by the geometric normal direction.",
             "Scales GGX highlights from static emitters. Zero disables them.",
             "Minimum roughness for static emitter highlights.",
             "Static emitter energy: 0 uses twice the geometric area as before, 1 uses the actual area.",
             "Fraction of local light samples drawn by importance.", "Strength of history stabilization for direct lighting.",
             "Maximum fresh sample visibility tests per receiver per frame, excluding the final reuse test.",
             "Active point lights: %u, spotlights: %u", "Unified ReSTIR DI samples point lights, spotlights and static emitters together.",
             "Fraction of candidates drawn from point lights and spotlights. The rest come from static emitters.",
             "Scales static emitters only. Point lights and spotlights keep their intensity.",
             "Emitter lighting active", "Emitter lighting inactive", "Requires Deferred Default view and Ray Query.",
             "Only explicit sampling handles indexed emitters. RTGI guidance settings are preserved."})
            Require(std::string(_SL(label)) != label, label);
    }
    edit("Enable GI");
    const auto previousRt = r.rtgi;
    r.rtgi.sampleEmitters = true;
    const auto guidance = r.rtgi;
    edit("Independent emitters");
    Require(!r.giEnabled && r.independentEmitters && r.ddgi == disabledDi, "Independent emitters changed disabled GI");
    caps.emitters.active = caps.emitters.restirActive = caps.emitters.restirHistoryValid = true;
    caps.emitters.emitterCount = 42;
    caps.emitters.restirBytes = 32u << 20;
    edit("Emitter intensity");
    edit("Unified lighting only");
    edit("##StaticEmitterSampling", 1);
    Require(r.emitterIntensity >= 0.f && r.emitterIntensity < 1.f && r.emitterOnly &&
        r.ddgi.restirDi && !r.ddgi.restirV2, "GI-off emitter controls did not respond");
    edit("##StaticEmitterSampling", 2);
    edit("Adaptive candidates");
    Require(r.ddgi.restirAdaptive && r.ddgi.restirV2 && !r.giEnabled, "GI-off DI 2 did not edit raw settings");
    edit("Adaptive candidates");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Independent DI 2 overflowed narrow dock");
    const float intensity = r.emitterIntensity;
    edit("##StaticEmitterSampling", 0);
    edit("##StaticEmitterSampling", 3);
    Require(r.unifiedDi && r.ddgi == disabledDi && r.localLightShare == 0.5f, "Unified DI did not select DI 2");
    caps.emitters.unifiedActive = true;
    caps.emitters.pointCount = 12;
    caps.emitters.spotCount = 3;
    edit("Local light share");
    edit("Unified lighting only");
    Require(!r.emitterOnly && r.localLightShare >= 0.1f && r.localLightShare < 0.5f && r.emitterIntensity == intensity,
        "Unified light controls did not respond independently");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Unified DI overflowed narrow dock");
    const float share = r.localLightShare;
    edit("##StaticEmitterSampling", 0);
    edit("##StaticEmitterSampling", 4);
    Require(r.unifiedDi && r.adaptiveUnifiedDi && r.ddgi == disabledDi && r.ddgi.restirDi && r.ddgi.restirV2,
        "Adaptive unified DI did not enable DI 2");
    edit("DI importance");
    edit("DI stability");
    edit("Visibility budget");
    Require(r.diImportance >= 0.f && r.diImportance < 0.85f && r.diStability >= 0.f && r.diStability < 0.8f &&
        r.diVisibilityBudget == 1 && r.localLightShare == share && r.ddgi == disabledDi,
        "Adaptive unified DI controls did not respond independently");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Adaptive unified DI overflowed narrow dock");
    edit("##StaticEmitterSampling", 0);
    edit("##StaticEmitterSampling", 5);
    Require(r.independentEmitters && r.unifiedDi && r.adaptiveUnifiedDi && r.enhancedEmitterDi &&
        r.ddgi.restirDi && r.ddgi.restirV2 && r.ddgi == disabledDi, "Enhanced emitters did not enable adaptive unified DI");
    for (const auto* label : {"Local light share", "DI importance", "DI stability", "Visibility budget"}) {
        frame(label);
        Require(body->NavRectRel[0].GetHeight() > 0, label);
    }
    const char* enhancedLabels[]{"Emitter range", "Emitter direction", "Emitter specular", "Emitter roughness", "Area calibration"};
    // Edit from the bottom so the first click is clear of the last combo item.
    for (auto i = std::size(enhancedLabels); i > 0; --i) edit(enhancedLabels[i-1]);
    std::cout << "Enhanced slider values " << r.emitterRange << ' ' << r.emitterDirection << ' '
              << r.emitterSpecular << ' ' << r.emitterRoughness << ' ' << r.emitterCalibration << std::endl;
    Require(r.emitterRange >= 0.5f && r.emitterRange < 1.35f, "Emitter range slider");
    Require(r.emitterDirection >= 0.f && r.emitterDirection < 0.65f, "Emitter direction slider");
    Require(r.emitterSpecular >= 0.f && r.emitterSpecular < 0.7f, "Emitter specular slider");
    Require(r.emitterRoughness >= 0.06f && r.emitterRoughness < 0.18f, "Emitter roughness slider");
    Require(r.emitterCalibration >= 0.f && r.emitterCalibration < 0.5f, "Area calibration slider");
    Require(r.localLightShare == share && r.ddgi == disabledDi, "Enhanced sliders changed unrelated settings");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Enhanced emitters overflowed narrow dock");
    const char* stableLabels[]{"Specular importance", "Specular history", "Highlight response"};
    auto requireLocalHidden = [&] {
        Require(!r.localVisibilityOnly, "Hidden local visibility debug view stayed active");
        for (const auto* label : {"##LocalShadowMode", "Visibility reuse", "Local light radius (m)",
                                  "Angle cutoff (deg)", "Refine penumbra",
                                  "Local RT distance", "Local RT budget", "Local occlusion only"}) {
            frame(label);
            Require(body->NavRectRel[0].GetHeight() <= 0, label);
        }
    };
    auto requireStableHidden = [&] {
        Require(!r.independentEmitters || !r.stableEmitterDi, "Older method retained stable highlights");
        frame("Local RT visibility (12.6)");
        Require(body->NavRectRel[0].GetHeight() <= 0, "Older method exposed local RT visibility");
        requireLocalHidden();
        for (const auto* label : stableLabels) {
            frame(label);
            Require(body->NavRectRel[0].GetHeight() <= 0, "Older method exposed stable highlight controls");
        }
    };
    requireStableHidden();
    auto backToEnhanced = r;
    edit("##StaticEmitterSampling", 6);
    Require(!r.giEnabled && r.independentEmitters && r.unifiedDi && r.adaptiveUnifiedDi && r.enhancedEmitterDi &&
        r.stableEmitterDi && r.ddgi.restirDi && r.ddgi.restirV2, "Stable highlights lost independent DI prerequisites");
    for (const auto* label : enhancedLabels) {
        frame(label);
        Require(body->NavRectRel[0].GetHeight() > 0, label);
    }
    for (auto i = std::size(stableLabels); i > 0; --i) edit(stableLabels[i-1]);
    Require(r.emitterSpecularImportance >= 0.f && r.emitterSpecularImportance < .8f, "Specular importance slider");
    Require(r.emitterSpecularHistory >= 1 && r.emitterSpecularHistory < 32, "Specular history slider");
    Require(r.emitterSpecularResponse >= 0.f && r.emitterSpecularResponse < .8f, "Highlight response slider");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Stable highlights overflowed narrow dock");
    Require(r.localSpecularVisibility && r.localVisibilityDistance == 32.f && r.localVisibilityBudget == 2,
        "Unexpected local RT visibility defaults");
    Require(r.localVisibilityMode == 3 && r.localVisibilityReuse == .85f && r.localLightRadius == .08f,
        "Local shadows must default to adaptive penumbra");
    Require(r.localPenumbraAngle == .6f && r.localPenumbraRefine, "Unexpected adaptive penumbra defaults");
    edit("Local RT visibility (12.6)");
    requireLocalHidden();
    edit("Local RT visibility (12.6)");
    edit("Local RT distance");
    edit("Local RT budget");
    Require(r.localSpecularVisibility && r.localVisibilityDistance >= 1.f && r.localVisibilityDistance < 32.f &&
        r.localVisibilityBudget == 1 && r.ddgi == disabledDi, "Local RT visibility controls did not respond independently");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Local RT visibility overflowed narrow dock");
    auto checkShadowMode = [&](int mode) {
        Require(r.localVisibilityMode == mode, "Local shadow mode did not switch");
        frame("Visibility reuse");
        Require((body->NavRectRel[0].GetHeight() > 0) == (mode >= 1), "Wrong visibility reuse controls");
        frame("Local light radius (m)");
        Require((body->NavRectRel[0].GetHeight() > 0) == (mode >= 2), "Wrong local light radius controls");
        for (const auto* label : {"Angle cutoff (deg)", "Refine penumbra"}) {
            frame(label);
            Require((body->NavRectRel[0].GetHeight() > 0) == (mode == 3), label);
        }
        for (const auto* label : {"Local RT distance", "Local RT budget", "Local occlusion only"}) {
            frame(label);
            Require(body->NavRectRel[0].GetHeight() > 0, label);
        }
        Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Local shadow mode overflowed narrow dock");
    };
    checkShadowMode(3);
    edit("##LocalShadowMode", 0);
    checkShadowMode(0);
    edit("##LocalShadowMode", 1);
    checkShadowMode(1);
    edit("Visibility reuse", -1, 2.f);
    Require(r.localVisibilityReuse == 0.f, "Cannot disable visibility reuse");
    edit("##LocalShadowMode", 2);
    checkShadowMode(2);
    Require(r.localVisibilityReuse == 0.f, "Soft shadows reset adaptive reuse");
    edit("Local light radius (m)", -1, 2.f);
    Require(r.localLightRadius == 0.f, "Cannot disable the penumbra");
    edit("Visibility reuse", -1, 30.f);
    edit("Local light radius (m)", -1, 25.f);
    Require(r.localVisibilityReuse > 0.f && r.localVisibilityReuse < 1.f &&
        r.localLightRadius > .08f && r.localLightRadius <= 1.f, "Soft shadow controls did not respond");
    const auto softTuning = r;
    edit("##LocalShadowMode", 3);
    checkShadowMode(3);
    edit("Angle cutoff (deg)", -1, 2.f);
    Require(r.localPenumbraAngle == 0.f, "Cannot disable the adaptive sampling threshold");
    edit("Angle cutoff (deg)", -1, 30.f);
    edit("Refine penumbra");
    Require(r.localPenumbraAngle > 0.f && r.localPenumbraAngle <= 3.f && !r.localPenumbraRefine,
        "Adaptive penumbra controls did not respond");
    Require(r.localVisibilityReuse == softTuning.localVisibilityReuse && r.localLightRadius == softTuning.localLightRadius &&
        r.ddgi == disabledDi, "Adaptive penumbra changed shared settings");
    const auto localTuning = r;
    edit("##LocalShadowMode", 0);
    checkShadowMode(0);
    edit("##LocalShadowMode", 2);
    checkShadowMode(2);
    edit("##LocalShadowMode", 3);
    Require(r == localTuning, "Switching local shadow modes lost tuning");
    edit("Unified lighting only");
    edit("Local occlusion only");
    Require(r.localVisibilityOnly && !r.emitterOnly, "Local occlusion did not replace unified lighting debug");
    Require(body->ContentSize.x <= body->InnerRect.GetWidth() + 1.f, "Local occlusion legend overflowed narrow dock");
    edit("Unified lighting only");
    Require(!r.localVisibilityOnly && r.emitterOnly, "Unified lighting did not replace local occlusion debug");
    edit("Local occlusion only");
    edit("Local RT visibility (12.6)");
    requireLocalHidden();
    edit("Local RT visibility (12.6)");
    Require(r == localTuning, "Toggling local RT visibility lost tuning");
    edit("Local occlusion only");
    backToEnhanced.localSpecularVisibility = r.localSpecularVisibility;
    backToEnhanced.localVisibilityDistance = r.localVisibilityDistance;
    backToEnhanced.localVisibilityBudget = r.localVisibilityBudget;
    backToEnhanced.localVisibilityMode = r.localVisibilityMode;
    backToEnhanced.localVisibilityReuse = r.localVisibilityReuse;
    backToEnhanced.localLightRadius = r.localLightRadius;
    backToEnhanced.localPenumbraAngle = r.localPenumbraAngle;
    backToEnhanced.localPenumbraRefine = r.localPenumbraRefine;
    backToEnhanced.emitterSpecularImportance = r.emitterSpecularImportance;
    backToEnhanced.emitterSpecularHistory = r.emitterSpecularHistory;
    backToEnhanced.emitterSpecularResponse = r.emitterSpecularResponse;
    edit("##StaticEmitterSampling", 5);
    Require(r == backToEnhanced, "Returning to 12.4 changed lighting settings or lost tuning");
    requireStableHidden();
    auto backToAdaptive = r;
    backToAdaptive.enhancedEmitterDi = false;
    edit("##StaticEmitterSampling", 4);
    Require(r == backToAdaptive, "Returning to 12.3 changed emitter tuning");
    for (const auto* label : enhancedLabels) {
        frame(label);
        Require(body->NavRectRel[0].GetHeight() <= 0, "12.3 exposed enhanced emitter controls");
    }
    edit("##StaticEmitterSampling", 3);
    Require(r.unifiedDi && !r.adaptiveUnifiedDi && r.ddgi == disabledDi && r.diVisibilityBudget == 1,
        "Switching to 12.2 lost tuning or retained adaptive DI");
    for (const auto* label : {"DI importance", "DI stability", "Visibility budget"}) {
        frame(label);
        Require(body->NavRectRel[0].GetHeight() <= 0, "12.2 exposed adaptive DI controls");
    }
    edit("Unified lighting only");
    caps.emitters.unifiedActive = false;
    for (int method : {0, 1, 2}) {
        if (!r.unifiedDi) edit("##StaticEmitterSampling", 3);
        edit("##StaticEmitterSampling", method);
        Require(!r.unifiedDi && !r.adaptiveUnifiedDi && r.ddgi.restirDi == (method != 0) && r.ddgi.restirV2 == (method == 2),
            "Old sampling method retained unified DI");
        edit("##StaticEmitterSampling", 4);
        edit("##StaticEmitterSampling", method);
        Require(!r.unifiedDi && !r.adaptiveUnifiedDi && r.ddgi.restirDi == (method != 0) && r.ddgi.restirV2 == (method == 2),
            "Old sampling method retained adaptive unified DI");
        edit("##StaticEmitterSampling", 5);
        edit("##StaticEmitterSampling", method);
        Require(!r.unifiedDi && !r.adaptiveUnifiedDi && !r.enhancedEmitterDi &&
            r.ddgi.restirDi == (method != 0) && r.ddgi.restirV2 == (method == 2), "Old method retained enhanced emitters");
        edit("##StaticEmitterSampling", 6);
        edit("##StaticEmitterSampling", method);
        Require(!r.unifiedDi && !r.adaptiveUnifiedDi && !r.enhancedEmitterDi &&
            r.ddgi.restirDi == (method != 0) && r.ddgi.restirV2 == (method == 2), "Old method retained stable DI");
        requireStableHidden();
        frame("Local light share");
        Require(body->NavRectRel[0].GetHeight() <= 0, "Old sampling method exposed local light share");
    }
    edit("Enable GI");
    frame("##StaticEmitterPolicy");
    Require(body->NavRectRel[0].GetHeight() <= 0, "Independent mode exposed DDGI policy");
    edit("Independent emitters");
    Require(!r.independentEmitters && !r.emitterOnly && r.ddgi == disabledDi && r.rtgi == guidance,
        "Leaving independent mode lost policy, sampling or RTGI guidance");
    r.rtgi = previousRt;
    frame("##StaticEmitterSampling");
    Require(body->NavRectRel[0].GetHeight() <= 0, "DDGI Off did not hide sampling again");
    edit("##StaticEmitterPolicy", 0);
    Require(r.ddgi == tunedDi, "Auto did not restore DI 2 tuning");
    edit("Independent emitters");
    edit("##StaticEmitterSampling", 5);
    edit("Independent emitters");
    edit("Independent emitters");
    Require(r.enhancedEmitterDi && !r.stableEmitterDi, "Toggling lost the explicit 12.4 choice");
    edit("##StaticEmitterSampling", 6);
    Require(r.stableEmitterDi && r.emitterSpecularImportance == backToEnhanced.emitterSpecularImportance &&
        r.emitterSpecularHistory == backToEnhanced.emitterSpecularHistory &&
        r.emitterSpecularResponse == backToEnhanced.emitterSpecularResponse, "Stable highlight tuning lost with GI on");
    Require(r.localSpecularVisibility && r.localVisibilityDistance == localTuning.localVisibilityDistance &&
        r.localVisibilityBudget == localTuning.localVisibilityBudget, "Returning to stable highlights lost local visibility tuning");
    Require(r.localVisibilityMode == 3 && r.localVisibilityReuse == localTuning.localVisibilityReuse &&
        r.localLightRadius == localTuning.localLightRadius && r.localPenumbraAngle == localTuning.localPenumbraAngle &&
        r.localPenumbraRefine == localTuning.localPenumbraRefine, "Returning to stable highlights lost penumbra tuning");
    edit("Local occlusion only");
    Require(r.localVisibilityOnly, "Local occlusion debug unavailable with GI on");
    edit("Independent emitters");
    Require(!r.independentEmitters && r.stableEmitterDi && r.ddgi == tunedDi, "Disabling direct lighting lost the selection");
    requireStableHidden();
    for (const auto* label : enhancedLabels) {
        frame(label);
        Require(body->NavRectRel[0].GetHeight() <= 0, "Integrated DDGI exposed enhanced emitter controls");
    }
    caps.ddgi.largeScene = false;
    edit("##StaticEmitterSampling", 1);
    Require(r.ddgi.restirDi && !r.ddgi.restirV2, "DI 2 did not switch back to v1");
    edit("##StaticEmitterSampling", 2);
    Require(r.ddgi == tunedDi, "Switching to v1 lost DI 2 tuning");
    edit("##StaticEmitterSampling", 0);
    Require(!r.ddgi.restirDi && !r.ddgi.restirV2, "Legacy sampling left DI 2 enabled");
    edit("GI calibration", 0);
    edit("##StaticEmitterSampling", 2);
    Require(ResolveGiLighting(r).ddgi == tunedDi, "Legacy calibration lost DI 2 tuning");
    edit("GI calibration", 1);
    io.DisplaySize.x = 360;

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
    r.giEnabled = r.rtgi.enabled = r.rtgi.hybridBounce = caps.rtgi.active = true;
    r.rtgi.technique = RtgiTechnique::RestirGi;
    r.rtgi.bounceView = RtgiBounceView::Budget;
    toggle("Enable Bloom");
    Require(!r.bloomEnabled, "Hybrid budget diagnostics enabled bloom edits");
    r.rtgi.bounceView = RtgiBounceView::Combined;
    toggle("Enable Bloom");
    Require(r.bloomEnabled, "Combined GI output blocked bloom edits");
    editor.rayQueryView = RayQueryView::Distance;
    activate(panel->GetID(_SL("Turn off ray view")));
    Require(editor.rayQueryView == RayQueryView::Off, "Cannot exit ray diagnostics");

    // The same panel also runs in hosts without an export-capable renderer.
    r.path = RenderPath::PathTracing;
    r.pathTracing = {2, 3, 64, 2, 7};
    caps.pathTracing.active = true;
    caps.pathTracing.samples = 32;
    caps.pathTracing.width = 1280;
    caps.pathTracing.height = 800;
    frame();
    activate(panel->GetID(_SL("Scene Match (4 bounces, 1024 SPP)")));
    Require(r.pathTracing == PathTracingSettings{4, 3, 1024, 0, 7, PathTracingMode::SceneMatch},
        "Scene match preset failed to select scene lighting or changed the sample batch");
    r.pathTracing = {2, 3, 64, 2, 7, PathTracingMode::SceneMatch};
    activate(panel->GetID(_SL("Reference (4 bounces, 1024 SPP)")));
    Require(r.pathTracing == PathTracingSettings{4, 3, 1024, 0, 7},
        "Reference preset changed batch size or failed to restore the final view");
    activate(panel->GetID(_SL("Reset accumulation")));
    Require(r.pathTracing.resetSequence == 8, "PT manual reset did not reach the renderer");
    caps.pathTracing.samples = 1024;
    activate(panel->GetID(_SL("Save EXR")));
    Require(!caps.pathTracing.exportPending, "Export enabled without a renderer");
    ImGui::DestroyContext();
}
}

int main() try {
    CheckPanel(engine::Language::English);
    CheckPanel(engine::Language::Chinese);
    std::cout << "PASS English and Chinese render pages, narrow dock, GI, ReSTIR DI v1/v2, RTGI, diagnostics, fallback and reset\n";
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "FAIL " << ex.what() << '\n';
    return 1;
}

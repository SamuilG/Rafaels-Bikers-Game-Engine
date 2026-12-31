#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>
#include <array>
#include <string>
#include "FramePerformance.hpp"
#include "ModelResourceStatistics.hpp"
#include "RayQuerySettings.hpp"
#include "ReflectionSettings.hpp"
#include "DdgiSettings.hpp"
#include "SceneScannerSettings.hpp"
#include "ShadowMapResolution.hpp"
#include "ContactShadowSettings.hpp"
#include "AtmosphereSettings.hpp"

namespace engine {
enum class RenderPath : uint32_t { Forward, Deferred, PathTracing = 2 };
enum class PathTracingMode : uint32_t { Reference, SceneMatch };
struct PathTracingSettings {
    static constexpr int kMaxBounces = 8, kMaxSamplesPerFrame = 4, kMaxTargetSamples = 4096;
    int maxBounces = 4; // Continuations after the first visible surface.
    int samplesPerFrame = 1;
    int targetSamples = 256;
    // Viewport only: final, direct, indirect diffuse, indirect specular, emission and background.
    int debugView = 0;
    uint32_t resetSequence = 0; // Transient accumulation reset request.
    PathTracingMode mode = PathTracingMode::Reference;
    bool operator==(const PathTracingSettings&) const = default;
};
struct PathTracingStatus {
    bool active = false;
    uint32_t samples = 0;
    std::string message;
    // Runtime-only reference capture state. Never serialized with the scene.
    uint32_t width = 0, height = 0;
    bool exportPending = false;
    std::string exportMessage, exportPath;
};
enum class AmbientOcclusionMode : uint32_t { Ssao, Gtao };
enum class SuperResolution : uint32_t { Off, DlssQuality, Dlaa };
constexpr const char* SuperResolutionLabel(SuperResolution mode) {
    switch (mode) {
    case SuperResolution::DlssQuality: return "DLSS Quality";
    case SuperResolution::Dlaa: return "DLAA";
    default: return "Off";
    }
}
// Camera-visible effects shared by image skies and the physical atmosphere.
struct SunSettings {
    static constexpr float kMinDiameter = 0.1f, kMaxDiameter = 5.f;
    static constexpr float kMaxDisk = 10.f, kMaxHalo = 5.f, kMaxFlare = 5.f;
    static constexpr float kMaxGhost = 3.f, kMaxStreak = 3.f;
    bool diskEnabled = true;
    float diameterDegrees = 0.53f; // Full angular diameter.
    float diskIntensity = 1.f;
    float haloIntensity = 1.f;
    bool lensFlareEnabled = true;
    float flareIntensity = 0.65f;
    float ghostIntensity = 1.f;
    float streakIntensity = 1.f;
    bool operator==(const SunSettings&) const = default;
};
struct EnvironmentLightingSettings {
    static constexpr float kMinBackgroundEv = -8.0f;
    static constexpr float kMaxBackgroundEv = 8.0f;
    float intensity = 1.0f;
    float diffuseIntensity = 0.42f;
    float specularIntensity = 0.12f;
    std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
    float saturation = 1.0f;
    float rotationDegrees = 0.0f;
    bool ignoreSceneOverride = false;
    float backgroundEv = 0.0f; // Visible sky only. Does not scale IBL or probe lighting.
    std::string skyboxAsset; // UTF-8 relative to Assets. Empty uses the scene filename convention.
    AtmosphereSettings atmosphere;
    SunSettings sun;
    bool operator==(const EnvironmentLightingSettings&) const = default;
};
struct ToneMappingSettings {
    bool acesEnabled = true;
    std::array<float, 5> acesCurve{2.51f, 0.03f, 2.43f, 0.59f, 0.14f};
    bool operator==(const ToneMappingSettings&) const = default;
};
struct EyeAdaptationSettings {
    bool enabled = false;
    float minEv = -4.0f;
    float maxEv = 4.0f;
    float speedUp = 3.0f;
    float speedDown = 1.5f;
    float compensation = 0.0f;
    float lowPercent = 10.0f;
    float highPercent = 90.0f;
    bool operator==(const EyeAdaptationSettings&) const = default;
};
struct BloomSettings {
    float threshold = 0.37f; // Scene-linear HDR peak.
    float softKnee = 0.84f; // Fraction of the threshold.
    float spread = 0.87f;
    float clamp = 5.0f; // Maximum HDR peak entering the blur.
    bool operator==(const BloomSettings&) const = default;
};
struct SsaoSettings {
    static constexpr float kMinPower = 1.0f;
    static constexpr float kMaxPower = 12.0f;

    float radius = 1.5f;
    float strength = 1.0f;
    float bias = 0.05f;
    float power = 7.0f;
    bool operator==(const SsaoSettings&) const = default;
};
struct GtaoSettings {
    static constexpr float kMaxThickness = 0.95f;
    static constexpr float kMinRadiusPixels = 8.0f;
    static constexpr float kMaxRadiusPixels = 256.0f;

    float radius = 1.5f;
    float strength = 1.0f;
    float bias = 0.015f;
    float thickness = 0.35f;
    float maxRadiusPixels = 96.0f;
    bool operator==(const GtaoSettings&) const = default;
};
enum class ScreenSpaceGiMethod : uint32_t { VisibilitySlices, RayMarch, RadianceCascades };
enum class SsgiSkyMode : uint32_t { LegacyIbl, Ssgi };

enum class GiLightingMode : uint32_t { Legacy, Unified };
enum class GiQuality : uint32_t { Low, Balanced, High };
enum class RtgiTechnique : uint32_t { Classic, VarianceGuided, RestirGi };
enum class RtgiDebug : uint32_t { Off, Sun, LocalLights, Emission, Variance, History, Sampling, Characters };
enum class RtgiBounceView : uint32_t { Combined, First, Second, Cache, Traced, Budget, Confidence, History };

// Trace one diffuse segment, optionally continuing at the hit via probes.
// Sampling density and temporal reuse are independent
// of the unified quality preset used by the optional screen-space fallback.
struct RtgiSettings {
    static constexpr float kMinPlaneTolerance = .0005f, kMaxPlaneTolerance = .01f;
    static constexpr float kMinUpsampleNormal = .25f, kMaxUpsampleNormal = .95f;
    static constexpr int kMaxSamples = 4;
    static constexpr float kMinDistance = 1.f, kMaxDistance = 500.f;
    static constexpr float kMinBias = .001f, kMaxBias = .2f;
    static constexpr float kMinClamp = .1f, kMaxClamp = 50.f;
    static constexpr float kMaxHistoryWeight = .98f;
    bool enabled = false, fallback = true, halfResolution = true, sunShadows = true;
    int samples = 1;
    float maxDistance = 80.f, normalBias = .025f, radianceClamp = 8.f, historyWeight = .94f;
    // Full-resolution composition only. These do not change the trace or its history.
    bool geometryUpsampling = true;
    float planeTolerance = .0025f, upsampleNormalThreshold = .65f;
    // Existing scenes keep their trace, filter and memory footprint. The
    // guided preset can be toggled without rewriting any of these controls.
    RtgiTechnique technique = RtgiTechnique::Classic;
    float varianceStrength = 1.f;
    bool sampleEmitters = true;
    int emitterCandidates = 4, emitterRate = 2; // 1..4 quarters of the trace grid
    bool skinnedOcclusion = true, skinnedBounce = true;
    float poseResponse = .75f;
    bool adaptive = true;
    int stableRate = 2; // 1..4 updates per four frames on converged surfaces
    float noiseThreshold = .18f;
    // Independent of the saved standalone DDGI volume and quality preset.
    static constexpr int kMaxCacheBudget = 512;
    bool ddgiCache = false;
    float cacheStrength = .65f;
    int cacheProbesPerFrame = 96, cacheRaysPerProbe = 32;
    float cacheFeedback = .50f;
    bool hybridBounce = false; // Opt in without changing the standalone cache selection.
    int secondBounceBudget = 25; // Percentage of trace pixels, independent of primary SPP.
    float secondBounceHistory = .90f;
    float secondBounceGain = 1.f;
    RtgiBounceView bounceView = RtgiBounceView::Combined; // Viewport only.
    bool cacheOnly = false; // Viewport only, never serialized.
    static constexpr int kMaxCachePreviewEv = 8;
    int cachePreviewEv = 0; // Cache-only display gain, applied after filtering.
    RtgiDebug debug = RtgiDebug::Off; // Viewport only, never serialized.
    static constexpr int kMaxCandidates = 8;
    static constexpr float kMinNoise = .01f, kMaxNoise = .5f;
    bool Restir() const { return technique == RtgiTechnique::RestirGi; }
    bool Hybrid() const { return Restir() && hybridBounce; }
    bool BounceInspecting() const { return Hybrid() && bounceView != RtgiBounceView::Combined; }
    bool Guided() const { return technique == RtgiTechnique::VarianceGuided || Restir(); }
    bool UsesSkins() const { return Guided() && skinnedOcclusion; }
    bool Inspecting() const { return Guided() && debug != RtgiDebug::Off; }
    bool UnitlessView() const { return Guided() && debug >= RtgiDebug::Variance; }
    bool operator==(const RtgiSettings&) const = default;
};

struct RtgiStatus {
    bool active{};
    uint32_t width{}, height{};
    uint64_t rayBudget{}; // Primary ceiling. At most one sun query per hit.
    uint64_t emitterRayBudget{}; // Separate ceiling for guided emission.
    uint32_t emitterCount{}, skinnedCount{};
    bool emitterFallback{};
    DdgiStatus cache; // Separate from the standalone DDGI compositing path.
    std::string message;
    uint64_t reservoirBytes{}; // Both GI reservoir planes, excluding direct lighting.
    uint64_t secondBounceBytes{}, secondBounceRayBudget{};
    uint32_t secondBounceRays{}; // Last retired GPU count.
    bool secondBounceCountValid{};
};

struct GiLightingSettings {
    static constexpr float kMaxIntensity = 4.f;
    GiLightingMode mode = GiLightingMode::Legacy;
    GiQuality quality = GiQuality::Balanced;
    float intensity = 1.f;
    float skyIntensity = 1.f;
    bool multiBounce = true;
    GiDebugView debugView = GiDebugView::Off; // Viewport only.
    bool operator==(const GiLightingSettings&) const = default;
};

struct RadianceCascadeSettings {
    static constexpr int kMinCascadeCount = 1;
    static constexpr int kMaxCascadeCount = 5;
    static constexpr std::array<int, 2> kProbeSpacings{4, 8};
    static constexpr std::array<int, 2> kBaseDirections{8, 16};
    static constexpr int kMinSteps = 4;
    static constexpr int kMaxSteps = 16;
    static constexpr float kMinIntervalScale = 1.5f;
    static constexpr float kMaxIntervalScale = 4.0f;
    static constexpr float kMinThickness = 0.05f;
    static constexpr float kMaxThickness = 5.0f;
    static constexpr float kMaxTemporalWeight = 0.95f;

    int cascadeCount = 4;
    int probeSpacing = kProbeSpacings.front();
    int baseDirections = kBaseDirections.front();
    int steps = 8;
    float intervalScale = 2.0f;
    float thickness = 0.5f;
    float temporalWeight = 0.85f;
    // Diagnostics are transient and never saved with the scene.
    int debugView = 0;
    int debugCascade = 0;
    bool operator==(const RadianceCascadeSettings&) const = default;
};

struct ScreenSpaceGiSettings {
    static constexpr float kMaxIntensity = 8.0f;
    static constexpr float kMaxRadius = 32.0f;
    static constexpr int kMinRayCount = 4;
    static constexpr int kMaxRayCount = 16;
    static constexpr int kMinSliceCount = 1;
    static constexpr int kMaxSliceCount = 4;
    static constexpr int kMinSliceSteps = 4;
    static constexpr int kMaxSliceSteps = 16;
    static constexpr float kMinThickness = 0.1f;
    static constexpr float kMaxThickness = 5.0f;

    bool enabled = false;
    bool indirectOnly = false;
    float intensity = 1.0f;
    float radius = 4.0f;
    int rayCount = kMinRayCount;
    ScreenSpaceGiMethod method = ScreenSpaceGiMethod::VisibilitySlices;
    int sliceCount = 2;
    int sliceSteps = 12;
    float thickness = 1.0f;
    RadianceCascadeSettings rc;
    SsgiSkyMode skyMode = SsgiSkyMode::LegacyIbl;
    float skyIntensity = 1.0f;
    float skyContribution = 1.0f;
    // Sky diagnostics are transient, like the cascade debug view.
    bool skyOnly = false;
    bool skyOcclusion = false;
    bool unifiedLighting = false;
    GiDebugView unifiedView = GiDebugView::Off;

    bool SkyActive() const {
        return skyMode == SsgiSkyMode::Ssgi && skyContribution > 0.0f;
    }
    bool CascadeDebugActive() const {
        return method == ScreenSpaceGiMethod::RadianceCascades && rc.debugView != 0;
    }
    uint32_t DebugView() const {
        if (unifiedLighting) return static_cast<uint32_t>(unifiedView);
        // Cascade diagnostics have their own shader selector and take priority.
        if (CascadeDebugActive()) return 0u;
        if (SkyActive()) {
            if (skyOcclusion) return 3u;
            if (skyOnly) return 2u;
        }
        return indirectOnly ? 1u : 0u;
    }
    bool DebugOnly() const {
        return CascadeDebugActive() || DebugView() != 0;
    }
    bool operator==(const ScreenSpaceGiSettings&) const = default;
};
struct VolumetricLightingSettings {
    static constexpr float kMaxDensity = 0.15f;
    static constexpr float kMaxScatteringStrength = 4.0f;
    static constexpr float kMinAnisotropy = -0.75f;
    static constexpr float kMaxAnisotropy = 0.85f;
    static constexpr float kMinDistance = 1.0f;
    static constexpr float kMaxDistance = 150.0f;
    static constexpr int kMinSteps = 8;
    static constexpr int kMaxSteps = 48;

    bool enabled = false;
    float density = 0.015f;
    float scatteringStrength = 1.0f;
    float anisotropy = 0.35f;
    float maxDistance = 40.0f;
    int stepCount = 16;
    bool operator==(const VolumetricLightingSettings&) const = default;
};
struct RenderSettings {
    static constexpr float kMinAoRadius = 0.05f;
    static constexpr float kMaxAoRadius = 10.0f;
    static constexpr float kMaxAoStrength = 2.0f;
    static constexpr float kMaxAoBias = 0.25f;

    RenderPath path = RenderPath::Deferred;
    bool vsyncEnabled = false; // Requests display synchronization; actual mode is a capability.
    uint32_t msaaSamples = 1; // 1 disables MSAA; supported choices are published by the renderer.
    bool taaEnabled = false;
    SuperResolution superResolution = SuperResolution::Off;
    float taaHistoryWeight = 0.9f;
    uint32_t shadowMapResolution = kDefaultShadowMapResolution; // Side length in texels per layer.
    ContactShadowSettings contactShadows;
    bool rayAlphaTest = false; // Shared cutout visibility, independent of the reflection-only option.
    bool iblEnabled = true;
    EnvironmentLightingSettings environment;
    ToneMappingSettings toneMapping;
    EyeAdaptationSettings eyeAdaptation;
    bool giEnabled = true; // Master gate; retain the selected method and its fallback while off.
    ScreenSpaceGiSettings ssgi;
    DdgiSettings ddgi;
    bool independentEmitters = false;
    // The independent sampler defaults to Stable highlights. Keep DDGI's
    // integrated sampler separate so this preference costs nothing while off.
    bool unifiedDi = true;
    float localLightShare = 0.5f;
    bool adaptiveUnifiedDi = true;
    float diImportance = 0.85f;
    float diStability = 0.8f;
    int diVisibilityBudget = 2; // Fresh samples per receiver, excluding the final reuse test.
    bool enhancedEmitterDi = true;
    float emitterRange = 1.35f;
    float emitterDirection = 0.65f;
    float emitterSpecular = 0.7f;
    float emitterRoughness = 0.18f;
    float emitterCalibration = 0.5f;
    bool stableEmitterDi = true;
    float emitterSpecularImportance = 0.8f;
    int emitterSpecularHistory = 32;
    float emitterSpecularResponse = 0.8f;
    float emitterIntensity = 1.f;
    bool emitterOnly = false; // Transient viewport diagnostic.
    // Active only for the independent Stable highlights sampler.
    static constexpr int kDefaultLocalVisibilityMode = 3;
    bool localSpecularVisibility = true;
    float localVisibilityDistance = 32.f;
    int localVisibilityBudget = 2;
    int localVisibilityMode = kDefaultLocalVisibilityMode; // 0: per pixel, 1: adaptive, 2: finite light disk, 3: adaptive penumbra
    float localVisibilityReuse = .85f;
    float localLightRadius = .08f; // metres, applies to selected local shadow casters
    float localPenumbraAngle = .6f; // angular radius in degrees below which a pair can screen the disk
    bool localPenumbraRefine = true; // refine mixed coverage from four to eight taps
    bool localVisibilityOnly = false; // Transient viewport diagnostic.
    RtgiSettings rtgi;
    GiLightingSettings giLighting;
    VolumetricLightingSettings volumetricLighting;
    bool bloomEnabled = true;
    BloomSettings bloom;
    bool ssrEnabled = true; // Master reflection switch, retained for existing scenes and key bindings.
    ReflectionSettings reflections;
    bool ssaoEnabled = true;
    AmbientOcclusionMode ambientOcclusionMode = AmbientOcclusionMode::Ssao;
    bool ssaoHalfResolution = true;
    SsaoSettings ssao;
    GtaoSettings gtao;
    bool particlesEnabled = true; // Shared simulation/rendering switch.
    bool frustumCullingEnabled = false; //frustum culling
    bool gpuInstancingEnabled = true;
    bool gpuDrivenEnabled = true;
    bool clusterLodEnabled = true;
    float clusterLodPixelError = 0.25f;
    bool clusterStreamingEnabled = true;
    uint32_t clusterStreamBudgetMiB = 40;
    bool hlodEnabled = true;
    float hlodPixelError = 2.0f;
    float frustumCullingPadding = 0.5f; // new frustum culling
    bool mosaicEnabled = false; // key 5 toggle
    float bloomExposure = 4.5f;      // 合成阶段曝光（传给 composite shader）。
    float bloomStrength = 3.63f;
    SceneScannerSettings sceneScanner;
    PathTracingSettings pathTracing;
    DdgiSettings IndependentEmitterSettings() const {
        auto sampler = ddgi;
        if (unifiedDi) sampler.restirDi = sampler.restirV2 = true;
        return sampler;
    }
    bool operator==(const RenderSettings&) const = default;
};
struct ResolvedGiLighting {
    DdgiSettings ddgi;
    ScreenSpaceGiSettings ssgi;
};

// Never bake a preset into the authored backend settings. Switching back
// must restore even the inactive solver and its fallback exactly.
inline ResolvedGiLighting ResolveGiLighting(const RenderSettings& settings) {
    const auto& shared = settings.giLighting;
    if (!settings.rtgi.enabled && shared.mode != GiLightingMode::Unified) return {settings.ddgi, settings.ssgi};
    ResolvedGiLighting result{};
    auto& d = result.ddgi;
    auto& s = result.ssgi;
    d.enabled = settings.ddgi.enabled && !settings.rtgi.enabled;
    d.skinnedOcclusion = settings.ddgi.skinnedOcclusion;
    d.skinnedBounce = settings.ddgi.skinnedBounce;
    if (!settings.rtgi.enabled) {
        d.emitterPolicy = settings.ddgi.emitterPolicy;
        d.restirDi = settings.ddgi.restirDi;
        d.restirV2 = settings.ddgi.restirV2;
        d.restirAdaptive = settings.ddgi.restirAdaptive;
        d.restirCandidates = settings.ddgi.restirCandidates;
        d.restirMinCandidates = settings.ddgi.restirMinCandidates;
        d.restirCorrection = settings.ddgi.restirCorrection;
        d.restirRecovery = settings.ddgi.restirRecovery;
        d.restirHistory = settings.ddgi.restirHistory;
        d.restirNeighbors = settings.ddgi.restirNeighbors;
        d.restirRadius = settings.ddgi.restirRadius;
    }
    s.enabled = settings.rtgi.enabled ? settings.rtgi.fallback : settings.ssgi.enabled;
    s.method = settings.ssgi.method;
    d.unifiedLighting = s.unifiedLighting = true;
    d.unifiedView = s.unifiedView = shared.debugView;
    d.intensity = s.intensity = std::clamp(shared.intensity, 0.f, GiLightingSettings::kMaxIntensity);
    d.skyIntensity = s.skyIntensity = std::clamp(shared.skyIntensity, 0.f, GiLightingSettings::kMaxIntensity);
    d.skyMode = DdgiSkyMode::Ddgi;
    s.skyMode = SsgiSkyMode::Ssgi;
    d.skyContribution = s.skyContribution = 1.f;
    d.multiBounce = shared.multiBounce;
    d.schedule = DdgiSchedule::LocalPriority;
    // Quality controls work per frame, keeping the spatial scale and
    // response to light identical across presets.
    switch (shared.quality) {
    case GiQuality::Low:
        d.probesPerFrame = 128;
        s.sliceCount = 1;
        s.sliceSteps = 8;
        s.rc.probeSpacing = 8;
        s.rc.steps = 6;
        break;
    case GiQuality::High:
        d.probesPerFrame = 384;
        d.raysPerProbe = 96;
        s.sliceCount = 3;
        s.sliceSteps = 16;
        s.rayCount = 12;
        s.rc.baseDirections = 16;
        s.rc.steps = 12;
        break;
    default:
        s.rayCount = 8;
        break;
    }
    return result;
}

inline bool UsesScreenSpaceGi(const RenderSettings& settings) {
    return settings.path == RenderPath::Deferred && settings.giEnabled &&
        (settings.rtgi.enabled ? settings.rtgi.fallback : settings.ssgi.enabled);
}
inline bool UsesRtgi(const RenderSettings& settings) {
    return settings.path == RenderPath::Deferred && settings.giEnabled && settings.rtgi.enabled;
}
// Keep the saved DDGI settings intact. Cache consumers get automatic bounds,
// a fixed update budget and a view-independent irradiance lookup at each hit.
inline DdgiSettings ResolveRtgiCache(const RenderSettings& settings) {
    const auto& rt = settings.rtgi;
    DdgiSettings d;
    d.enabled = UsesRtgi(settings) && (rt.ddgiCache || rt.Hybrid()) && rt.cacheStrength > 0.f && settings.giLighting.intensity > 0.f;
    d.unifiedLighting = true;
    d.intensity = std::clamp(rt.cacheStrength, 0.f, 1.f);
    d.probesPerFrame = std::clamp(rt.cacheProbesPerFrame, DdgiSettings::kMinBudget, RtgiSettings::kMaxCacheBudget);
    d.raysPerProbe = std::clamp(rt.cacheRaysPerProbe, DdgiSettings::kMinRays, DdgiSettings::kMaxRays);
    d.schedule = DdgiSchedule::LocalPriority;
    d.feedback = std::clamp(rt.cacheFeedback, 0.f, DdgiSettings::kMaxFeedback);
    d.multiBounce = d.feedback > 0.f;
    d.skinnedOcclusion = rt.UsesSkins();
    d.skinnedBounce = d.skinnedOcclusion && rt.skinnedBounce;
    d.skyMode = DdgiSkyMode::Ddgi;
    d.skyIntensity = std::clamp(settings.giLighting.skyIntensity, 0.f, GiLightingSettings::kMaxIntensity);
    d.skyContribution = d.skyIntensity > 0.f ? 1.f : 0.f;
    return d;
}
inline bool UsesDdgi(const RenderSettings& settings) {
    return settings.path == RenderPath::Deferred && settings.giEnabled && !settings.rtgi.enabled && settings.ddgi.enabled;
}
inline uint32_t RequestedSceneSamples(const RenderSettings& settings) {
    return settings.path == RenderPath::Forward ? settings.msaaSamples : 1u;
}
struct SkyboxStatus {
    std::string activeAsset; // Actual source relative to Assets, including automatic selections.
    std::string error;
    bool loading = false;
    std::string activeSelection; // Empty if the published sky uses automatic lookup.
    float solarTime{}, sunElevation{};
    bool dynamicSky{}, updatingIbl{};
};
inline RenderSettings SettingsForSave(RenderSettings settings, const SkyboxStatus& skybox) {
    // The requested source can still fail to decode or upload. Save the last
    // published sky while keeping the pending choice in the live editor.
    if (skybox.loading) {
        settings.environment.skyboxAsset = skybox.activeSelection;
        settings.environment.atmosphere.enabled = skybox.dynamicSky;
    }
    return settings;
}
struct RenderCapabilities {
    bool rayQueryEnabled = false;
    RayQueryStatistics rayQuery;
    ReflectionStatus reflections;
    ContactShadowStatus contactShadows;
    DdgiStatus ddgi;
    DdgiStatus emitters;
    RtgiStatus rtgi;
    SkyboxStatus skybox;
    uint32_t msaaSampleCounts = 1; // Bit mask of supported sample counts (1, 2, 4, 8).
    uint32_t activeMsaaSamples = 1;
    bool gpuTimestampsSupported = false;
    uint32_t activePresentMode = 2; // VkPresentModeKHR numeric value, without a Vulkan dependency.
    bool vsyncFallback = false; // Requested unlimited presentation is unavailable.
    bool wireframeSupported = false; // Set from the active Vulkan device; read-only in the UI.
    bool dlssAvailable = false;
    bool dlssActive = false; // The NGX DLSS Quality or DLAA pass is active.
    const char* dlssStatus = "DLSS capability is being checked";
    PathTracingStatus pathTracing;
};
struct EyeAdaptationStatus {
    bool hasMeasurement = false;
    float exposure = 1.0f;
    float targetExposure = 1.0f;
    float sceneLuminance = 0.0f;
};
struct ClusterStreamStatistics {
    // Index bytes include the pinned partition and the bounded page pool.
    uint64_t indexBytes = 0;
    uint32_t virtualPages = 0, residentPages = 0, capacityPages = 0;
    uint32_t requestedPages = 0, missingPages = 0, pageMisses = 0;
    uint32_t uploads = 0, uploadBytes = 0, evictions = 0, failedPages = 0;
    bool diskBacked = false;
};
struct SunShadowStatistics {
    uint32_t candidates = 0, receiverCulled = 0, gpuCandidates = 0, cachedLayers = 0;
    uint32_t gpuOccluded = 0, gpuDraws = 0, gpuLodDraws = 0, gpuTriangles = 0;
};

struct RenderStatistics {
    SunShadowStatistics sunShadows;
    ClusterStreamStatistics clusterStream;
    FramePerformanceStatistics performance;
    ModelResourceStatistics modelResources;
    EyeAdaptationStatus eyeAdaptation;
    float frustumCullingOffFps = 0.0f; //off frustum culling fps
    float frustumCullingOnFps = 0.0f; // On frustum culling fps
    uint32_t frustumCullingTotalCandidates = 0; // new frustum culling
    uint32_t frustumCullingVisibleCandidates = 0; // new frustum culling
    // GPU counters are read from the last completed frame slot, never synchronously.
    uint32_t gpuLodGroups = 0, gpuLodDraws = 0, gpuLodTriangles = 0;
    uint32_t gpuTasks = 0, gpuCulled = 0, gpuOccluded = 0, gpuDraws = 0, gpuTriangles = 0;
    uint32_t indirectCalls = 0, indirectCommands = 0, indirectInstances = 0;
    uint32_t hlodActiveCells = 0, hlodSourceParts = 0, hlodProxyDraws = 0;
};
// A level may override its environment without changing the user preference.
struct RenderOverrides {
    std::optional<bool> iblEnabled;
    bool IblEnabled(const RenderSettings& settings) const {
        return settings.environment.ignoreSceneOverride ? settings.iblEnabled : iblEnabled.value_or(settings.iblEnabled);
    }
};
}

#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include "Runtime/UserState/RenderSettings.hpp"
#include "SkyboxAsset.hpp"
#include "ThirdParty/json/json.hpp"

namespace engine {

inline constexpr char kSceneRenderSettings[] = "renderSettings";

namespace render_settings_detail {
class Reader {
public:
    Reader(const nlohmann::json& object, std::string path) : mObject(object), mPath(std::move(path)) {
        if (!mObject.is_object()) Invalid(mPath, "expected an object");
    }

    void Boolean(const char* key, bool& target) const {
        if (const auto it = mObject.find(key); it != mObject.end()) {
            if (!it->is_boolean()) Invalid(Field(key), "expected a boolean");
            target = it->get<bool>();
        }
    }

    void String(const char* key, std::string& target) const {
        if (const auto it = mObject.find(key); it != mObject.end()) {
            if (!it->is_string()) Invalid(Field(key), "expected a string");
            target = it->get<std::string>();
        }
    }

    template<class T>
    void Number(const char* key, T& target, T min = std::numeric_limits<T>::lowest(),
        T max = std::numeric_limits<T>::max()) const {
        if (const auto it = mObject.find(key); it != mObject.end())
            target = ReadNumber(*it, Field(key), min, max);
    }

    template<class Enum>
    void Choice(const char* key, Enum& target, Enum last) const {
        auto number = static_cast<std::uint32_t>(target);
        Number(key, number, 0u, static_cast<std::uint32_t>(last));
        target = static_cast<Enum>(number);
    }

    template<class Enum>
    void ChoiceIfValid(const char* key, Enum& target, Enum last) const {
        const auto it = mObject.find(key);
        if (it == mObject.end() || !it->is_number_integer()) return;
        const double number = it->get<double>();
        if (number >= 0 && number <= static_cast<std::uint32_t>(last))
            target = static_cast<Enum>(static_cast<std::uint32_t>(number));
    }

    template<class T, std::size_t N>
    void Array(const char* key, std::array<T, N>& target,
        const std::array<T, N>& mins, const std::array<T, N>& maxs) const {
        const auto it = mObject.find(key);
        if (it == mObject.end()) return;
        const auto path = Field(key);
        if (!it->is_array() || it->size() != N) Invalid(path, "incorrect array length");
        for (std::size_t i = 0; i < N; ++i)
            target[i] = ReadNumber((*it)[i], path + "[" + std::to_string(i) + "]", mins[i], maxs[i]);
    }

    std::optional<Reader> Object(const char* key) const {
        const auto it = mObject.find(key);
        if (it == mObject.end()) return std::nullopt;
        return Reader(*it, Field(key));
    }

    std::string Field(const char* key) const { return mPath + "." + key; }

    [[noreturn]] static void Invalid(const std::string& path, const char* reason) {
        throw std::runtime_error(path + ": " + reason);
    }

private:
    template<class T>
    static T ReadNumber(const nlohmann::json& value, const std::string& path, T min, T max) {
        if (std::is_integral_v<T> ? !value.is_number_integer() : !value.is_number())
            Invalid(path, std::is_integral_v<T> ? "expected an integer" : "expected a number");
        const double source = value.get<double>();
        // Round JSON decimals to the precision of authored floats before comparing bounds.
        double number = source;
        if constexpr (std::is_same_v<T, float>) {
            if (std::abs(source) > std::numeric_limits<float>::max()) Invalid(path, "number is out of range");
            number = static_cast<float>(source);
        }
        if (!std::isfinite(number) || number < min || number > max) Invalid(path, "number is out of range");
        return static_cast<T>(number);
    }

    const nlohmann::json& mObject;
    std::string mPath;
};
} // namespace render_settings_detail

inline RenderSettings DeserializeRenderSettings(const nlohmann::json& value) {
    using render_settings_detail::Reader;
    const Reader root(value, kSceneRenderSettings);
    RenderSettings settings;
    root.Choice("path", settings.path, RenderPath::PathTracing);
    if (const auto object = root.Object("pathTracing")) {
        auto& pt = settings.pathTracing;
        object->Choice("mode", pt.mode, PathTracingMode::SceneMatch);
        object->Number("maxBounces", pt.maxBounces, 0, PathTracingSettings::kMaxBounces);
        object->Number("samplesPerFrame", pt.samplesPerFrame, 1, PathTracingSettings::kMaxSamplesPerFrame);
        object->Number("targetSamples", pt.targetSamples, 1, PathTracingSettings::kMaxTargetSamples);
    }
    root.Boolean("vsyncEnabled", settings.vsyncEnabled);
    root.Number("msaaSamples", settings.msaaSamples, 1u, 8u);
    if ((settings.msaaSamples & (settings.msaaSamples - 1)) != 0)
        Reader::Invalid(root.Field("msaaSamples"), "expected 1, 2, 4 or 8 samples");
    root.Boolean("taaEnabled", settings.taaEnabled);
    root.Choice("superResolution", settings.superResolution, SuperResolution::Dlaa);
    root.Number("taaHistoryWeight", settings.taaHistoryWeight, 0.0f, 0.98f);
    root.Number("shadowMapResolution", settings.shadowMapResolution);
    if (settings.shadowMapResolution != ValidatedShadowMapResolution(settings.shadowMapResolution))
        Reader::Invalid(root.Field("shadowMapResolution"), "expected 1024, 2048 or 4096 texels");
    root.Boolean("rayAlphaTest", settings.rayAlphaTest);
    if (const auto block = root.Object("contactShadows")) {
        using C = ContactShadowSettings;
        auto& s = settings.contactShadows;
        block->Choice("mode", s.mode, DirectionalShadowMode::Hybrid);
        block->Number("rayLength", s.rayLength, C::kMinLength, C::kMaxLength);
        block->Number("maxDistance", s.maxDistance, C::kMinDistance, C::kMaxDistance);
        block->Number("strength", s.strength, 0.f, 1.f);
        block->Number("normalBias", s.normalBias, C::kMinBias, C::kMaxBias);
        block->Boolean("halfResolution", s.halfResolution);
        block->Boolean("skinned", s.skinned);
    }
    root.Boolean("iblEnabled", settings.iblEnabled);
    root.Boolean("giEnabled", settings.giEnabled);
    if (const auto block = root.Object("giLighting")) {
        auto& lighting = settings.giLighting;
        block->Choice("mode", lighting.mode, GiLightingMode::Unified);
        block->Choice("quality", lighting.quality, GiQuality::High);
        block->Number("intensity", lighting.intensity, 0.f, GiLightingSettings::kMaxIntensity);
        block->Number("skyIntensity", lighting.skyIntensity, 0.f, GiLightingSettings::kMaxIntensity);
        block->Boolean("multiBounce", lighting.multiBounce);
    }
    root.Boolean("bloomEnabled", settings.bloomEnabled);
    root.Boolean("ssrEnabled", settings.ssrEnabled);
    if (const auto reflections = root.Object("reflections")) {
        using R = ReflectionSettings;
        auto& r = settings.reflections;
        reflections->Choice("mode", r.mode, ReflectionMode::RayTraced);
        reflections->Boolean("halfResolution", r.halfResolution);
        reflections->Number("maxRoughness", r.maxRoughness, R::kMinRoughness, R::kMaxRoughness);
        reflections->Number("maxDistance", r.maxDistance, R::kMinDistance, R::kMaxDistance);
        reflections->Number("strength", r.strength, 0.f, R::kMaxStrength);
        reflections->Choice("technique", r.technique, ReflectionTechnique::StabilizedGgx);
        reflections->Choice("material", r.material, ReflectionMaterial::Native);
        reflections->Boolean("normalMaps", r.normalMaps);
        reflections->Boolean("alphaTest", r.alphaTest);
        reflections->Boolean("temporal", r.temporal);
        reflections->Boolean("spatial", r.spatial);
        reflections->Number("historyFrames", r.historyFrames, R::kMinHistory, R::kMaxHistory);
        reflections->Number("hybridSteps", r.hybridSteps, R::kMinSteps, R::kMaxSteps);
        reflections->Number("mirrorRoughness", r.mirrorRoughness, 0.f, R::kMaxMirror);
        reflections->Number("spatialStrength", r.spatialStrength, 0.f, 1.f);
        reflections->Number("stableHistory", r.stableHistory, R::kMinHistory, R::kMaxStableHistory);
        reflections->Number("historySigma", r.historySigma, R::kMinSigma, R::kMaxSigma);
        reflections->Number("motionResponse", r.motionResponse, 0.f, 1.f);
        reflections->Number("screenStability", r.screenStability, 0.f, 1.f);
        reflections->Boolean("skinned", r.skinned);
        reflections->Number("skinnedBudget", r.skinnedBudget, R::kMinSkinTriangles, R::kMaxSkinTriangles);
        reflections->Boolean("refitTlas", r.refitTlas);
    }
    root.Boolean("ssaoEnabled", settings.ssaoEnabled);
    root.Choice("ambientOcclusionMode", settings.ambientOcclusionMode, AmbientOcclusionMode::Gtao);
    root.Boolean("ssaoHalfResolution", settings.ssaoHalfResolution);
    root.Number("ssaoRadius", settings.ssao.radius, RenderSettings::kMinAoRadius, RenderSettings::kMaxAoRadius);
    root.Number("ssaoStrength", settings.ssao.strength, 0.0f, RenderSettings::kMaxAoStrength);
    root.Number("ssaoBias", settings.ssao.bias, 0.0f, RenderSettings::kMaxAoBias);
    root.Number("ssaoPower", settings.ssao.power, SsaoSettings::kMinPower, SsaoSettings::kMaxPower);
    root.Number("gtaoRadius", settings.gtao.radius, RenderSettings::kMinAoRadius, RenderSettings::kMaxAoRadius);
    root.Number("gtaoStrength", settings.gtao.strength, 0.0f, RenderSettings::kMaxAoStrength);
    root.Number("gtaoBias", settings.gtao.bias, 0.0f, RenderSettings::kMaxAoBias);
    root.Number("gtaoThickness", settings.gtao.thickness, 0.0f, GtaoSettings::kMaxThickness);
    root.Number("gtaoMaxRadiusPixels", settings.gtao.maxRadiusPixels, GtaoSettings::kMinRadiusPixels, GtaoSettings::kMaxRadiusPixels);
    root.Boolean("particlesEnabled", settings.particlesEnabled);
    root.Boolean("frustumCullingEnabled", settings.frustumCullingEnabled);
    root.Boolean("gpuInstancingEnabled", settings.gpuInstancingEnabled);
    root.Boolean("gpuDrivenEnabled", settings.gpuDrivenEnabled);
    root.Boolean("clusterStreamingEnabled", settings.clusterStreamingEnabled);
    root.Number("clusterStreamBudgetMiB", settings.clusterStreamBudgetMiB, 1u, 96u);
    root.Boolean("clusterLodEnabled", settings.clusterLodEnabled);
    root.Number("clusterLodPixelError", settings.clusterLodPixelError, 0.25f, 4.0f);
    root.Boolean("hlodEnabled", settings.hlodEnabled);
    root.Number("hlodPixelError", settings.hlodPixelError, 0.5f, 6.0f);
    root.Number("frustumCullingPadding", settings.frustumCullingPadding);
    root.Boolean("mosaicEnabled", settings.mosaicEnabled);
    root.Number("bloomExposure", settings.bloomExposure, 0.01f, 8.0f);
    root.Number("bloomStrength", settings.bloomStrength, 0.0f, 5.0f);

    if (const auto environment = root.Object("environment")) {
        auto& env = settings.environment;
        environment->Number("intensity", env.intensity, 0.0f, 4.0f);
        environment->Number("diffuseIntensity", env.diffuseIntensity, 0.0f, 4.0f);
        environment->Number("specularIntensity", env.specularIntensity, 0.0f, 4.0f);
        // The color editor also accepts directly entered values outside its drag range.
        constexpr float limit = std::numeric_limits<float>::max();
        environment->Array("tint", env.tint, {-limit, -limit, -limit}, {limit, limit, limit});
        environment->Number("saturation", env.saturation, 0.0f, 2.0f);
        environment->Number("rotationDegrees", env.rotationDegrees, -180.0f, 180.0f);
        environment->Boolean("ignoreSceneOverride", env.ignoreSceneOverride);
        environment->Number("backgroundEv", env.backgroundEv,
            EnvironmentLightingSettings::kMinBackgroundEv, EnvironmentLightingSettings::kMaxBackgroundEv);
        environment->String("skyboxAsset", env.skyboxAsset);
        if (!env.skyboxAsset.empty()) ValidateSkyboxAsset(env.skyboxAsset);
        if (const auto sun = environment->Object("sun")) {
            auto& s = env.sun;
            sun->Boolean("diskEnabled", s.diskEnabled);
            sun->Number("diameterDegrees", s.diameterDegrees, SunSettings::kMinDiameter, SunSettings::kMaxDiameter);
            sun->Number("diskIntensity", s.diskIntensity, 0.f, SunSettings::kMaxDisk);
            sun->Number("haloIntensity", s.haloIntensity, 0.f, SunSettings::kMaxHalo);
            sun->Boolean("lensFlareEnabled", s.lensFlareEnabled);
            sun->Number("flareIntensity", s.flareIntensity, 0.f, SunSettings::kMaxFlare);
            sun->Number("ghostIntensity", s.ghostIntensity, 0.f, SunSettings::kMaxGhost);
            sun->Number("streakIntensity", s.streakIntensity, 0.f, SunSettings::kMaxStreak);
        }
        if (const auto sky = environment->Object("atmosphere")) {
            namespace limits = atmosphere_limits;
            auto& a = env.atmosphere;
            sky->Boolean("enabled", a.enabled);
            sky->Boolean("useTimeOfDay", a.useTimeOfDay);
            sky->Boolean("animateTime", a.animateTime);
            sky->Boolean("overrideCycleSpeed", a.overrideCycleSpeed);
            sky->Boolean("clouds", a.clouds);
            sky->Number("timeHours", a.timeHours, 0.f, limits::kMaxHours);
            sky->Number("dayLengthSeconds", a.dayLengthSeconds, limits::kMinDayLength, limits::kMaxDayLength);
            sky->Number("overrideDayLengthSeconds", a.overrideDayLengthSeconds, limits::kMinDayLength, limits::kMaxDayLength);
            sky->Number("latitude", a.latitude, -limits::kMaxLatitude, limits::kMaxLatitude);
            sky->Number("northDegrees", a.northDegrees, -limits::kMaxAngle, limits::kMaxAngle);
            sky->Number("dayOfYear", a.dayOfYear, 1, limits::kMaxDayOfYear);
            sky->Number("sunIntensity", a.sunIntensity, 0.f, limits::kMaxSunIntensity);
            sky->Number("rayleigh", a.rayleigh, limits::kMinRayleigh, limits::kMaxRayleigh);
            sky->Number("mie", a.mie, 0.f, limits::kMaxMie);
            sky->Number("ozone", a.ozone, 0.f, limits::kMaxOzone);
            sky->Number("cloudCoverage", a.cloudCoverage, 0.f, 1.f);
            sky->Number("cloudDensity", a.cloudDensity, 0.f, limits::kMaxCloudDensity);
            sky->Number("cloudHeight", a.cloudHeight, limits::kMinCloudHeight, limits::kMaxCloudHeight);
            sky->Number("windSpeed", a.windSpeed, 0.f, limits::kMaxWindSpeed);
            sky->Number("windDegrees", a.windDegrees, -limits::kMaxAngle, limits::kMaxAngle);
            sky->Number("cloudShadow", a.cloudShadow, 0.f, 1.f);
        }
    }
    if (const auto toneMapping = root.Object("toneMapping")) {
        toneMapping->Boolean("acesEnabled", settings.toneMapping.acesEnabled);
        toneMapping->Array("acesCurve", settings.toneMapping.acesCurve, {0.0f, 0.0f, 0.0f, 0.0f, 0.001f},
            {5.0f, 1.0f, 5.0f, 2.0f, 1.0f});
    }
    if (const auto ssgi = root.Object("ssgi")) {
        auto& gi = settings.ssgi;
        ssgi->Boolean("enabled", gi.enabled);
        ssgi->Boolean("indirectOnly", gi.indirectOnly);
        ssgi->Number("intensity", gi.intensity, 0.0f, ScreenSpaceGiSettings::kMaxIntensity);
        ssgi->Number("radius", gi.radius, 0.5f, ScreenSpaceGiSettings::kMaxRadius);
        ssgi->Number("rayCount", gi.rayCount, ScreenSpaceGiSettings::kMinRayCount, ScreenSpaceGiSettings::kMaxRayCount);
        ssgi->Choice("method", gi.method, ScreenSpaceGiMethod::RadianceCascades);
        ssgi->Number("sliceCount", gi.sliceCount, ScreenSpaceGiSettings::kMinSliceCount, ScreenSpaceGiSettings::kMaxSliceCount);
        ssgi->Number("sliceSteps", gi.sliceSteps, ScreenSpaceGiSettings::kMinSliceSteps, ScreenSpaceGiSettings::kMaxSliceSteps);
        ssgi->Number("thickness", gi.thickness, ScreenSpaceGiSettings::kMinThickness, ScreenSpaceGiSettings::kMaxThickness);
        ssgi->Choice("skyMode", gi.skyMode, SsgiSkyMode::Ssgi);
        ssgi->Number("skyIntensity", gi.skyIntensity, 0.0f, ScreenSpaceGiSettings::kMaxIntensity);
        ssgi->Number("skyContribution", gi.skyContribution, 0.0f, 1.0f);
        if (const auto cascades = ssgi->Object("rc")) {
            using RC = RadianceCascadeSettings;
            auto& rc = gi.rc;
            cascades->Number("cascadeCount", rc.cascadeCount, RC::kMinCascadeCount, RC::kMaxCascadeCount);
            cascades->Number("probeSpacing", rc.probeSpacing);
            if (rc.probeSpacing != RC::kProbeSpacings[0] && rc.probeSpacing != RC::kProbeSpacings[1])
                Reader::Invalid(cascades->Field("probeSpacing"), "expected 4 or 8 pixels");
            cascades->Number("baseDirections", rc.baseDirections);
            if (rc.baseDirections != RC::kBaseDirections[0] && rc.baseDirections != RC::kBaseDirections[1])
                Reader::Invalid(cascades->Field("baseDirections"), "expected 8 or 16 directions");
            cascades->Number("steps", rc.steps, RC::kMinSteps, RC::kMaxSteps);
            cascades->Number("intervalScale", rc.intervalScale, RC::kMinIntervalScale, RC::kMaxIntervalScale);
            cascades->Number("thickness", rc.thickness, RC::kMinThickness, RC::kMaxThickness);
            cascades->Number("temporalWeight", rc.temporalWeight, 0.0f, RC::kMaxTemporalWeight);
        }
    }
    root.Boolean("independentEmitters", settings.independentEmitters);
    // Old scenes wrote only true flags. Once an independent method was
    // authored, missing flags mean false (notably 12.4 has no stable flag).
    if (settings.independentEmitters || value.contains("unifiedDi") || value.contains("adaptiveUnifiedDi") ||
        value.contains("enhancedEmitterDi") || value.contains("stableEmitterDi")) {
        settings.unifiedDi = settings.adaptiveUnifiedDi = settings.enhancedEmitterDi = settings.stableEmitterDi = false;
    }
    root.Boolean("unifiedDi", settings.unifiedDi);
    root.Number("localLightShare", settings.localLightShare);
    settings.localLightShare = std::clamp(settings.localLightShare, 0.1f, 0.9f);
    root.Boolean("adaptiveUnifiedDi", settings.adaptiveUnifiedDi);
    root.Number("diImportance", settings.diImportance);
    root.Number("diStability", settings.diStability);
    root.Number("diVisibilityBudget", settings.diVisibilityBudget);
    settings.diImportance = std::clamp(settings.diImportance, 0.f, 1.f);
    settings.diStability = std::clamp(settings.diStability, 0.f, 1.f);
    settings.diVisibilityBudget = std::clamp(settings.diVisibilityBudget, 1, 4);
    root.Boolean("enhancedEmitterDi", settings.enhancedEmitterDi);
    root.Number("emitterRange", settings.emitterRange);
    root.Number("emitterDirection", settings.emitterDirection);
    root.Number("emitterSpecular", settings.emitterSpecular);
    root.Number("emitterRoughness", settings.emitterRoughness);
    root.Number("emitterCalibration", settings.emitterCalibration);
    settings.emitterRange = std::clamp(settings.emitterRange, 0.5f, 2.f);
    settings.emitterDirection = std::clamp(settings.emitterDirection, 0.f, 1.f);
    settings.emitterSpecular = std::clamp(settings.emitterSpecular, 0.f, 2.f);
    settings.emitterRoughness = std::clamp(settings.emitterRoughness, 0.06f, 0.6f);
    settings.emitterCalibration = std::clamp(settings.emitterCalibration, 0.f, 1.f);
    root.Boolean("stableEmitterDi", settings.stableEmitterDi);
    root.Number("emitterSpecularImportance", settings.emitterSpecularImportance);
    root.Number("emitterSpecularHistory", settings.emitterSpecularHistory);
    root.Number("emitterSpecularResponse", settings.emitterSpecularResponse);
    settings.emitterSpecularImportance = std::clamp(settings.emitterSpecularImportance, 0.f, 1.f);
    settings.emitterSpecularHistory = std::clamp(settings.emitterSpecularHistory, 1, 64);
    settings.emitterSpecularResponse = std::clamp(settings.emitterSpecularResponse, 0.f, 1.f);
    root.Number("emitterIntensity", settings.emitterIntensity, 0.f, 4.f);
    // Earlier sparse saves omitted mode 0 and an unchecked visibility box.
    // A lone true flag meant 12.6, a lone mode meant a disabled preference.
    // No saved selection at all inherits the current application default.
    if (value.contains("localSpecularVisibility") || value.contains("localVisibilityMode")) {
        settings.localSpecularVisibility = false;
        settings.localVisibilityMode = 0;
    }
    root.Boolean("localSpecularVisibility", settings.localSpecularVisibility);
    root.Number("localVisibilityDistance", settings.localVisibilityDistance);
    root.Number("localVisibilityBudget", settings.localVisibilityBudget);
    root.Number("localVisibilityMode", settings.localVisibilityMode);
    root.Number("localVisibilityReuse", settings.localVisibilityReuse);
    root.Number("localLightRadius", settings.localLightRadius);
    root.Number("localPenumbraAngle", settings.localPenumbraAngle);
    root.Boolean("localPenumbraRefine", settings.localPenumbraRefine);
    settings.localPenumbraAngle = std::clamp(settings.localPenumbraAngle, 0.f, 3.f);
    settings.localVisibilityMode = std::clamp(settings.localVisibilityMode, 0, 3);
    settings.localVisibilityReuse = std::clamp(settings.localVisibilityReuse, 0.f, 1.f);
    settings.localLightRadius = std::clamp(settings.localLightRadius, 0.f, 1.f);
    settings.localVisibilityDistance = std::clamp(settings.localVisibilityDistance, 1.f, 150.f);
    settings.localVisibilityBudget = std::clamp(settings.localVisibilityBudget, 1, 4);
    if (const auto ddgi = root.Object("ddgi")) {
        using D = DdgiSettings;
        auto& probes = settings.ddgi;
        ddgi->Boolean("enabled", probes.enabled);
        ddgi->Boolean("indirectOnly", probes.indirectOnly);
        ddgi->Number("intensity", probes.intensity, 0.0f, D::kMaxIntensity);
        ddgi->Array("counts", probes.counts,
            {D::kMinCount, D::kMinCount, D::kMinCount}, {D::kMaxCount, D::kMaxCount, D::kMaxCount});
        ddgi->Number("raysPerProbe", probes.raysPerProbe, D::kMinRays, D::kMaxRays);
        ddgi->Number("probesPerFrame", probes.probesPerFrame, D::kMinBudget, D::kMaxBudget);
        ddgi->Choice("schedule", probes.schedule, DdgiSchedule::LocalPriority);
        ddgi->Number("localBudget", probes.localBudget, D::kMinLocalBudget, D::kMaxLocalBudget);
        ddgi->Number("localRadius", probes.localRadius, D::kMinLocalRadius, D::kMaxLocalRadius);
        ddgi->Boolean("skinnedOcclusion", probes.skinnedOcclusion);
        ddgi->Boolean("skinnedBounce", probes.skinnedBounce);
        ddgi->Number("skinnedRadius", probes.skinnedRadius, D::kMinSkinRadius, D::kMaxSkinRadius);
        ddgi->Number("skinnedResponse", probes.skinnedResponse, 0.f, 1.f);
        ddgi->Number("hysteresis", probes.hysteresis, 0.0f, D::kMaxHysteresis);
        ddgi->Number("normalBias", probes.normalBias, 0.0f, D::kMaxNormalBias);
        ddgi->Number("viewBias", probes.viewBias, 0.0f, D::kMaxViewBias);
        ddgi->Number("visibilityPower", probes.visibilityPower, D::kMinVisibilityPower, D::kMaxVisibilityPower);
        ddgi->Number("radianceClamp", probes.radianceClamp, D::kMinRadianceClamp, D::kMaxRadianceClamp);
        ddgi->Boolean("autoBounds", probes.autoBounds);
        ddgi->Boolean("adaptLargeScenes", probes.adaptLargeScenes);
        ddgi->Choice("emitterPolicy", probes.emitterPolicy, DdgiEmitterPolicy::Off);
        ddgi->Boolean("restirDi", probes.restirDi);
        ddgi->Boolean("restirV2", probes.restirV2);
        ddgi->Boolean("restirAdaptive", probes.restirAdaptive);
        ddgi->Number("restirCandidates", probes.restirCandidates, D::kMinRestirCandidates, D::kMaxRestirCandidates);
        ddgi->Number("restirMinCandidates", probes.restirMinCandidates, D::kMinRestirCandidates, D::kMaxRestirCandidates);
        ddgi->Number("restirCorrection", probes.restirCorrection, 0.f, 1.f);
        ddgi->Number("restirRecovery", probes.restirRecovery, 0.f, 1.f);
        ddgi->Number("restirHistory", probes.restirHistory, 0, 32);
        ddgi->Number("restirNeighbors", probes.restirNeighbors, 0, 4);
        ddgi->Number("restirRadius", probes.restirRadius, 1.f, 8.f);
        constexpr float limit = std::numeric_limits<float>::max();
        ddgi->Array("center", probes.center, {-limit, -limit, -limit}, {limit, limit, limit});
        ddgi->Array("size", probes.size,
            {D::kMinSize, D::kMinSize, D::kMinSize}, {D::kMaxSize, D::kMaxSize, D::kMaxSize});
        ddgi->Boolean("relocation", probes.relocation);
        ddgi->Boolean("classification", probes.classification);
        ddgi->Boolean("multiBounce", probes.multiBounce);
        ddgi->Number("feedback", probes.feedback, 0.0f, D::kMaxFeedback);
        ddgi->Number("clearance", probes.clearance, D::kMinClearance, D::kMaxClearance);
        ddgi->Boolean("nearField", probes.nearField);
        ddgi->Number("nearScale", probes.nearScale, D::kMinNearScale, D::kMaxNearScale);
        ddgi->Number("nearBudget", probes.nearBudget, D::kMinNearBudget, D::kMaxNearBudget);
        ddgi->Boolean("fastResponse", probes.fastResponse);
        ddgi->Boolean("adaptiveUpdates", probes.adaptiveUpdates);
        ddgi->Number("convergenceThreshold", probes.convergenceThreshold, D::kMinConvergence, D::kMaxConvergence);
        ddgi->Boolean("rapidRelight", probes.rapidRelight);
        ddgi->Choice("skyMode", probes.skyMode, DdgiSkyMode::Ddgi);
        ddgi->Number("skyIntensity", probes.skyIntensity, 0.0f, D::kMaxIntensity);
        ddgi->Number("skyContribution", probes.skyContribution, 0.0f, 1.0f);
        ddgi->Number("skyRadianceClamp", probes.skyRadianceClamp, D::kMinRadianceClamp, D::kMaxRadianceClamp);
    }
    if (const auto block = root.Object("rtgi")) {
        using R = RtgiSettings;
        auto& rtgi = settings.rtgi;
        block->Boolean("enabled", rtgi.enabled);
        block->Boolean("fallback", rtgi.fallback);
        block->Boolean("halfResolution", rtgi.halfResolution);
        block->Boolean("geometryUpsampling", rtgi.geometryUpsampling);
        block->Number("planeTolerance", rtgi.planeTolerance, R::kMinPlaneTolerance, R::kMaxPlaneTolerance);
        block->Number("upsampleNormalThreshold", rtgi.upsampleNormalThreshold, R::kMinUpsampleNormal, R::kMaxUpsampleNormal);
        block->Boolean("sunShadows", rtgi.sunShadows);
        block->Number("samples", rtgi.samples, 1, R::kMaxSamples);
        block->Number("maxDistance", rtgi.maxDistance, R::kMinDistance, R::kMaxDistance);
        block->Number("normalBias", rtgi.normalBias, R::kMinBias, R::kMaxBias);
        block->Number("radianceClamp", rtgi.radianceClamp, R::kMinClamp, R::kMaxClamp);
        block->Number("historyWeight", rtgi.historyWeight, 0.f, R::kMaxHistoryWeight);
        block->Choice("technique", rtgi.technique, RtgiTechnique::RestirGi);
        block->Number("varianceStrength", rtgi.varianceStrength, 0.f, 1.f);
        block->Boolean("sampleEmitters", rtgi.sampleEmitters);
        block->Number("emitterCandidates", rtgi.emitterCandidates, 1, R::kMaxCandidates);
        block->Number("emitterRate", rtgi.emitterRate, 1, 4);
        block->Boolean("skinnedOcclusion", rtgi.skinnedOcclusion);
        block->Boolean("skinnedBounce", rtgi.skinnedBounce);
        block->Number("poseResponse", rtgi.poseResponse, 0.f, 1.f);
        block->Boolean("adaptive", rtgi.adaptive);
        block->Number("stableRate", rtgi.stableRate, 1, 4);
        block->Number("noiseThreshold", rtgi.noiseThreshold, R::kMinNoise, R::kMaxNoise);
        block->Boolean("ddgiCache", rtgi.ddgiCache);
        block->Number("cacheStrength", rtgi.cacheStrength, 0.f, 1.f);
        block->Number("cacheProbesPerFrame", rtgi.cacheProbesPerFrame, DdgiSettings::kMinBudget, R::kMaxCacheBudget);
        block->Number("cacheRaysPerProbe", rtgi.cacheRaysPerProbe, DdgiSettings::kMinRays, DdgiSettings::kMaxRays);
        block->Number("cacheFeedback", rtgi.cacheFeedback, 0.f, DdgiSettings::kMaxFeedback);
        block->Boolean("hybridBounce", rtgi.hybridBounce);
        block->Number("secondBounceBudget", rtgi.secondBounceBudget, 0, 100);
        block->Number("secondBounceHistory", rtgi.secondBounceHistory, 0.f, R::kMaxHistoryWeight);
        block->Number("secondBounceGain", rtgi.secondBounceGain, 0.f, 2.f);
    }
    if (const auto volumetricLighting = root.Object("volumetricLighting")) {
        auto& fog = settings.volumetricLighting;
        volumetricLighting->Boolean("enabled", fog.enabled);
        volumetricLighting->Number("density", fog.density, 0.0f, VolumetricLightingSettings::kMaxDensity);
        volumetricLighting->Number("scatteringStrength", fog.scatteringStrength, 0.0f, VolumetricLightingSettings::kMaxScatteringStrength);
        volumetricLighting->Number("anisotropy", fog.anisotropy,
            VolumetricLightingSettings::kMinAnisotropy, VolumetricLightingSettings::kMaxAnisotropy);
        volumetricLighting->Number("maxDistance", fog.maxDistance,
            VolumetricLightingSettings::kMinDistance, VolumetricLightingSettings::kMaxDistance);
        volumetricLighting->Number("stepCount", fog.stepCount, VolumetricLightingSettings::kMinSteps, VolumetricLightingSettings::kMaxSteps);
    }
    if (const auto bloom = root.Object("bloom")) {
        bloom->Number("threshold", settings.bloom.threshold, 0.0f, 8.0f);
        bloom->Number("softKnee", settings.bloom.softKnee, 0.0f, 1.0f);
        bloom->Number("spread", settings.bloom.spread, 0.0f, 1.0f);
        bloom->Number("clamp", settings.bloom.clamp, 0.1f, 32.0f);
    }
    if (const auto scanner = root.Object("sceneScanner")) {
        auto& scan = settings.sceneScanner;
        int sampleCount = 0;
        scanner->Number("gaussianSampleCount", sampleCount, SceneScannerSettings::MinGaussianSampleCount,
            SceneScannerSettings::MaxGaussianSampleCount);
        if (sampleCount != 0) {
            scan.gaussianSampleCount = sampleCount;
        } else {
            int legacyDensity = 0;
            scanner->Number("gaussianDensity", legacyDensity, 4, 16);
            // The old density setting sampled a square block in each of the 48 × 27 tiles.
            if (legacyDensity != 0) scan.gaussianSampleCount = 48 * 27 * legacyDensity * legacyDensity;
        }
        scanner->Number("restrictedMinRadiusPixels", settings.sceneScanner.restrictedMinRadiusPixels,
            SceneScannerSettings::MinRestrictedMinRadiusPixels, SceneScannerSettings::MaxRestrictedMinRadiusPixels);
        scanner->ChoiceIfValid("gaussianScanTemplate", scan.gaussianScanTemplate, GaussianScanTemplate::Spiral);
        scanner->Number("gaussianCenterDensity", scan.gaussianCenterDensity,
            SceneScannerSettings::MinGaussianCenterDensity, SceneScannerSettings::MaxGaussianCenterDensity);
    }
    return settings;
}

inline nlohmann::json SerializeRenderSettings(const RenderSettings& settings) {
    const auto& ssao = settings.ssao;
    const auto& gtao = settings.gtao;
    const auto& env = settings.environment;
    const auto& gi = settings.ssgi;
    const auto& rc = gi.rc;
    const auto& ddgi = settings.ddgi;
    const auto& fog = settings.volumetricLighting;
    const auto& bloom = settings.bloom;
    const auto& scanner = settings.sceneScanner;
    nlohmann::json value = {
        {"path", static_cast<std::uint32_t>(settings.path)}, {"vsyncEnabled", settings.vsyncEnabled},
        {"msaaSamples", settings.msaaSamples}, {"taaEnabled", settings.taaEnabled},
        {"superResolution", static_cast<std::uint32_t>(settings.superResolution)}, {"taaHistoryWeight", settings.taaHistoryWeight},
        {"shadowMapResolution", settings.shadowMapResolution},
        {"iblEnabled", settings.iblEnabled}, {"giEnabled", settings.giEnabled}, {"bloomEnabled", settings.bloomEnabled},
        {"ssrEnabled", settings.ssrEnabled}, {"ssaoEnabled", settings.ssaoEnabled},
        {"ambientOcclusionMode", static_cast<std::uint32_t>(settings.ambientOcclusionMode)},
        {"ssaoHalfResolution", settings.ssaoHalfResolution},
        {"ssaoRadius", ssao.radius}, {"ssaoStrength", ssao.strength}, {"ssaoBias", ssao.bias}, {"ssaoPower", ssao.power},
        {"gtaoRadius", gtao.radius}, {"gtaoStrength", gtao.strength}, {"gtaoBias", gtao.bias},
        {"gtaoThickness", gtao.thickness}, {"gtaoMaxRadiusPixels", gtao.maxRadiusPixels},
        {"particlesEnabled", settings.particlesEnabled},
        {"frustumCullingEnabled", settings.frustumCullingEnabled}, {"frustumCullingPadding", settings.frustumCullingPadding},
        {"gpuInstancingEnabled", settings.gpuInstancingEnabled},
        {"gpuDrivenEnabled", settings.gpuDrivenEnabled},
        {"clusterStreamingEnabled", settings.clusterStreamingEnabled},
        {"clusterStreamBudgetMiB", settings.clusterStreamBudgetMiB},
        {"clusterLodEnabled", settings.clusterLodEnabled},
        {"clusterLodPixelError", settings.clusterLodPixelError},
        {"hlodEnabled", settings.hlodEnabled},
        {"hlodPixelError", settings.hlodPixelError},
        {"mosaicEnabled", settings.mosaicEnabled},
        {"bloomExposure", settings.bloomExposure}, {"bloomStrength", settings.bloomStrength},
        {"environment", {{"intensity", env.intensity}, {"diffuseIntensity", env.diffuseIntensity},
            {"specularIntensity", env.specularIntensity}, {"tint", env.tint}, {"saturation", env.saturation},
            {"rotationDegrees", env.rotationDegrees}, {"ignoreSceneOverride", env.ignoreSceneOverride}}},
        {"toneMapping", {{"acesEnabled", settings.toneMapping.acesEnabled}, {"acesCurve", settings.toneMapping.acesCurve}}},
        {"ssgi", {{"enabled", gi.enabled}, {"indirectOnly", gi.indirectOnly}, {"intensity", gi.intensity}, {"radius", gi.radius},
            {"rayCount", gi.rayCount}, {"method", static_cast<std::uint32_t>(gi.method)}, {"sliceCount", gi.sliceCount},
            {"sliceSteps", gi.sliceSteps}, {"thickness", gi.thickness},
            {"rc", {{"cascadeCount", rc.cascadeCount}, {"probeSpacing", rc.probeSpacing},
                {"baseDirections", rc.baseDirections}, {"steps", rc.steps}, {"intervalScale", rc.intervalScale},
                {"thickness", rc.thickness}, {"temporalWeight", rc.temporalWeight}}}}},
        {"ddgi", {{"enabled", ddgi.enabled}, {"indirectOnly", ddgi.indirectOnly}, {"intensity", ddgi.intensity},
            {"counts", ddgi.counts}, {"raysPerProbe", ddgi.raysPerProbe}, {"probesPerFrame", ddgi.probesPerFrame},
            {"hysteresis", ddgi.hysteresis}, {"normalBias", ddgi.normalBias}, {"visibilityPower", ddgi.visibilityPower},
            {"radianceClamp", ddgi.radianceClamp}, {"autoBounds", ddgi.autoBounds}, {"center", ddgi.center}, {"size", ddgi.size},
            {"adaptLargeScenes", ddgi.adaptLargeScenes},
            {"relocation", ddgi.relocation}, {"classification", ddgi.classification}, {"multiBounce", ddgi.multiBounce},
            {"feedback", ddgi.feedback}, {"clearance", ddgi.clearance}, {"nearField", ddgi.nearField},
            {"nearScale", ddgi.nearScale}, {"nearBudget", ddgi.nearBudget}, {"fastResponse", ddgi.fastResponse},
            {"adaptiveUpdates", ddgi.adaptiveUpdates}, {"convergenceThreshold", ddgi.convergenceThreshold},
            {"rapidRelight", ddgi.rapidRelight}, {"skyMode", static_cast<std::uint32_t>(ddgi.skyMode)},
            {"skyIntensity", ddgi.skyIntensity}, {"skyContribution", ddgi.skyContribution},
            {"skyRadianceClamp", ddgi.skyRadianceClamp}}},
        {"volumetricLighting", {{"enabled", fog.enabled}, {"density", fog.density}, {"scatteringStrength", fog.scatteringStrength},
            {"anisotropy", fog.anisotropy}, {"maxDistance", fog.maxDistance}, {"stepCount", fog.stepCount}}},
        {"bloom", {{"threshold", bloom.threshold}, {"softKnee", bloom.softKnee}, {"spread", bloom.spread}, {"clamp", bloom.clamp}}},
        {"sceneScanner", {{"gaussianSampleCount", scanner.gaussianSampleCount},
            {"restrictedMinRadiusPixels", scanner.restrictedMinRadiusPixels},
            {"gaussianScanTemplate", static_cast<std::uint32_t>(scanner.gaussianScanTemplate)},
            {"gaussianCenterDensity", scanner.gaussianCenterDensity}}}
    };
    if (settings.rayAlphaTest) value["rayAlphaTest"] = true;
    // Save authored controls separately from the resolved DDGI/SSGI presets.
    // Unmodified legacy scenes retain their original document shape.
    auto lighting = settings.giLighting;
    lighting.debugView = GiDebugView::Off;
    if (lighting != GiLightingSettings{}) {
        value["giLighting"] = {
            {"mode", static_cast<std::uint32_t>(lighting.mode)}, {"quality", static_cast<std::uint32_t>(lighting.quality)},
            {"intensity", lighting.intensity}, {"skyIntensity", lighting.skyIntensity}, {"multiBounce", lighting.multiBounce}
        };
    }
    auto contacts = settings.contactShadows;
    contacts.showMask = false;
    if (contacts != ContactShadowSettings{}) {
        value["contactShadows"] = {
            {"mode", static_cast<std::uint32_t>(contacts.mode)}, {"rayLength", contacts.rayLength},
            {"maxDistance", contacts.maxDistance}, {"strength", contacts.strength}, {"normalBias", contacts.normalBias},
            {"halfResolution", contacts.halfResolution}, {"skinned", contacts.skinned}
        };
    }
    auto reflections = settings.reflections;
    reflections.debug = ReflectionDebug::Off;
    if (reflections != ReflectionSettings{}) {
        value["reflections"] = {
            {"mode", static_cast<std::uint32_t>(reflections.mode)}, {"halfResolution", reflections.halfResolution},
            {"maxRoughness", reflections.maxRoughness}, {"maxDistance", reflections.maxDistance},
            {"strength", reflections.strength}
        };
        const ReflectionSettings defaults{};
        auto& json = value["reflections"];
        // Avoid rewriting legacy snapshots with a block of unused defaults.
        if (reflections.technique != defaults.technique) json["technique"] = static_cast<std::uint32_t>(reflections.technique);
        if (reflections.material != defaults.material) json["material"] = static_cast<std::uint32_t>(reflections.material);
        if (reflections.normalMaps != defaults.normalMaps) json["normalMaps"] = reflections.normalMaps;
        if (reflections.alphaTest != defaults.alphaTest) json["alphaTest"] = reflections.alphaTest;
        if (reflections.temporal != defaults.temporal) json["temporal"] = reflections.temporal;
        if (reflections.spatial != defaults.spatial) json["spatial"] = reflections.spatial;
        if (reflections.historyFrames != defaults.historyFrames) json["historyFrames"] = reflections.historyFrames;
        if (reflections.hybridSteps != defaults.hybridSteps) json["hybridSteps"] = reflections.hybridSteps;
        if (reflections.mirrorRoughness != defaults.mirrorRoughness) json["mirrorRoughness"] = reflections.mirrorRoughness;
        if (reflections.spatialStrength != defaults.spatialStrength) json["spatialStrength"] = reflections.spatialStrength;
        if (reflections.stableHistory != defaults.stableHistory) json["stableHistory"] = reflections.stableHistory;
        if (reflections.historySigma != defaults.historySigma) json["historySigma"] = reflections.historySigma;
        if (reflections.motionResponse != defaults.motionResponse) json["motionResponse"] = reflections.motionResponse;
        if (reflections.screenStability != defaults.screenStability) json["screenStability"] = reflections.screenStability;
        if (reflections.skinned != defaults.skinned) json["skinned"] = reflections.skinned;
        if (reflections.skinnedBudget != defaults.skinnedBudget) json["skinnedBudget"] = reflections.skinnedBudget;
        if (reflections.refitTlas != defaults.refitTlas) json["refitTlas"] = reflections.refitTlas;
    }
    if (ddgi.skinnedOcclusion) value["ddgi"]["skinnedOcclusion"] = true;
    if (ddgi.skinnedBounce) value["ddgi"]["skinnedBounce"] = true;
    if (ddgi.skinnedRadius != DdgiSettings{}.skinnedRadius) value["ddgi"]["skinnedRadius"] = ddgi.skinnedRadius;
    if (ddgi.skinnedResponse != DdgiSettings{}.skinnedResponse) value["ddgi"]["skinnedResponse"] = ddgi.skinnedResponse;
    if (ddgi.viewBias != 0.0f) value["ddgi"]["viewBias"] = ddgi.viewBias;
    if (settings.independentEmitters) value["independentEmitters"] = true;
    // An untouched, disabled sampler stays sparse. Preserve a disabled
    // Legacy/v1/v2 choice with explicit false so it survives a reload.
    if (settings.independentEmitters || !settings.unifiedDi || !settings.adaptiveUnifiedDi ||
        !settings.enhancedEmitterDi || !settings.stableEmitterDi) {
        if (settings.unifiedDi || !settings.independentEmitters) value["unifiedDi"] = settings.unifiedDi;
        if (settings.adaptiveUnifiedDi) value["adaptiveUnifiedDi"] = true;
        if (settings.enhancedEmitterDi) value["enhancedEmitterDi"] = true;
        if (settings.stableEmitterDi) value["stableEmitterDi"] = true;
    }
    if (settings.localLightShare != 0.5f) value["localLightShare"] = std::clamp(settings.localLightShare, 0.1f, 0.9f);
    if (settings.diImportance != 0.85f) value["diImportance"] = std::clamp(settings.diImportance, 0.f, 1.f);
    if (settings.diStability != 0.8f) value["diStability"] = std::clamp(settings.diStability, 0.f, 1.f);
    if (settings.diVisibilityBudget != 2) value["diVisibilityBudget"] = std::clamp(settings.diVisibilityBudget, 1, 4);
    if (settings.emitterRange != 1.35f) value["emitterRange"] = std::clamp(settings.emitterRange, 0.5f, 2.f);
    if (settings.emitterDirection != 0.65f) value["emitterDirection"] = std::clamp(settings.emitterDirection, 0.f, 1.f);
    if (settings.emitterSpecular != 0.7f) value["emitterSpecular"] = std::clamp(settings.emitterSpecular, 0.f, 2.f);
    if (settings.emitterRoughness != 0.18f) value["emitterRoughness"] = std::clamp(settings.emitterRoughness, 0.06f, 0.6f);
    if (settings.emitterCalibration != 0.5f) value["emitterCalibration"] = std::clamp(settings.emitterCalibration, 0.f, 1.f);
    if (settings.emitterSpecularImportance != 0.8f)
        value["emitterSpecularImportance"] = std::clamp(settings.emitterSpecularImportance, 0.f, 1.f);
    if (settings.emitterSpecularHistory != 32)
        value["emitterSpecularHistory"] = std::clamp(settings.emitterSpecularHistory, 1, 64);
    if (settings.emitterSpecularResponse != 0.8f)
        value["emitterSpecularResponse"] = std::clamp(settings.emitterSpecularResponse, 0.f, 1.f);
    if (settings.emitterIntensity != 1.f) value["emitterIntensity"] = settings.emitterIntensity;
    // Persist the pair for overrides so explicit hard shadows and disabling
    // visibility survive a round trip even when the other field is default.
    if (!settings.localSpecularVisibility || settings.localVisibilityMode != RenderSettings::kDefaultLocalVisibilityMode) {
        value["localSpecularVisibility"] = settings.localSpecularVisibility;
        value["localVisibilityMode"] = std::clamp(settings.localVisibilityMode, 0, 3);
    }
    if (settings.localVisibilityDistance != 32.f)
        value["localVisibilityDistance"] = std::clamp(settings.localVisibilityDistance, 1.f, 150.f);
    if (settings.localVisibilityReuse != .85f)
        value["localVisibilityReuse"] = std::clamp(settings.localVisibilityReuse, 0.f, 1.f);
    if (settings.localLightRadius != .08f)
        value["localLightRadius"] = std::clamp(settings.localLightRadius, 0.f, 1.f);
    if (settings.localPenumbraAngle != .6f)
        value["localPenumbraAngle"] = std::clamp(settings.localPenumbraAngle, 0.f, 3.f);
    if (!settings.localPenumbraRefine)
        value["localPenumbraRefine"] = false;
    if (settings.localVisibilityBudget != 2)
        value["localVisibilityBudget"] = std::clamp(settings.localVisibilityBudget, 1, 4);
    if (ddgi.emitterPolicy != DdgiEmitterPolicy::Auto)
        value["ddgi"]["emitterPolicy"] = static_cast<std::uint32_t>(ddgi.emitterPolicy);
    if (ddgi.restirDi) value["ddgi"]["restirDi"] = true;
    if (ddgi.restirV2) value["ddgi"]["restirV2"] = true;
    if (!ddgi.restirAdaptive) value["ddgi"]["restirAdaptive"] = false;
    if (ddgi.restirCandidates != DdgiSettings{}.restirCandidates) value["ddgi"]["restirCandidates"] = ddgi.restirCandidates;
    if (ddgi.restirMinCandidates != DdgiSettings{}.restirMinCandidates) value["ddgi"]["restirMinCandidates"] = ddgi.restirMinCandidates;
    if (ddgi.restirCorrection != DdgiSettings{}.restirCorrection) value["ddgi"]["restirCorrection"] = ddgi.restirCorrection;
    if (ddgi.restirRecovery != DdgiSettings{}.restirRecovery) value["ddgi"]["restirRecovery"] = ddgi.restirRecovery;
    if (ddgi.restirHistory != DdgiSettings{}.restirHistory) value["ddgi"]["restirHistory"] = ddgi.restirHistory;
    if (ddgi.restirNeighbors != DdgiSettings{}.restirNeighbors) value["ddgi"]["restirNeighbors"] = ddgi.restirNeighbors;
    if (ddgi.restirRadius != DdgiSettings{}.restirRadius) value["ddgi"]["restirRadius"] = ddgi.restirRadius;
    if (ddgi.schedule != DdgiSchedule::RoundRobin)
        value["ddgi"]["schedule"] = static_cast<std::uint32_t>(ddgi.schedule);
    if (ddgi.localBudget != DdgiSettings{}.localBudget) value["ddgi"]["localBudget"] = ddgi.localBudget;
    if (ddgi.localRadius != DdgiSettings{}.localRadius) value["ddgi"]["localRadius"] = ddgi.localRadius;
    auto savedRtgi = settings.rtgi;
    savedRtgi.debug = RtgiDebug::Off;
    savedRtgi.bounceView = RtgiBounceView::Combined;
    savedRtgi.cacheOnly = false;
    savedRtgi.cachePreviewEv = RtgiSettings{}.cachePreviewEv;
    if (const auto& r = savedRtgi; r != RtgiSettings{}) {
        value["rtgi"] = {
            {"enabled", r.enabled}, {"fallback", r.fallback}, {"halfResolution", r.halfResolution},
            {"sunShadows", r.sunShadows}, {"samples", r.samples}, {"maxDistance", r.maxDistance},
            {"normalBias", r.normalBias}, {"radianceClamp", r.radianceClamp}, {"historyWeight", r.historyWeight}
        };
        auto& block = value["rtgi"];
        const RtgiSettings defaults;
        if (r.geometryUpsampling != defaults.geometryUpsampling) block["geometryUpsampling"] = r.geometryUpsampling;
        if (r.planeTolerance != defaults.planeTolerance) block["planeTolerance"] = r.planeTolerance;
        if (r.upsampleNormalThreshold != defaults.upsampleNormalThreshold) block["upsampleNormalThreshold"] = r.upsampleNormalThreshold;
        if (r.technique != defaults.technique) block["technique"] = static_cast<std::uint32_t>(r.technique);
        if (r.varianceStrength != defaults.varianceStrength) block["varianceStrength"] = r.varianceStrength;
        if (r.sampleEmitters != defaults.sampleEmitters) block["sampleEmitters"] = r.sampleEmitters;
        if (r.emitterCandidates != defaults.emitterCandidates) block["emitterCandidates"] = r.emitterCandidates;
        if (r.emitterRate != defaults.emitterRate) block["emitterRate"] = r.emitterRate;
        if (r.skinnedOcclusion != defaults.skinnedOcclusion) block["skinnedOcclusion"] = r.skinnedOcclusion;
        if (r.skinnedBounce != defaults.skinnedBounce) block["skinnedBounce"] = r.skinnedBounce;
        if (r.poseResponse != defaults.poseResponse) block["poseResponse"] = r.poseResponse;
        if (r.adaptive != defaults.adaptive) block["adaptive"] = r.adaptive;
        if (r.stableRate != defaults.stableRate) block["stableRate"] = r.stableRate;
        if (r.noiseThreshold != defaults.noiseThreshold) block["noiseThreshold"] = r.noiseThreshold;
        if (r.ddgiCache != defaults.ddgiCache) block["ddgiCache"] = r.ddgiCache;
        if (r.cacheStrength != defaults.cacheStrength) block["cacheStrength"] = r.cacheStrength;
        if (r.cacheProbesPerFrame != defaults.cacheProbesPerFrame) block["cacheProbesPerFrame"] = r.cacheProbesPerFrame;
        if (r.cacheRaysPerProbe != defaults.cacheRaysPerProbe) block["cacheRaysPerProbe"] = r.cacheRaysPerProbe;
        if (r.cacheFeedback != defaults.cacheFeedback) block["cacheFeedback"] = r.cacheFeedback;
        if (r.hybridBounce != defaults.hybridBounce) block["hybridBounce"] = r.hybridBounce;
        if (r.secondBounceBudget != defaults.secondBounceBudget) block["secondBounceBudget"] = r.secondBounceBudget;
        if (r.secondBounceHistory != defaults.secondBounceHistory) block["secondBounceHistory"] = r.secondBounceHistory;
        if (r.secondBounceGain != defaults.secondBounceGain) block["secondBounceGain"] = r.secondBounceGain;
    }
    // Leave the original document shape unchanged for legacy environments.
    if (env.backgroundEv != 0.0f) value["environment"]["backgroundEv"] = env.backgroundEv;
    if (!env.skyboxAsset.empty()) value["environment"]["skyboxAsset"] = env.skyboxAsset;
    if (const auto& s = env.sun; s != SunSettings{}) {
        value["environment"]["sun"] = {
            {"diskEnabled", s.diskEnabled}, {"diameterDegrees", s.diameterDegrees},
            {"diskIntensity", s.diskIntensity}, {"haloIntensity", s.haloIntensity},
            {"lensFlareEnabled", s.lensFlareEnabled}, {"flareIntensity", s.flareIntensity},
            {"ghostIntensity", s.ghostIntensity}, {"streakIntensity", s.streakIntensity}
        };
    }
    // Retain authored sun and weather settings when the user switches back to an image.
    if (const auto& a = env.atmosphere; a != AtmosphereSettings{}) {
        value["environment"]["atmosphere"] = {
            {"enabled", a.enabled}, {"useTimeOfDay", a.useTimeOfDay}, {"animateTime", a.animateTime},
            {"clouds", a.clouds}, {"timeHours", a.timeHours}, {"dayLengthSeconds", a.dayLengthSeconds},
            {"latitude", a.latitude}, {"northDegrees", a.northDegrees}, {"dayOfYear", a.dayOfYear},
            {"sunIntensity", a.sunIntensity}, {"rayleigh", a.rayleigh}, {"mie", a.mie}, {"ozone", a.ozone},
            {"cloudCoverage", a.cloudCoverage}, {"cloudDensity", a.cloudDensity}, {"cloudHeight", a.cloudHeight},
            {"windSpeed", a.windSpeed}, {"windDegrees", a.windDegrees}, {"cloudShadow", a.cloudShadow}
        };
        if (a.overrideCycleSpeed || a.overrideDayLengthSeconds != AtmosphereSettings{}.overrideDayLengthSeconds) {
            auto& atmosphere = value["environment"]["atmosphere"];
            atmosphere["overrideCycleSpeed"] = a.overrideCycleSpeed;
            atmosphere["overrideDayLengthSeconds"] = a.overrideDayLengthSeconds;
        }
    }
    // Keep the original SSGI document shape for scenes using all legacy defaults.
    constexpr ScreenSpaceGiSettings defaults{};
    if (gi.skyMode != defaults.skyMode || gi.skyIntensity != defaults.skyIntensity ||
        gi.skyContribution != defaults.skyContribution) {
        auto& ssgi = value["ssgi"];
        ssgi["skyMode"] = static_cast<std::uint32_t>(gi.skyMode);
        ssgi["skyIntensity"] = gi.skyIntensity;
        ssgi["skyContribution"] = gi.skyContribution;
    }
    const auto& pt = settings.pathTracing;
    constexpr PathTracingSettings ptDefaults{};
    if (settings.path == RenderPath::PathTracing || pt.maxBounces != ptDefaults.maxBounces ||
        pt.samplesPerFrame != ptDefaults.samplesPerFrame || pt.targetSamples != ptDefaults.targetSamples) {
        value["pathTracing"] = {{"maxBounces", pt.maxBounces}, {"samplesPerFrame", pt.samplesPerFrame},
            {"targetSamples", pt.targetSamples}};
    }
    if (pt.mode != ptDefaults.mode) value["pathTracing"]["mode"] = static_cast<uint32_t>(pt.mode);
    (void)DeserializeRenderSettings(value);
    return value;
}

inline std::optional<RenderSettings> ReadSceneRenderSettings(const nlohmann::json& document) {
    const auto it = document.find(kSceneRenderSettings);
    if (it == document.end()) return std::nullopt;
    return DeserializeRenderSettings(*it);
}

} // namespace engine

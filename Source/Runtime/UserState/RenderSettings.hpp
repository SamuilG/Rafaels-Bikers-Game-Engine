#pragma once
#include <cstdint>
#include <optional>
#include <array>
#include "FramePerformance.hpp"
#include "ModelResourceStatistics.hpp"

namespace engine {
enum class RenderPath : uint32_t { Forward, Deferred };
enum class SuperResolution : uint32_t { Off, DlssQuality };
struct EnvironmentLightingSettings {
    float intensity = 1.0f;
    float diffuseIntensity = 0.42f;
    float specularIntensity = 0.12f;
    std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
    float saturation = 1.0f;
    float rotationDegrees = 0.0f;
    bool ignoreSceneOverride = false;
    bool operator==(const EnvironmentLightingSettings&) const = default;
};
struct ToneMappingSettings {
    bool acesEnabled = true;
    std::array<float, 5> acesCurve{2.51f, 0.03f, 2.43f, 0.59f, 0.14f};
    bool operator==(const ToneMappingSettings&) const = default;
};
struct BloomSettings {
    float threshold = 0.37f; // Scene-linear HDR peak.
    float softKnee = 0.84f; // Fraction of the threshold.
    float spread = 0.87f;
    float clamp = 5.0f; // Maximum HDR peak entering the blur.
    bool operator==(const BloomSettings&) const = default;
};
enum class ScreenSpaceGiMethod : uint32_t { VisibilitySlices, RayMarch };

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
    bool operator==(const ScreenSpaceGiSettings&) const = default;
};
struct RenderSettings {
    RenderPath path = RenderPath::Deferred;
    bool vsyncEnabled = false; // Requests display synchronization; actual mode is a capability.
    uint32_t msaaSamples = 1; // 1 disables MSAA; supported choices are published by the renderer.
    bool taaEnabled = false;
    SuperResolution superResolution = SuperResolution::Off;
    float taaHistoryWeight = 0.9f;
    bool iblEnabled = true;
    EnvironmentLightingSettings environment;
    ToneMappingSettings toneMapping;
    ScreenSpaceGiSettings ssgi;
    bool bloomEnabled = true;
    BloomSettings bloom;
    bool ssrEnabled = true;
    bool ssaoEnabled = true;
    bool particlesEnabled = true; // Shared simulation/rendering switch.
    bool frustumCullingEnabled = false; //frustum culling
    float frustumCullingPadding = 0.5f; // new frustum culling
    bool  lodEnabled = true;    // distance-based LOD selection
    bool mosaicEnabled = false; // key 5 toggle
    float bloomExposure = 4.5f;      // 合成阶段曝光（传给 composite shader）。
    float bloomStrength = 3.63f;
    bool operator==(const RenderSettings&) const = default;
};
inline bool UsesScreenSpaceGi(const RenderSettings& settings) {
    return settings.path == RenderPath::Deferred && settings.ssgi.enabled;
}
inline uint32_t RequestedSceneSamples(const RenderSettings& settings) {
    return settings.path == RenderPath::Deferred ? 1u : settings.msaaSamples;
}
struct RenderCapabilities {
    uint32_t msaaSampleCounts = 1; // Bit mask of supported sample counts (1, 2, 4, 8).
    uint32_t activeMsaaSamples = 1;
    bool gpuTimestampsSupported = false;
    uint32_t activePresentMode = 2; // VkPresentModeKHR numeric value, without a Vulkan dependency.
    bool vsyncFallback = false; // Requested unlimited presentation is unavailable.
    bool wireframeSupported = false; // Set from the active Vulkan device; read-only in the UI.
    bool dlssAvailable = false;
    bool dlssActive = false;
    const char* dlssStatus = "DLSS capability is being checked";
};
struct RenderStatistics {
    FramePerformanceStatistics performance;
    ModelResourceStatistics modelResources;
    float frustumCullingOffFps = 0.0f; //off frustum culling fps
    float frustumCullingOnFps = 0.0f; // On frustum culling fps
    uint32_t frustumCullingTotalCandidates = 0; // new frustum culling
    uint32_t frustumCullingVisibleCandidates = 0; // new frustum culling
};
// A level may override its environment without changing the user preference.
struct RenderOverrides {
    std::optional<bool> iblEnabled;
    bool IblEnabled(const RenderSettings& settings) const {
        return settings.environment.ignoreSceneOverride ? settings.iblEnabled : iblEnabled.value_or(settings.iblEnabled);
    }
};
}

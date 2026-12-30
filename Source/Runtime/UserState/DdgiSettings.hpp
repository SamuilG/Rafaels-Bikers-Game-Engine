#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace engine {

enum class DdgiSkyMode : std::uint32_t { LegacyIbl, Ddgi };
enum class DdgiSchedule : std::uint32_t { RoundRobin, LocalPriority };
enum class DdgiEmitterPolicy : std::uint32_t { Auto = 0, On = 1, Off = 2 };

// Shared selectors for both diffuse backends. These values also select
// the debug output in the two composite shaders.
enum class GiDebugView : std::uint32_t { Off, Indirect, Sky, Visibility, Gains };

struct DdgiSettings {
    static constexpr int kMinCount = 2, kMaxCount = 32;
    static constexpr int kMinRays = 32, kMaxRays = 128;
    static constexpr int kMinBudget = 16, kMaxBudget = 1024;
    static constexpr float kMaxIntensity = 8.0f;
    static constexpr float kMaxHysteresis = 0.99f;
    static constexpr float kMaxNormalBias = 0.5f;
    static constexpr float kMaxViewBias = 0.5f;
    static constexpr float kMinVisibilityPower = 1.0f, kMaxVisibilityPower = 6.0f;
    static constexpr float kMinRadianceClamp = 0.1f, kMaxRadianceClamp = 100.0f;
    static constexpr float kMinSize = 0.1f, kMaxSize = 10000.0f;
    static constexpr float kMaxFeedback = 0.85f;
    static constexpr float kMinClearance = 0.02f, kMaxClearance = 0.35f;
    static constexpr float kMinNearScale = 0.20f, kMaxNearScale = 0.80f;
    static constexpr float kMinNearBudget = 0.20f, kMaxNearBudget = 0.80f;
    static constexpr float kMinLocalBudget = 0.05f, kMaxLocalBudget = 0.75f;
    static constexpr float kMinLocalRadius = 1.f, kMaxLocalRadius = 4.f;
    static constexpr float kMinSkinRadius = 0.5f, kMaxSkinRadius = 4.f;
    static constexpr float kMinConvergence = 0.001f, kMaxConvergence = 0.10f;
    static constexpr int kMinRestirCandidates = 1, kMaxRestirCandidates = 32;

    bool enabled = false;
    bool indirectOnly = false;
    float intensity = 1.0f;
    std::array<int, 3> counts{16, 8, 12};
    int raysPerProbe = 64;
    int probesPerFrame = 256;
    DdgiSchedule schedule = DdgiSchedule::RoundRobin;
    float localBudget = 0.25f; // Fraction of each layer's existing budget.
    float localRadius = 1.5f;  // Padding in probe cells around each endpoint.
    bool skinnedOcclusion = false; // Light visibility, independent of reflections and contact shadows.
    bool skinnedBounce = false;    // Also let primary probe rays hit animated surfaces.
    float skinnedRadius = 1.25f;   // Padding around each pose, in cells.
    float skinnedResponse = 0.65f; // Local rejection of old radiance when visibility changes.
    float hysteresis = 0.90f;
    float normalBias = 0.20f; // Fraction of probe spacing.
    float viewBias = 0.0f; // Fraction of probe spacing, toward the camera at visible receivers.
    float visibilityPower = 3.0f;
    float radianceClamp = 12.0f;
    bool autoBounds = true;
    bool adaptLargeScenes = true;
    std::array<float, 3> center{0.0f, 4.0f, 0.0f};
    std::array<float, 3> size{24.0f, 10.0f, 20.0f};
    bool relocation = true;
    bool classification = true;
    bool multiBounce = true;
    float feedback = 0.50f;
    float clearance = 0.12f; // Fraction of the smallest spacing along any grid axis.
    bool nearField = false;
    float nearScale = 0.50f; // Near-grid spacing relative to the fixed grid.
    float nearBudget = 0.50f; // Share of probesPerFrame assigned to the near grid.
    bool fastResponse = true;
    bool adaptiveUpdates = true;
    float convergenceThreshold = 0.025f; // Mean relative change, displayed as a percentage.
    bool rapidRelight = true;
    DdgiSkyMode skyMode = DdgiSkyMode::LegacyIbl;
    float skyIntensity = 1.0f; // Multiplier on global and diffuse environment strength.
    float skyContribution = 1.0f; // Diffuse sky blend from legacy IBL to probes.
    float skyRadianceClamp = 10.0f;
    // Transient viewport diagnostics.
    bool skyOnly = false;
    bool skyOcclusion = false;
    bool showProbes = false;
    bool showInactive = false;
    bool showLocalUpdates = false;
    // Visible-surface sampling of static emitters in standalone DDGI.
    DdgiEmitterPolicy emitterPolicy = DdgiEmitterPolicy::Auto;
    bool restirDi = false;
    bool restirV2 = false; // Only selects DI 2 when restirDi is enabled.
    bool restirAdaptive = true;
    int restirCandidates = kMaxRestirCandidates;
    int restirMinCandidates = 8; // The GPU caps this at restirCandidates without changing the saved value.
    float restirCorrection = 1.f;
    float restirRecovery = 1.f;
    int restirHistory = 24; // Frames; zero disables temporal reuse.
    int restirNeighbors = 4; // Zero disables spatial reuse.
    float restirRadius = 2.f; // Downsampled grid steps.
    // Set only on the resolved, per-frame copy of the settings.
    bool unifiedLighting = false;
    GiDebugView unifiedView = GiDebugView::Off;

    bool UsesExplicitEmitters(bool largeScene) const {
        if (emitterPolicy == DdgiEmitterPolicy::Auto) return largeScene || restirDi;
        return emitterPolicy == DdgiEmitterPolicy::On;
    }

    bool ShowLocalUpdates() const { return schedule == DdgiSchedule::LocalPriority && showLocalUpdates; }

    // Matches the DDGI composite shader's view selector.
    std::uint32_t DebugView() const {
        if (unifiedLighting) return static_cast<std::uint32_t>(unifiedView);
        if (skyMode == DdgiSkyMode::Ddgi) {
            if (skyOcclusion) return 3u;
            if (skyOnly) return 2u;
        }
        return indirectOnly ? 1u : 0u;
    }

    bool operator==(const DdgiSettings&) const = default;
};

struct DdgiStatus {
    bool active{};
    bool largeScene{};
    std::uint32_t emitterCount{};
    std::uint32_t pointCount{}, spotCount{};
    bool unifiedActive{};
    std::uint32_t localVisibilityMask{}; // Original main-view light slots selected for shared RT visibility.
    std::uint32_t localVisibilityQuality{}; // Same packed reuse / radius as the main view.
    std::uint32_t localPenumbra{}; // Packed budget, zero for the original disk.
    bool restirActive{}, restirFallback{}, restirHistoryValid{};
    std::uint64_t restirBytes{};
    std::array<float, 3> spacing{}, nearSpacing{};
    std::uint32_t probeCount{}, updated{}, valid{}, rayCount{};
    // Completed slot, including the last active frames retired during sleep.
    std::uint32_t retiredRayCount{};
    std::uint32_t nearCount{}, nearValid{}, nearUpdated{}, scrolled{}; // Subset of the totals above.
    // CPU scheduling statistics for this submission. GPU ray counts lag by the frame fence.
    std::uint32_t prioritized{}, localUpdated{}, localPending{}, oldestPending{}, placementChecks{};
    std::uint32_t fixedCursor{}, nearCursor{};
    std::uint32_t skinnedDraws{}, skinnedUpdated{};
    bool skinnedChanged{}, skinnedFallback{};
    float scheduleUs{};
    bool fullPlacement{};
    bool responding{};
    bool sleeping{}, driftReady{};
    float drift{};
    std::uint32_t relocated{}, inactive{}, placementRays{};
    bool statsReady{}; // GPU counters are available after the frame fence signals.
    std::uint64_t bytes{};
    std::string message;
};

} // namespace engine

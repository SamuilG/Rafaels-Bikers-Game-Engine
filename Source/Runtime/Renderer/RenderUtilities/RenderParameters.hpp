#pragma once
#include "../../UserState/RenderSettings.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

namespace glsl {
struct EnvironmentParameters {
    glm::vec4 scalesRotation{1.0f, 1.0f, 1.0f, 0.0f};
    glm::vec4 tintSaturation{1.0f};
};
struct CompositeParameters {
    float exposure = 1.0f;
    float bloomStrength = 1.2f;
    float editorBackdrop = 0.0f;
    float srgbOutput = 1.0f;
    glm::vec4 acesCurve{2.51f, 0.03f, 2.43f, 0.59f};
    glm::vec4 acesOptions{0.14f, 1.0f, 0.0f, 0.0f};
};
struct CameraPostParameters {
    float speedFactor = 0.0f;
    float deathFactor = 0.0f;
    float portalStrength = 0.0f;
    float portalTime = 0.0f;
    float srgbOutput = 1.0f;
    float highSpeedPortalGrade = 0.0f;
    float portalSurfaceGrade = 0.0f;
    float portalHistoryWeight = 0.0f;
    alignas(16) glm::mat4 waveWorldFromClip{1.0f};
    glm::vec4 waveOriginRadius{0.0f};
    glm::vec4 waveShape{0.0f};
};
// The volume lens uses the camera post pass's existing color/depth inputs.
struct FocusVolumeParameters {
    glm::mat4 worldFromClip{1.0f};
    glm::vec4 centerAndStrength{0.0f};
    glm::vec4 radiiAndYaw{1.0f,1.0f,1.0f,0.0f};
    glm::vec4 apexAndBlend{0.0f};
    glm::vec4 coneVectorAndSrgb{0.0f}; // axis scaled by length in metres
};
struct RestrictedVisionParameters {
    glm::mat4 worldFromClip{1.0f};
    glm::vec4 playerPositionAndSrgbOutput{0.0f, 0.0f, 0.0f, 1.0f};
    glm::vec4 headlight{0.0f}; // Exposure, enabled, input UV correction (xy).
    glm::vec4 acesCurve{0.0f};
    glm::vec4 acesOptions{0.0f};
};
struct TerrainScanFrustum {
    glm::mat4 viewFromWorld{1.0f};
    glm::vec4 tanHalfFovAndClip{0.0f, 0.0f, 1.0f, 0.0f}; // Empty near/far interval until a scanner exists.
};
struct ScanDroneParameters {
    glm::mat4 clipFromDrone;
    glm::vec4 eyeAndTime;        // Rider eye in drone space, simulation seconds.
    glm::vec4 viewportAndModes;  // Width, height, restricted, sRGB attachment.
    glm::vec4 lensAndScale;      // tan(half FOV) xy, near, visual model scale.
    glm::vec4 upAndDepth;        // World up in drone space, rider projection B.
};
static_assert(sizeof(ScanDroneParameters) == 128);
struct RestrictedViewSnapshotParameters {
    glm::mat4 clipFromWorld{0.0f};
    glm::vec4 depthMapping{0.0f}; // Perspective depth = x + y / clip.w. zw offset to the unjittered scan NDC.
    glm::vec4 originAndRange{0.0f};
};
struct PortalGroundParameters {
    glm::mat4 viewProjection;
    glm::vec4 originRadius;
    glm::vec4 shape;
    glm::vec4 grid;
    glm::vec4 baseColorFactor;
};
struct PortalWaveSurfaceParameters {
    glm::mat4 worldFromClip;
    glm::vec4 originRadius;
    glm::vec4 shape;
    glm::vec4 clipPlane;
    glm::vec4 viewport;
};
struct PortalGroundMaterialMapping {
    glm::vec4 uAndSlab;
    glm::vec4 v;
};
struct CheckpointWaveParameters {
    glm::vec4 centerAndRadius{0.0f}; // Frozen origin, outward travel modulo two spiral pitches
    glm::vec4 shape{0.0f}; // Width, amplitude, initial fade, signed handedness blend

    // Placement needs the mesh mask even before the first twist.
    bool Active() const { return shape.y > 0.0f; }
};

inline constexpr std::size_t kCheckpointDustHistorySize = 32;
struct alignas(16) CheckpointDustMotion {
    glm::vec4 timing{0.0f}; // Elapsed seconds, model radius, sample interval, latest sample time
    std::array<glm::vec4, kCheckpointDustHistorySize> history{}; // Travel, width, effective strength, handedness
};
// Bone indices occupy the low bits of the existing 128-byte mesh push constants.
inline constexpr std::uint32_t kCheckpointWaveDrawBit = 0x80000000u;
inline constexpr std::uint32_t kCheckpointMarkerDrawBit = 0x40000000u;
inline constexpr std::uint32_t kCheckpointParticleDrawBit = 0x20000000u;
static_assert(sizeof(EnvironmentParameters) == 32);
static_assert(sizeof(CompositeParameters) == 48);
static_assert(offsetof(CameraPostParameters, highSpeedPortalGrade) == 20);
static_assert(offsetof(CameraPostParameters, portalSurfaceGrade) == 24);
static_assert(offsetof(CameraPostParameters, portalHistoryWeight) == 28);
static_assert(offsetof(CameraPostParameters, waveWorldFromClip) == 32);
static_assert(sizeof(CameraPostParameters) == 128);
static_assert(sizeof(FocusVolumeParameters) == sizeof(CameraPostParameters));
static_assert(offsetof(RestrictedVisionParameters, playerPositionAndSrgbOutput) == 64 &&
    offsetof(RestrictedVisionParameters, headlight) == 80 && sizeof(RestrictedVisionParameters) == 128);
static_assert(offsetof(TerrainScanFrustum, tanHalfFovAndClip) == 64 && sizeof(TerrainScanFrustum) == 80);
static_assert(offsetof(RestrictedViewSnapshotParameters, depthMapping) == 64 &&
    offsetof(RestrictedViewSnapshotParameters, originAndRange) == 80 && sizeof(RestrictedViewSnapshotParameters) == 96);
static_assert(sizeof(PortalGroundParameters) == 128);
static_assert(sizeof(PortalWaveSurfaceParameters) == 128);
static_assert(sizeof(PortalGroundMaterialMapping) == 32);
static_assert(sizeof(CheckpointWaveParameters) == 32);
}

namespace engine {
inline glsl::EnvironmentParameters MakeEnvironmentParameters(const EnvironmentLightingSettings& settings) {
    return {
        {settings.intensity, settings.diffuseIntensity, settings.specularIntensity, glm::radians(settings.rotationDegrees)},
        {settings.tint[0], settings.tint[1], settings.tint[2], settings.saturation}
    };
}
inline glsl::CompositeParameters MakeCompositeParameters(float exposure, float bloomStrength,
    bool editorBackdrop, bool srgbOutput, const ToneMappingSettings& settings, bool screenSpaceEffectsApplied = false) {
    return {exposure, bloomStrength, editorBackdrop ? 1.0f : 0.0f, srgbOutput ? 1.0f : 0.0f,
        {settings.acesCurve[0], settings.acesCurve[1], settings.acesCurve[2], settings.acesCurve[3]},
        {settings.acesCurve[4], settings.acesEnabled ? 1.0f : 0.0f, screenSpaceEffectsApplied ? 1.0f : 0.0f, 0.0f}};
}
}

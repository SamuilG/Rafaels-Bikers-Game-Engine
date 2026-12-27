#pragma once

#include <cstdint>
#include <string>

namespace engine {

enum class ReflectionMode : std::uint32_t { Ssr, Hybrid, RayTraced };
enum class ReflectionTechnique : std::uint32_t { Legacy, Stable, Ggx };
enum class ReflectionMaterial : std::uint32_t { Proxy, Balanced, High, Native };
enum class ReflectionDebug : std::uint32_t { Off, Source, HitDistance, Raw, Filtered, History, Rejection, Skinned };

struct ReflectionSettings {
    static constexpr float kMinRoughness = 0.05f, kMaxRoughness = 0.8f;
    static constexpr float kMinDistance = 1.f, kMaxDistance = 500.f;
    static constexpr float kMaxStrength = 2.f;
    static constexpr int kMinHistory = 2, kMaxHistory = 32;
    static constexpr int kMinSteps = 16, kMaxSteps = 128;
    static constexpr int kMinSkinTriangles = 1000, kMaxSkinTriangles = 256000;
    static constexpr float kMaxMirror = 0.25f;

    ReflectionMode mode = ReflectionMode::Hybrid;
    bool halfResolution = true;
    float maxRoughness = 0.45f;
    float maxDistance = 40.f;
    float strength = 1.f;
    // Orthogonal to the source. The legacy path needs no reflection history.
    ReflectionTechnique technique = ReflectionTechnique::Ggx;
    ReflectionMaterial material = ReflectionMaterial::Balanced;
    bool normalMaps = true;
    bool alphaTest = false;
    bool temporal = true;
    bool spatial = true;
    int historyFrames = 12;
    int hybridSteps = 64;
    float mirrorRoughness = 0.08f;
    float spatialStrength = 1.f;
    // Phase 7.4 is independent of the reflection source and BRDF.
    bool skinned = false;
    int skinnedBudget = 64000;
    bool refitTlas = true;
    ReflectionDebug debug = ReflectionDebug::Off; // Transient viewport diagnostic.
    bool operator==(const ReflectionSettings&) const = default;
};

struct ReflectionStatus {
    bool active{};
    bool textured{};
    std::uint32_t textureCount{};
    std::uint64_t filterBytes{};
    std::string message;
};

} // namespace engine

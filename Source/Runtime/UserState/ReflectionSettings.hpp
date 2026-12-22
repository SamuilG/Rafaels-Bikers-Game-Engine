#pragma once

#include <cstdint>
#include <string>

namespace engine {

enum class ReflectionMode : std::uint32_t { Ssr, Hybrid, RayTraced };
enum class ReflectionDebug : std::uint32_t { Off, Source, HitDistance };

struct ReflectionSettings {
    static constexpr float kMinRoughness = 0.05f, kMaxRoughness = 0.8f;
    static constexpr float kMinDistance = 1.f, kMaxDistance = 500.f;
    static constexpr float kMaxStrength = 2.f;

    ReflectionMode mode = ReflectionMode::Ssr;
    bool halfResolution = true;
    float maxRoughness = 0.45f;
    float maxDistance = 40.f;
    float strength = 1.f;
    ReflectionDebug debug = ReflectionDebug::Off; // Transient viewport diagnostic.
    bool operator==(const ReflectionSettings&) const = default;
};

struct ReflectionStatus {
    bool active{};
    std::string message;
};

} // namespace engine

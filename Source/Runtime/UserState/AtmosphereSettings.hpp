#pragma once

namespace engine {
// The inspector and scene reader accept the same physical and authoring ranges.
namespace atmosphere_limits {
inline constexpr float kMaxHours = 24.f;
inline constexpr float kMinDayLength = 7.f, kMaxDayLength = 86400.f;
inline constexpr float kMaxLatitude = 90.f, kMaxAngle = 180.f;
inline constexpr int kMaxDayOfYear = 365;
inline constexpr float kMaxSunIntensity = 30.f;
inline constexpr float kMinRayleigh = 0.1f, kMaxRayleigh = 4.f;
inline constexpr float kMaxMie = 5.f, kMaxOzone = 3.f;
inline constexpr float kMaxCloudDensity = 4.f;
inline constexpr float kMinCloudHeight = 200.f, kMaxCloudHeight = 10000.f;
inline constexpr float kMaxWindSpeed = 150.f;
}

// Authored solar time is kept separate from the advancing render clock.
struct AtmosphereSettings {
    bool enabled = false;
    bool useTimeOfDay = false;
    bool animateTime = false;
    bool overrideCycleSpeed = false;
    bool clouds = true;
    float timeHours = 14.f;
    float dayLengthSeconds = 600.f;
    float overrideDayLengthSeconds = atmosphere_limits::kMinDayLength;
    float latitude = 53.8f;
    float northDegrees = 0.f;
    int dayOfYear = 172;
    float sunIntensity = 2.5f;
    float rayleigh = 1.f;
    float mie = 1.f;
    float ozone = 1.f;
    float cloudCoverage = 0.48f;
    float cloudDensity = 1.f;
    float cloudHeight = 1800.f;
    float windSpeed = 12.f;
    float windDegrees = 45.f;
    float cloudShadow = 0.65f;
    bool operator==(const AtmosphereSettings&) const = default;
};
} // namespace engine

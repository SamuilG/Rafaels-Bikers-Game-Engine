#pragma once
#include "../../UserState/AtmosphereSettings.hpp"
#include <glm/glm.hpp>
#include <cmath>
#include <cstddef>

namespace engine {
// Matches AtmosphereData in sky_clouds.glsl. All directions are in world space.
struct alignas(16) AtmosphereData {
    glm::vec4 sun{};        // toward sun, enabled
    glm::vec4 scattering{}; // Rayleigh, Mie, ozone, relative solar irradiance
    glm::vec4 clouds{};     // coverage, optical density, height, shadow factor
    glm::vec4 wind{};       // integrated XZ displacement in metres
};
static_assert(sizeof(AtmosphereData) == 64);

struct SkyCapture {
    AtmosphereData atmosphere;
    glm::vec4 eye{};
    bool Dynamic() const { return atmosphere.sun.w > 0.f; }
};
static_assert(sizeof(SkyCapture) == 80 && offsetof(SkyCapture, eye) == 64);

// Local solar time. +X is east, +Z north, Y up before the north heading.
inline glm::vec3 SolarDirection(const AtmosphereSettings& settings, float hour) {
    const float latitude = glm::radians(settings.latitude);
    const float declination = glm::radians(23.44f) *
        std::sin(glm::radians(360.f * (settings.dayOfYear - 81) / 365.f));
    const float angle = glm::radians((hour - 12.f) * 15.f);
    const float north = glm::radians(settings.northDegrees);
    const float meridian = std::cos(declination) * std::cos(angle);
    const float east = -std::cos(declination) * std::sin(angle);
    const float up = std::cos(latitude) * meridian + std::sin(latitude) * std::sin(declination);
    const float pole = std::cos(latitude) * std::sin(declination) - std::sin(latitude) * meridian;
    return {east * std::cos(north) + pole * std::sin(north), up,
            pole * std::cos(north) - east * std::sin(north)};
}

// Sea-level transmittance of the direct beam. Use the same exponential
// density columns and ozone shell as solarTransmission in atmosphere.glsl.
inline glm::vec3 SolarTransmission(const AtmosphereData& sky) {
    constexpr float radius = 6360.f;
    const float mu = glm::clamp(sky.sun.y, 0.f, 1.f);
    const float sin2 = 1.f - mu * mu;
    const auto column = [&](float h) {
        return 2.f * h / (mu + std::sqrt(mu * mu + 2.5464791f * h / radius * sin2));
    };
    const float t = radius * mu;
    const float ozone = std::sqrt(t*t + 32.5f * (2*radius + 32.5f)) -
                        std::sqrt(t*t + 17.5f * (2*radius + 17.5f));
    const glm::vec3 optical = glm::vec3(.005802f, .013558f, .0331f) * (column(8.f) * sky.scattering.x) +
        .00444f * column(1.2f) * sky.scattering.y +
        glm::vec3(.00065f, .001881f, .000085f) * (ozone * sky.scattering.z);
    return glm::exp(-optical);
}

struct AtmosphereClock {
    double hour{};
    glm::dvec2 wind{};
    float startHour{-1.f};
    bool advancing{}, playing{};

    SkyCapture Advance(const AtmosphereSettings& settings, float dt, glm::vec3 towardSun,
                       glm::vec3 eye, bool inPlay) {
        if (!settings.enabled) { *this = {}; return {}; }
        if (playing != inPlay) { *this = {}; playing = inPlay; }
        advancing = settings.useTimeOfDay && settings.animateTime;
        if (!advancing || settings.timeHours != startHour) hour = startHour = settings.timeHours;
        if (dt > 0.f && std::isfinite(dt)) {
            if (advancing) {
                const float seconds = settings.overrideCycleSpeed ? settings.overrideDayLengthSeconds : settings.dayLengthSeconds;
                const float duration = glm::clamp(seconds, atmosphere_limits::kMinDayLength, atmosphere_limits::kMaxDayLength);
                hour = std::fmod(hour + dt * 24.0 / duration, 24.0);
            }
            if (settings.clouds) {
                const double heading = glm::radians(double(settings.windDegrees));
                wind += glm::dvec2(std::cos(heading), std::sin(heading)) * (double(dt) * settings.windSpeed);
            }
        }
        if (settings.useTimeOfDay || glm::dot(towardSun, towardSun) < 1.e-8f)
            towardSun = SolarDirection(settings, float(hour));
        return {{{glm::normalize(towardSun), 1.f},
                 {settings.rayleigh, settings.mie, settings.ozone, settings.sunIntensity / 2.5f},
                 {settings.cloudCoverage, settings.clouds ? settings.cloudDensity : 0.f,
                  settings.cloudHeight, settings.cloudShadow},
                 {glm::vec2(wind), 0.f, 0.f}}, glm::vec4(eye, 1.f)};
    }
};

// Filter a new lighting snapshot only when the change is appreciable.
// Sub-threshold motion accumulates relative to the last published map.
inline bool NeedsSkyCapture(const SkyCapture& baked, const SkyCapture& live, bool advancing) {
    const auto& a = baked.atmosphere;
    const auto& b = live.atmosphere;
    if (a.scattering != b.scattering || a.sun.w != b.sun.w) return true;
    const float threshold = !advancing ? 1.e-5f : std::abs(b.sun.y) < .15f ? .003f : .012f;
    if (glm::length(a.sun - b.sun) >= threshold) return true;
    const bool cloudy = a.clouds.x * a.clouds.y > 0.f || b.clouds.x * b.clouds.y > 0.f;
    if (std::abs(baked.eye.y - live.eye.y) > (cloudy ? 12.f : 80.f)) return true;
    if (!cloudy) return false;
    const auto offset = [](const SkyCapture& c) {
        return glm::vec2(c.eye.x, c.eye.z) - glm::vec2(c.atmosphere.wind);
    };
    return glm::vec3(a.clouds) != glm::vec3(b.clouds) ||
        glm::length(offset(live) - offset(baked)) >= 18.f;
}
} // namespace engine

#pragma once

#include <cstdint>
#include <string>

namespace engine {

enum class DirectionalShadowMode : std::uint32_t { Cascades, Hybrid };

struct ContactShadowSettings {
    static constexpr float kMinLength = 0.02f, kMaxLength = 3.f;
    static constexpr float kMinDistance = 1.f, kMaxDistance = 100.f;
    static constexpr float kMinBias = 0.0001f, kMaxBias = 0.03f;

    DirectionalShadowMode mode = DirectionalShadowMode::Cascades;
    float rayLength = 0.45f; // World units from the receiver towards the sun.
    float maxDistance = 16.f; // Fade back to pure CSM in the last quarter.
    float strength = 0.9f;
    float normalBias = 0.002f;
    bool halfResolution = true;
    bool skinned = true; // Shares the animated geometry budget with reflections.
    bool showMask = false; // Transient main viewport diagnostic.
    bool operator==(const ContactShadowSettings&) const = default;
};

struct ContactShadowStatus {
    bool active{};
    std::uint32_t width{}, height{};
    std::string message;
};

} // namespace engine

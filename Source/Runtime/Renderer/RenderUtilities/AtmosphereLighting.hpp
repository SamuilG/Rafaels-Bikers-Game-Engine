#pragma once
#include "Atmosphere.hpp"
#include "../../Scene/SceneLighting.hpp"

namespace engine {
// Only the per-frame lighting packet is overridden. Editor data, serialized
// entity transforms, other directionals and the spotlight mask stay intact.
inline void ApplyAtmosphereSun(SceneLightingData& frame, const AtmosphereData& sky) {
    if (sky.sun.w == 0.f) return;
    auto& sun = frame.directional;
    if (!sun.entityId) {
        if (frame.lights.size() >= MAX_LIGHTS) return;
        std::move_backward(frame.lightEntityIds.begin(), frame.lightEntityIds.end() - 1, frame.lightEntityIds.end());
        frame.lightEntityIds.front() = 0;
        frame.localShadowMask <<= 1;
        frame.lights.insert(frame.lights.begin(), GpuLight{});
        sun.light.params.z = 1.f;
    }
    const auto direction = glm::vec3(sky.sun);
    const float power = sky.scattering.w * 2.5f * glm::smoothstep(-.005f, .005f, direction.y);
    sun.light.position = {direction, 0.f};
    sun.light.direction = {-direction, 0.f};
    sun.light.color = {SolarTransmission(sky), power};
    sun.castsShadows = frame.primaryShadowEnabled && power > 0.f;
    sun.light.params.w = sun.castsShadows ? 1.f : 0.f;
    frame.lights.front() = sun.light;
}
} // namespace engine

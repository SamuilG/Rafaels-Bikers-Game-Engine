#pragma once

#include "Runtime/UserState/RenderSettings.hpp"
#include <glm/glm.hpp>
#include <cmath>

namespace engine::bikers {

inline void UpdateLevelOneLighting(const glm::vec3& from, const glm::vec3& to, RenderOverrides& overrides) {
    struct Gate {
        glm::vec3 center;
        glm::vec3 intoTunnel;
        float halfWidth;
        float halfHeight;
    };
    // Span the roadway between its walls, excluding the lower spiral and the adjacent return lane.
    static constexpr Gate gates[] = {
        {{407.691f, 65.906f, 280.4805f}, {1, 0, 0}, 9.9835f, 10.0f},
        {{-178.754f, 9.492f, -77.001f}, {0, 0, -1}, 4.5f, 4.97f},
    };
    // Separate the two thresholds so a bike resting on the boundary cannot flicker.
    constexpr float margin = 0.05f;
    for (const auto& gate : gates) {
        const float start = glm::dot(from - gate.center, gate.intoTunnel);
        const float end = glm::dot(to - gate.center, gate.intoTunnel);
        const bool entering = start < margin && end >= margin;
        const bool leaving = start > -margin && end <= -margin;
        if (!entering && !leaving) continue;

        // Test the swept intersection even when one physics step clears the entire gate.
        const float t = ((entering ? margin : -margin) - start) / (end - start);
        const glm::vec3 hit = glm::mix(from, to, t) - gate.center;
        const glm::vec3 across = glm::cross(gate.intoTunnel, glm::vec3(0, 1, 0));
        if (std::abs(glm::dot(hit, across)) > gate.halfWidth || std::abs(hit.y) > gate.halfHeight) continue;

        if (entering) overrides.iblEnabled = false;
        else overrides.iblEnabled.reset();
    }
}

} // namespace engine::bikers

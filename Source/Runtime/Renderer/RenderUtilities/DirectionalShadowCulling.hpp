#pragma once

#include "frustum.hpp"
#include <array>
#include <cstdint>

namespace engine {

// A stable prefix is consumed by the static depth pass. The tail contains
// movers and any additional shadows needed only by this frame's receivers.
struct SunCasterSelection {
    uint64_t generation = 0;
    size_t staticCount = 0;
};

// The shadow map fits a sphere around the camera slice. Only the slice swept
// towards the light can shadow visible receivers. This includes off-screen
// buildings, even when none of their geometry is inside the camera frustum.
struct DirectionalCasterVolume {
    Frustum light;
    std::array<FrustumPlane, 6 + 2 * 6> planes{};
    size_t planeCount = 0;
    bool operator==(const DirectionalCasterVolume&) const = default;

    // A fully interior spatial cluster needs no per-member plane tests.
    // Keep a small guard so borderline boxes still use the exact test.
    bool Contains(const RenderBounds& bounds) const {
        if (!bounds.Valid()) return false;
        const auto inside = [&](const FrustumPlane& plane) {
            const float radius = glm::dot(glm::abs(plane.normal), bounds.halfExtent);
            return glm::dot(plane.normal, bounds.center) + plane.distance > radius + 0.01f;
        };
        for (size_t i = 0; i < planeCount; ++i) if (!inside(planes[i])) return false;
        for (int i = 0; i < light.planeCount; ++i) if (!inside(light.planes[i])) return false;
        return true;
    }

    bool Intersects(const RenderBounds& bounds) const {
        if (!bounds.Valid()) return true;
        for (size_t i = 0; i < planeCount; ++i) {
            const auto& plane = planes[i];
            const float radius = glm::dot(glm::abs(plane.normal), bounds.halfExtent);
            if (glm::dot(plane.normal, bounds.center) + plane.distance + radius < 0.0f)
                return false;
        }
        return IntersectsBounds(light, bounds, 0.05f);
    }
};

inline DirectionalCasterVolume BuildDirectionalCasterVolume(
    const glm::mat4& lightVP, const glm::mat4& camera, const glm::mat4& projection,
    float previousSplit, float split, float blend, float filterRadius,
    uint32_t resolution, glm::uvec2 viewport) {
    DirectionalCasterVolume result{BuildFrustum(lightVP)};
    const auto rows = glm::transpose(lightVP);
    const float scale = std::min(glm::length(glm::vec3(rows[0])), glm::length(glm::vec3(rows[1])));
    const auto towardLight = -glm::normalize(glm::vec3(rows[2]));
    const glm::vec2 focal = glm::abs(glm::vec2(projection[0][0], projection[1][1]));
    // For an unsupported projection keep the original light frustum.
    if (projection[2][3] != -1.0f || projection[3][3] != 0.0f ||
        !(scale > 0 && focal.x > 0 && focal.y > 0 && split > previousSplit) ||
        !resolution || !viewport.x || !viewport.y) return result;

    // Allow two pixels of jitter, or the actual shift for a wider offset.
    const glm::vec2 margin = glm::max(4.0f / glm::vec2(viewport), glm::abs(glm::vec2(projection[2])));
    const auto slope = (1.0f + margin) / focal;
    const auto world = glm::inverse(camera);
    const glm::vec3 origin(world[3]), right(world[0]), up(world[1]), forward(-world[2]);
    const auto x = right * slope.x, y = up * slope.y;
    const glm::vec3 rays[]{forward - x - y, forward + x - y, forward - x + y, forward + x + y};
    // The preceding cascade starts sampling this layer inside its blend band.
    // The first layer includes the eye for volumetric lighting.
    const float start = previousSplit * (1.0f - blend);
    std::array<glm::vec3, 8> corners;
    for (size_t i = 0; i < 4; ++i) {
        corners[i] = origin + start * rays[i];
        corners[i + 4] = origin + split * rays[i];
    }

    // Poisson offsets can extend along both axes. Include bilinear filtering
    // and a small world-space guard for floating point error.
    const float padding = 0.05f + (2.0f + 1.5f * filterRadius) * 2.0f / (scale * resolution);
    auto addPlane = [&](glm::vec3 normal) {
        const float length = glm::length(normal);
        if (!(length > 1e-6f)) return;
        normal /= length;
        float limit = glm::dot(normal, corners[0]);
        for (const auto& corner : corners) limit = std::min(limit, glm::dot(normal, corner));
        result.planes[result.planeCount++] = {normal, padding - limit};
    };
    // Keep only camera faces whose inward half-space extends towards the sun.
    for (const auto& n : {forward, -forward, forward * slope.x + right, forward * slope.x - right,
                          forward * slope.y + up, forward * slope.y - up})
        if (glm::dot(n, towardLight) >= 0.0f) addPlane(n);

    // Every silhouette edge is parallel to one of these six directions.
    // Supporting both sides avoids winding and near-parallel light special cases.
    for (const auto& edge : {right, up, rays[0], rays[1], rays[2], rays[3]}) {
        // Preserve perpendicularity over a long caster range even if the
        // light almost lines up with a corner ray.
        const glm::vec3 normal(glm::cross(glm::dvec3(towardLight), glm::dvec3(edge)));
        addPlane(normal);
        addPlane(-normal);
    }
    return result;
}

} // namespace engine

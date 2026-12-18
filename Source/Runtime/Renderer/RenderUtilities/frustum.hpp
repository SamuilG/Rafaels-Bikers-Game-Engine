#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace engine {

struct FrustumPlane {
    glm::vec3 normal{};
    float distance = 0.0f;
    bool operator==(const FrustumPlane&) const = default;
};

struct Frustum {
    FrustumPlane planes[7]{};
    int planeCount = 6;
    bool operator==(const Frustum&) const = default;
};

inline FrustumPlane NormalizeFrustumPlane(const glm::vec4& equation) {
    const auto magnitude = glm::abs(glm::vec3(equation));
    const float scale = std::max({magnitude.x, magnitude.y, magnitude.z});
    if (!(scale > 0.0f) || !std::isfinite(scale)) return {};
    const glm::vec4 scaled = equation / scale;
    const glm::vec4 plane = scaled / glm::length(glm::vec3(scaled));
    for (int axis = 0; axis < 4; ++axis)
        if (!std::isfinite(plane[axis])) return {};
    return {glm::vec3(plane), plane.w};
}

// Vulkan clip depth is [0, w]. A guard band on the side planes accounts
// for subpixel jitter applied after visibility is determined.
inline Frustum BuildFrustum(const glm::mat4& viewProjection,
    glm::vec2 ndcMargin = glm::vec2(0.0f), glm::vec4 clipPlane = glm::vec4(0.0f),
    glm::vec4 viewportUV = glm::vec4(0, 0, 1, 1)) {
    const glm::mat4 rows = glm::transpose(viewProjection);
    // Portal surfaces sample screen UVs. Only the rectangle projected by
    // the aperture (including its filter footprint) can contribute pixels.
    const glm::vec2 lo = 2.0f * glm::vec2(viewportUV) - 1.0f - ndcMargin;
    const glm::vec2 hi = 2.0f * glm::vec2(viewportUV.z, viewportUV.w) - 1.0f + ndcMargin;
    Frustum result{};
    result.planes[0] = NormalizeFrustumPlane(rows[0] - lo.x * rows[3]);
    result.planes[1] = NormalizeFrustumPlane(hi.x * rows[3] - rows[0]);
    result.planes[2] = NormalizeFrustumPlane(rows[1] - lo.y * rows[3]);
    result.planes[3] = NormalizeFrustumPlane(hi.y * rows[3] - rows[1]);
    result.planes[4] = NormalizeFrustumPlane(rows[2]);
    result.planes[5] = NormalizeFrustumPlane(rows[3] - rows[2]);
    // Match the portal fragment shaders' test for an enabled clip plane.
    if (glm::dot(glm::vec3(clipPlane), glm::vec3(clipPlane)) > 0.0001f)
        result.planes[result.planeCount++] = NormalizeFrustumPlane(clipPlane);
    return result;
}

struct RenderBounds {
    glm::vec3 center{};
    glm::vec3 halfExtent{-1.0f};

    bool Valid() const { return halfExtent.x >= 0.0f; }
};

inline RenderBounds TransformBounds(const glm::vec3& localMin,
    const glm::vec3& localMax, const glm::mat4& transform) {
    const glm::vec3 localCenter = localMin * 0.5f + localMax * 0.5f;
    const glm::vec3 localExtent = localMax * 0.5f - localMin * 0.5f;
    const glm::mat3 linear(transform);
    const glm::mat3 absolute(glm::abs(linear[0]), glm::abs(linear[1]), glm::abs(linear[2]));
    return {glm::vec3(transform * glm::vec4(localCenter, 1.0f)), absolute * localExtent};
}

inline RenderBounds MakeRenderBounds(const glm::vec3& localMin,
    const glm::vec3& localMax, const glm::mat4& transform) {
    // A point box is the default for meshes without bounds. Flat boxes
    // with a nonzero extent on another axis still have useful bounds.
    if (localMin == localMax || !glm::all(glm::lessThanEqual(localMin, localMax)) ||
        glm::vec4(transform[0][3], transform[1][3], transform[2][3], transform[3][3]) != glm::vec4(0, 0, 0, 1))
        return {};
    const auto bounds = TransformBounds(localMin, localMax, transform);
    for (int axis = 0; axis < 3; ++axis)
        if (!std::isfinite(bounds.center[axis]) || !std::isfinite(bounds.halfExtent[axis])) return {};
    return bounds;
}

inline void TransformAabb(const glm::vec3& localMin, const glm::vec3& localMax,
    const glm::mat4& transform, glm::vec3& outWorldMin, glm::vec3& outWorldMax) {
    const auto bounds = TransformBounds(localMin, localMax, transform);
    outWorldMin = bounds.center - bounds.halfExtent;
    outWorldMax = bounds.center + bounds.halfExtent;
}

inline bool IntersectsBounds(const Frustum& frustum, const RenderBounds& bounds, float padding = 0.0f) {
    if (!bounds.Valid()) return true;
    padding = std::max(0.0f, padding);
    for (int i = 0; i < frustum.planeCount; ++i) {
        const auto& plane = frustum.planes[i];
        const float radius = glm::dot(glm::abs(plane.normal), bounds.halfExtent);
        if (glm::dot(plane.normal, bounds.center) + plane.distance + radius < -padding - 0.0001f)
            return false;
    }
    return true;
}

inline bool IntersectsAabb(const Frustum& frustum, const glm::vec3& worldMin,
    const glm::vec3& worldMax, float padding = 0.0f) {
    return IntersectsBounds(frustum, {worldMin * 0.5f + worldMax * 0.5f,
        worldMax * 0.5f - worldMin * 0.5f}, padding);
}

} // namespace engine

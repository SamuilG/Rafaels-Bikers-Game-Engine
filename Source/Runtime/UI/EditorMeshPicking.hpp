#pragma once

#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <span>

namespace engine::editor_mesh_picking {

struct Ray {
    glm::dvec3 origin, direction;
};

inline bool IntersectsBounds(const Ray& ray, glm::dvec3 lower, glm::dvec3 upper, double limit) {
    double entry = 0.0;
    for (int axis = 0; axis < 3; ++axis) {
        const double o = ray.origin[axis], d = ray.direction[axis];
        if (d == 0.0) {
            if (o < lower[axis] || o > upper[axis]) return false;
            continue;
        }
        const double a = (lower[axis] - o) / d, b = (upper[axis] - o) / d;
        entry = glm::max(entry, glm::min(a, b));
        limit = glm::min(limit, glm::max(a, b));
        if (entry > limit) return false;
    }
    return true;
}

inline void TestTriangle(const Ray& ray, glm::dvec3 a, glm::dvec3 b, glm::dvec3 c, double& closest) {
    const auto ab = b - a, ac = c - a;
    const auto p = glm::cross(ray.direction, ac);
    const double det = glm::dot(ab, p);
    // Both windings are selectable, including mirrored instances.
    if (det == 0.0) return;
    const auto offset = ray.origin - a;
    const double u = glm::dot(offset, p) / det;
    if (u < 0.0 || u > 1.0) return;
    const auto q = glm::cross(offset, ab);
    const double v = glm::dot(ray.direction, q) / det;
    if (v < 0.0 || u + v > 1.0) return;
    const double t = glm::dot(ac, q) / det;
    if (t > 0.0 && t < closest) closest = t;
}

inline bool PickCloser(const Ray& worldRay, const glm::mat4& world,
    glm::vec3 lower, glm::vec3 upper, std::span<const glm::vec3> positions,
    std::span<const std::uint32_t> indices, double& closest) {
    if (positions.size() < 3) return false;
    const glm::dmat3 basis(world);
    const double det = glm::determinant(basis);
    if (!std::isfinite(det) || det == 0.0) return false;
    const auto inverse = glm::inverse(basis);
    // Do not normalize: t remains comparable across differently scaled instances.
    const Ray local{inverse * (worldRay.origin - glm::dvec3(world[3])), inverse * worldRay.direction};
    if (!IntersectsBounds(local, lower, upper, closest)) return false;

    const double previous = closest;
    const auto count = indices.empty() ? positions.size() : indices.size();
    const auto index = [&](std::size_t i) { return indices.empty() ? i : indices[i]; };
    for (std::size_t i = 0; i + 2 < count; i += 3) {
        const auto a = index(i), b = index(i + 1), c = index(i + 2);
        if (a >= positions.size() || b >= positions.size() || c >= positions.size()) continue;
        TestTriangle(local, positions[a], positions[b], positions[c], closest);
    }
    return closest < previous;
}

} // namespace engine::editor_mesh_picking

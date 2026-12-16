#if defined(_MSC_VER) && !defined(_ENABLE_EXTENDED_ALIGNED_STORAGE)
// MSVC's stable_sort needs an aligned temporary buffer for CheckpointSurfaceParticle.
#define _ENABLE_EXTENDED_ALIGNED_STORAGE
#endif

#include "CheckpointSurface.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine {
namespace {

glm::vec3 TrianglePoint(const CheckpointSurfaceTriangle& triangle, const glm::vec2& weights) {
    return triangle.a + weights.x * (triangle.b - triangle.a) + weights.y * (triangle.c - triangle.a);
}

glm::vec2 ClosestWeights(const CheckpointSurfaceTriangle& triangle, const glm::vec3& point) {
    const auto ab = triangle.b - triangle.a;
    const auto ac = triangle.c - triangle.a;
    const auto normal = glm::cross(ab, ac);
    const auto ap = point - triangle.a;
    const float inverseArea = 1.0f / glm::dot(normal, normal);
    const glm::vec2 weights(glm::dot(glm::cross(ap, ac), normal) * inverseArea,
        glm::dot(glm::cross(ab, ap), normal) * inverseArea);
    if (weights.x >= 0.0f && weights.y >= 0.0f && weights.x + weights.y <= 1.0f) return weights;

    glm::vec2 closest(0.0f);
    float best = std::numeric_limits<float>::max();
    const auto edge = [&](glm::vec2 start, glm::vec2 end) {
        const auto from = TrianglePoint(triangle, start);
        const auto direction = TrianglePoint(triangle, end) - from;
        const float fraction = std::clamp(glm::dot(point - from, direction) / glm::dot(direction, direction), 0.0f, 1.0f);
        const auto delta = from + direction * fraction - point;
        const float distance = glm::dot(delta, delta);
        if (distance < best) {
            best = distance;
            closest = glm::mix(start, end, fraction);
        }
    };
    edge({0, 0}, {1, 0});
    edge({0, 0}, {0, 1});
    edge({1, 0}, {0, 1});
    return closest;
}

// The unsigned field is evaluated on the posed triangles. Its nearest point
// maps directly back to a triangle and barycentric weights, including on open meshes.
class SurfaceDistanceField {
public:
    explicit SurfaceDistanceField(std::vector<CheckpointSurfaceTriangle>& triangles) : mTriangles(triangles) {
        mNodes.reserve(triangles.size() / 4 + 1);
        Build(0, triangles.size());
    }

    struct Hit {
        size_t triangle;
        glm::vec2 weights;
        float distanceSquared;
    };

    Hit Project(const glm::vec3& point, size_t initialTriangle) const {
        const auto& triangle = mTriangles[initialTriangle];
        const auto weights = ClosestWeights(triangle, point);
        const auto delta = TrianglePoint(triangle, weights) - point;
        Hit closest{initialTriangle, weights, glm::dot(delta, delta)};
        Search(0, point, closest);
        return closest;
    }

private:
    struct Node {
        glm::vec3 min{std::numeric_limits<float>::max()};
        glm::vec3 max{-std::numeric_limits<float>::max()};
        size_t begin = 0, end = 0;
        size_t left = 0, right = 0;
    };

    size_t Build(size_t begin, size_t end) {
        Node node;
        for (size_t i = begin; i < end; ++i) {
            const auto& triangle = mTriangles[i];
            node.min = glm::min(node.min, glm::min(triangle.a, glm::min(triangle.b, triangle.c)));
            node.max = glm::max(node.max, glm::max(triangle.a, glm::max(triangle.b, triangle.c)));
        }
        node.begin = begin;
        node.end = end;
        const size_t index = mNodes.size();
        mNodes.push_back(node);
        if (end - begin <= 8) return index;

        const auto extent = node.max - node.min;
        const int axisXY = extent.x >= extent.y ? 0 : 1;
        const int axis = extent[axisXY] >= extent.z ? axisXY : 2;
        const size_t middle = begin + (end - begin) / 2;
        std::nth_element(mTriangles.begin() + begin, mTriangles.begin() + middle, mTriangles.begin() + end,
            [axis](const auto& a, const auto& b) {
                return a.a[axis] + a.b[axis] + a.c[axis] < b.a[axis] + b.b[axis] + b.c[axis];
            });
        const size_t left = Build(begin, middle);
        const size_t right = Build(middle, end);
        mNodes[index].left = left;
        mNodes[index].right = right;
        return index;
    }

    float DistanceToBounds(size_t index, const glm::vec3& point) const {
        const auto& node = mNodes[index];
        const auto delta = point - glm::clamp(point, node.min, node.max);
        return glm::dot(delta, delta);
    }

    void Search(size_t index, const glm::vec3& point, Hit& closest) const {
        if (DistanceToBounds(index, point) >= closest.distanceSquared) return;
        const auto& node = mNodes[index];
        if (node.left != 0) {
            const bool leftFirst = DistanceToBounds(node.left, point) <= DistanceToBounds(node.right, point);
            Search(leftFirst ? node.left : node.right, point, closest);
            Search(leftFirst ? node.right : node.left, point, closest);
            return;
        }
        for (size_t i = node.begin; i < node.end; ++i) {
            const auto weights = ClosestWeights(mTriangles[i], point);
            const auto delta = TrianglePoint(mTriangles[i], weights) - point;
            const float distance = glm::dot(delta, delta);
            if (distance < closest.distanceSquared) closest = {i, weights, distance};
        }
    }

    std::vector<CheckpointSurfaceTriangle>& mTriangles;
    std::vector<Node> mNodes;
};
} // namespace

std::vector<CheckpointSurfaceParticle> BuildCheckpointSurfaceParticles(
    std::vector<CheckpointSurfaceTriangle> triangles, const glm::vec3& center, float radius, std::uint32_t seed) {
    std::erase_if(triangles, [](const auto& triangle) {
        const auto normal = glm::cross(triangle.b - triangle.a, triangle.c - triangle.a);
        return !(glm::dot(normal, normal) > 1e-12f);
    });
    if (triangles.empty()) return {};
    for (auto& triangle : triangles) {
        triangle.a -= center;
        triangle.b -= center;
        triangle.c -= center;
    }
    const SurfaceDistanceField field(triangles);
    std::vector<float> cumulativeArea;
    cumulativeArea.reserve(triangles.size());
    float area = 0.0f;
    for (const auto& triangle : triangles) {
        area += 0.5f * glm::length(glm::cross(triangle.b - triangle.a, triangle.c - triangle.a));
        cumulativeArea.push_back(area);
    }

    const auto random = [&]() {
        seed = 1664525u * seed + 1013904223u;
        return float(seed >> 8) * (1.0f / 16777216.0f);
    };
    const float nominalSize = std::clamp(radius * 0.026f, 0.046f, 0.12f);
    const float narrowBand = std::clamp(radius * 0.046f, 0.07f, 0.18f);
    std::vector<CheckpointSurfaceParticle> particles;
    particles.reserve(kCheckpointSurfaceParticleCount);
    for (std::uint32_t i = 0; i < kCheckpointSurfaceParticleCount; ++i) {
        const float targetArea = area * ((float(i) + random()) / float(kCheckpointSurfaceParticleCount));
        const auto it = std::upper_bound(cumulativeArea.begin(), cumulativeArea.end(), targetArea);
        const size_t index = std::min(size_t(it - cumulativeArea.begin()), triangles.size() - 1);
        const auto& triangle = triangles[index];
        const float root = std::sqrt(random());
        const float u = root * random();
        const auto normal = glm::normalize(glm::cross(triangle.b - triangle.a, triangle.c - triangle.a));
        const auto seedPoint = TrianglePoint(triangle, {u, root - u}) + normal * ((random() * 2.0f - 1.0f) * narrowBand);
        const auto hit = field.Project(seedPoint, index);
        const auto& surface = triangles[hit.triangle];
        particles.push_back({{surface.a, nominalSize * glm::mix(0.48f, 1.37f, random())},
            {surface.b, hit.weights.x}, {surface.c, hit.weights.y},
            surface.uvA, surface.uvB, surface.uvC, surface.materialIndex});
    }
    std::stable_sort(particles.begin(), particles.end(), [](const auto& a, const auto& b) {
        return a.materialIndex < b.materialIndex;
    });
    return particles;
}

} // namespace engine

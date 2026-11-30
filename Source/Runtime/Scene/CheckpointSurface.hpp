#pragma once

#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

namespace engine {

inline constexpr std::uint32_t kCheckpointSurfaceParticleCount = 1280;

struct CheckpointSurfaceTriangle {
    glm::vec3 a, b, c;
    glm::vec2 uvA{0.0f}, uvB{0.0f}, uvC{0.0f};
    std::uint32_t materialIndex = 0;
};

struct alignas(16) CheckpointSurfaceParticle {
    glm::vec4 aAndSize;
    glm::vec4 bAndWeightB;
    glm::vec4 cAndWeightC;
    glm::vec2 uvA, uvB, uvC;
    std::uint32_t materialIndex;
    std::uint32_t padding = 0;
};
static_assert(sizeof(CheckpointSurfaceParticle) == 80);

std::vector<CheckpointSurfaceParticle> BuildCheckpointSurfaceParticles(
    std::vector<CheckpointSurfaceTriangle> triangles, const glm::vec3& center, float radius, std::uint32_t seed = 0);

} // namespace engine

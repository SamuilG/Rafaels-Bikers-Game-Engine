#pragma once

#include "RenderParameters.hpp"
#include <algorithm>
#include <cmath>

namespace engine {

inline constexpr float kCheckpointWaveLoopSeconds = 2.04f;
inline constexpr float kCheckpointWaveSweepSeconds = 1.64f;

inline glsl::CheckpointWaveParameters SampleCheckpointWave(const glm::vec3& center, float modelRadius, float elapsed,
    std::uint32_t seed = 0) {
    const glsl::CheckpointWaveParameters still{{center, 0.0f}};
    if (!std::isfinite(elapsed) || elapsed < 0.0f) return still;
    const float progress = std::fmod(elapsed, kCheckpointWaveLoopSeconds) / kCheckpointWaveSweepSeconds;
    if (progress >= 1.0f) return still;

    const auto random = [seed](std::uint32_t index) {
        std::uint32_t bits = (index ^ seed * 0x9e3779b9u) * 747796405u + 2891336453u;
        bits ^= bits >> 16;
        bits *= 0x7feb352du;
        return float(bits >> 8) * (1.0f / 16777216.0f);
    };
    // Smooth between low-frequency strength variations instead of holding or dropping samples.
    const float noiseTime = float(std::fmod(double(elapsed) * 2.05, 4096.0));
    const auto knot = static_cast<std::uint32_t>(noiseTime);
    const float blend = glm::smoothstep(0.0f, 1.0f, noiseTime - float(knot));
    const float swell = glm::mix(random(knot), random((knot + 1u) % 4096u), blend);
    const double angle = std::fmod(double(elapsed) * glm::mix(1.65, 2.45, double(random(0x318u))) +
        6.283185307179586 * random(0x99u), 6.283185307179586);
    const float width = std::clamp(modelRadius * 0.34f, 0.29f, 0.93f);
    const float amplitude = std::clamp(modelRadius * 0.099f, 0.074f, 0.275f) * glm::mix(0.76f, 1.0f, swell);
    const float envelope = glm::smoothstep(0.0f, 0.18f, progress) *
        (1.0f - glm::smoothstep(0.68f, 1.0f, progress));
    const float front = glm::smoothstep(0.0f, 1.0f, progress);
    return {{center, (modelRadius + width * 0.5f) * front}, {width, amplitude, envelope, float(angle)}};
}

inline glsl::CheckpointDustMotion SampleCheckpointDustMotion(float radius, float elapsed, std::uint32_t seed) {
    constexpr float spacing = 0.075f;
    const float time = std::isfinite(elapsed) ? std::max(0.0f, elapsed) : 0.0f;
    const float ageAtSample = std::floor(time / spacing) * spacing;
    glsl::CheckpointDustMotion motion;
    motion.timing = {time, radius, spacing, ageAtSample};
    // Keep the full lifetime of each grain so past impulses continue to carry it outward.
    for (std::size_t i = 0; i < motion.history.size(); ++i) {
        const auto wave = SampleCheckpointWave({}, radius, ageAtSample - float(i) * spacing, seed);
        motion.history[i] = {wave.centerAndRadius.w, wave.shape.x, wave.shape.y * wave.shape.z, wave.shape.w};
    }
    return motion;
}

} // namespace engine

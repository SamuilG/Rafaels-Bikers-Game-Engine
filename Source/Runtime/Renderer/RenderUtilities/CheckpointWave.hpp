#pragma once

#include "RenderParameters.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace engine {

// Keep the spiral moving beneath the reconstruction to avoid restarting it at the handoff.
inline constexpr float kCheckpointPlacementSeconds = 3.20f;

// Nominal cadence. Jitter the boundaries rather than accumulating random
// intervals, so any dust history sample can recover its cycle in constant time.
// Scale the entire spiral together, leaving dust lifetimes and the initial fade in real seconds.
inline constexpr double kCheckpointWaveRate = 0.88;
inline constexpr double kCheckpointWaveLoopSeconds = 2.04 / kCheckpointWaveRate;

namespace checkpoint_wave_detail {
inline constexpr std::uint32_t cycleCount = 65536;
inline constexpr double boundaryJitter = 0.36 / kCheckpointWaveRate;
static_assert(kCheckpointWaveLoopSeconds > 2.0 * boundaryJitter);

inline float Random(std::uint32_t seed, std::uint32_t index) {
    std::uint32_t bits = (index ^ seed * 0x9e3779b9u) * 747796405u + 2891336453u;
    bits ^= bits >> 16;
    bits *= 0x7feb352du;
    bits ^= bits >> 15;
    bits *= 0x846ca68bu;
    bits ^= bits >> 16;
    return float(bits >> 8) * (1.0f / 16777216.0f);
}

inline double Start(std::uint32_t cycle, std::uint32_t seed) {
    const auto index = cycle % cycleCount;
    const double jitter = index == 0 ? 0.0 : boundaryJitter * (2.0 * Random(seed, 8u * index) - 1.0);
    return cycle * kCheckpointWaveLoopSeconds + jitter;
}

inline double Speed(std::uint32_t cycle, std::uint32_t seed) {
    return kCheckpointWaveRate * (0.34 + 0.26 * Random(seed, 8u * (cycle % cycleCount) + 2u));
}

inline float Direction(std::uint32_t cycle, std::uint32_t seed) {
    const auto pair = (cycle % cycleCount) & ~1u;
    const bool reversePair = Random(seed, 8u * pair + 4u) < 0.5f;
    return reversePair != bool(cycle & 1u) ? -1.0f : 1.0f;
}
} // namespace checkpoint_wave_detail

struct CheckpointSweep {
    double start;
    double duration;
    double nextStart;
};

inline CheckpointSweep CheckpointWaveTiming(std::uint32_t cycle, std::uint32_t seed) {
    const double start = checkpoint_wave_detail::Start(cycle, seed);
    const double next = checkpoint_wave_detail::Start(cycle + 1u, seed);
    return {start, next - start, next};
}

inline glsl::CheckpointWaveParameters SampleCheckpointWave(const glm::vec3& center, float modelRadius, float elapsed,
    std::uint32_t seed = 0) {
    const glsl::CheckpointWaveParameters still{{center, 0.0f}};
    if (!std::isfinite(elapsed) || elapsed < 0.0f) return still;
    const double time = std::fmod(double(elapsed), checkpoint_wave_detail::cycleCount * kCheckpointWaveLoopSeconds);
    auto cycle = static_cast<std::uint32_t>(time / kCheckpointWaveLoopSeconds);
    auto sweep = CheckpointWaveTiming(cycle, seed);
    // Each boundary moves less than half a nominal interval.
    if (time < sweep.start) sweep = CheckpointWaveTiming(--cycle, seed);
    else if (time >= sweep.nextStart) sweep = CheckpointWaveTiming(++cycle, seed);
    const double progress = (time - sweep.start) / sweep.duration;
    // Smooth between low-frequency strength variations instead of holding or dropping samples.
    const float noiseTime = float(std::fmod(double(elapsed) * kCheckpointWaveRate * 2.05, 4096.0));
    const auto knot = static_cast<std::uint32_t>(noiseTime);
    const float blend = glm::smoothstep(0.0f, 1.0f, noiseTime - float(knot));
    const float swell = glm::mix(checkpoint_wave_detail::Random(seed, knot),
        checkpoint_wave_detail::Random(seed, (knot + 1u) % 4096u), blend);

    // Hermite interpolation shares the same nonzero speed at each boundary.
    // The speed bounds keep the curve monotone even on the longest interval.
    const double from = sweep.duration * checkpoint_wave_detail::Speed(cycle, seed);
    const double to = sweep.duration * checkpoint_wave_detail::Speed(cycle + 1u, seed);
    const double travel = progress + progress * (1.0 - progress) *
        ((from - 1.0) * (1.0 - progress) + (1.0 - to) * progress);
    // The shader repeats the crest every pitch and the local twist every
    // two pitches. Wrap only whole periods, never the displacement strength.
    const double turns = 1.5 * (cycle + travel) + checkpoint_wave_detail::Random(seed, 6u);
    const float handedness = glm::mix(checkpoint_wave_detail::Direction(cycle, seed),
        checkpoint_wave_detail::Direction(cycle + 1u, seed), glm::smoothstep(0.60f, 1.0f, float(progress)));
    const float width = std::clamp(modelRadius * 0.34f, 0.29f, 0.93f);
    const float amplitude = 0.85f * std::clamp(modelRadius * 0.099f, 0.074f, 0.275f) * glm::mix(0.76f, 1.0f, swell);
    const float distance = 3.0f * width * float(std::fmod(turns, 2.0));
    return {{center, distance}, {width, amplitude, glm::smoothstep(2.20f, kCheckpointPlacementSeconds, elapsed), handedness}};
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

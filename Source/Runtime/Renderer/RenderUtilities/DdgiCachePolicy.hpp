#pragma once

#include "DdgiLocalSchedule.hpp"
#include <array>
#include <bit>
#include <glm/packing.hpp>

namespace engine::ddgi {

// Select one density per volume fit. Changing scale as the camera turns or
// crosses a street would invalidate the entire scrolling atlas. Ignore tiny
// prop fragments and city-wide terrain when estimating architectural detail.
struct CacheDensity {
    std::uint32_t features{};

    void Add(const RenderBounds& box) {
        const auto d = 2.f * box.halfExtent;
        const float thin = std::min({d.x, d.y, d.z});
        const float wide = std::max({d.x, d.y, d.z});
        const float middle = d.x + d.y + d.z - thin - wide;
        if (thin >= 0.f && middle >= 1.f && wide <= 48.f && (thin <= .75f || wide <= 8.f))
            ++features;
    }

    float Scale(glm::uvec3 dims) const {
        const auto columns = dims.x * dims.z;
        if (features >= 3 * columns) return .375f;
        if (features >= columns) return .4375f;
        return .5f;
    }
};

// RTGI can reuse the convergence readback after the submission's fence.
// Scores are indexed by physical slot, even when the near volume scrolls.
class CachePriority {
    std::vector<float> scores;
    std::uint32_t cursor{};
    static constexpr std::uint32_t kWindow = 192;
    std::array<std::uint32_t, kWindow> ids;

public:
    void Reset(std::uint32_t n) {
        scores.assign(n, 0.f);
        cursor = 0;
    }
    void Scroll(std::span<const std::uint8_t> samples) {
        for (std::size_t i = 0; i < samples.size(); ++i)
            if (!samples[i]) scores[i] = 0.f;
    }

    // The shader still emits float32 -1 for inactive cells. Unpack raw
    // bits before any arithmetic, including for black (subnormal) packets.
    static glm::vec2 Decode(float packet) {
        if (packet == -1.f) return {-1.f, 0.f};
        const auto sample = glm::unpackHalf2x16(std::bit_cast<std::uint32_t>(packet));
        if (!std::isfinite(sample.x) || !std::isfinite(sample.y)) return {1.f, 0.f};
        return sample;
    }

    void Observe(std::uint32_t id, glm::vec2 sample) {
        // Mean filtered radiance estimates the light available to an RT hit;
        // favor evolving regions without letting a single emitter win forever.
        const float energy = std::max(0.f, sample.y);
        scores[id] = energy / (.05f + energy) * (.25f + std::clamp(8.f * sample.x, 0.f, .75f));
    }

    std::span<const std::uint32_t> Select(const LayerMapping& grid, const Frustum& view, glm::vec3 eye,
                                          std::uint32_t stride, std::uint32_t budget, float strength) {
        // Bound CPU work independently of grid size. The coprime stride
        // rotates a representative window, distinct from the ordinary walk.
        const auto n = std::uint32_t(scores.size());
        const auto dims = grid.dims;
        const auto a = grid.axis;
        const float cell2 = glm::dot(grid.spacing, grid.spacing);
        const float padding = .5f * std::sqrt(cell2);
        struct Candidate { float score; std::uint32_t id; };
        std::array<Candidate, kWindow> visible;
        std::uint32_t count = 0;
        for (auto i = std::min(n, kWindow); i; --i) {
            const auto id = cursor;
            cursor = (cursor + stride) % n;
            if (scores[id] <= 0.f) continue;
            const auto row = id / dims.x;
            const glm::uvec3 physical(id % dims.x, row % dims.y, row / dims.y);
            const auto logical = (physical + dims - grid.ring) % dims;
            const auto p = grid.origin + glm::vec3(logical) * grid.spacing;
            const glm::vec3 world(a.x*p.x - a.y*p.z, p.y, a.y*p.x + a.x*p.z);
            if (!IntersectsBounds(view, {world, glm::vec3(0)}, padding)) continue;
            const auto delta = world - eye;
            const float score = strength * scores[id] * cell2 / (cell2 + .05f * glm::dot(delta, delta));
            if (score > .01f) visible[count++] = {score, id};
        }
        const auto keep = std::min(count, budget / 6u);
        if (keep && keep < count)
            std::nth_element(visible.begin(), visible.begin() + keep, visible.begin() + count,
                [](auto l, auto r) { return l.score > r.score; });
        for (std::uint32_t i = 0; i < keep; ++i) ids[i] = visible[i].id;
        return {ids.data(), keep};
    }
};
} // namespace engine::ddgi

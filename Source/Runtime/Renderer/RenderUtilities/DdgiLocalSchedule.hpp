#pragma once

#include "frustum.hpp"
#include "../../UserState/DdgiSettings.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::ddgi {

// CPU mirror of gridVector / probeIndex in ddgi_common.glsl. All indices
// below are physical slots in one layer, independent of camera motion.
struct LayerMapping {
    glm::vec3 origin, spacing;
    glm::uvec3 dims, ring;
    glm::vec2 axis;
    bool large;
};

class LocalQueue {
    static constexpr std::uint8_t placement = 1, lighting = 2, selected = 4, recent = 8;
    static constexpr std::uint8_t skin = 16, skinSurface = 32, rigid = 64, light = 128;
    struct Pending { std::uint32_t id, age; };
    std::vector<std::uint8_t> flags;
    std::vector<Pending> pending;
    std::vector<std::uint32_t> lastUpdates;
    bool cyclic{};
    std::uint32_t tagged{};

public:
    // Work list shared with ddgi_common.glsl. Bits 0..15 hold the physical
    // probe ID and 16..22 its independent Fibonacci rotation.
    static constexpr std::uint32_t kCheck = 1u << 23;
    static constexpr std::uint32_t kLocal = 1u << 24;
    static constexpr std::uint32_t kPriority = 1u << 25;
    static constexpr std::uint32_t kSkin = 1u << 26;
    static constexpr std::uint32_t kSkinSurface = 1u << 27;
    static constexpr std::uint32_t kRigid = 1u << 28;
    static constexpr std::uint32_t kLight = 1u << 29;

    void Reset(std::uint32_t count, bool tagsOnly = false) {
        cyclic = tagsOnly;
        tagged = 0;
        flags.assign(count, 0);
        pending.clear();
        if (!cyclic) pending.reserve(count);
        lastUpdates.clear();
    }

    // Called after the near grid has retired recycled slots. Retain tasks for
    // overlapping world cells even if they changed logical coordinates.
    void Scroll(std::span<const std::uint8_t> samples) {
        for (std::size_t i = 0; i < samples.size(); ++i)
            if (!samples[i]) {
                if (cyclic && (flags[i] & lighting)) --tagged;
                flags[i] = 0;
            }
        std::erase_if(pending, [&](auto p) { return !samples[p.id]; });
    }

    bool Mark(const LayerMapping& grid, const RenderBounds& box, float radius, std::uint32_t& remaining,
              bool animated = false, bool primary = false, bool lightOnly = false) {
        const auto c = box.center, e = box.halfExtent;
        const auto a = grid.axis, b = glm::abs(a);
        const glm::vec3 center(a.x*c.x + a.y*c.z, c.y, a.x*c.z - a.y*c.x);
        const glm::vec3 half(b.x*e.x + b.y*e.z, e.y, b.x*e.z + b.y*e.x);
        // Round outwards before clipping. Invalid bounds must go through the
        // global revision path, never through a non-finite float-to-int cast.
        const auto lo = (center - half - grid.origin) / grid.spacing;
        const auto hi = (center + half - grid.origin) / grid.spacing;
        for (int i = 0; i < 3; ++i)
            if (e[i] < 0 || !std::isfinite(lo[i]) || !std::isfinite(hi[i])) return false;

        // Match both surveys in ddgi_placement.comp. A relocated origin can
        // move an extra 0.45 cells. Never shrink this padding with the UI.
        const glm::vec3 reach = grid.large ? glm::vec3(1.5f) :
            (1.5f * glm::length(grid.spacing)) / grid.spacing;
        auto mark = [&](glm::vec3 pad, std::uint8_t bit) {
            pad += 0.001f;
            const auto dims = grid.dims;
            const glm::uvec3 start(glm::clamp(glm::ceil(lo - pad), glm::vec3(0), glm::vec3(dims)));
            const glm::uvec3 end(glm::clamp(glm::floor(hi + pad) + 1.f, glm::vec3(0), glm::vec3(dims)));
            const auto span = end - start;
            const auto count = span.x * span.y * span.z;
            if (count > remaining) return false;
            remaining -= count;
            if (!count) return true;
            for (auto z = start.z; z < end.z; ++z) {
                const auto slice = (z + grid.ring.z) % dims.z;
                for (auto y = start.y; y < end.y; ++y) {
                    const auto base = dims.x * ((y + grid.ring.y) % dims.y + dims.y * slice);
                    auto column = (start.x + grid.ring.x) % dims.x;
                    for (auto x = start.x; x < end.x; ++x) {
                        const auto id = base + column;
                        if ((bit & lighting) && !(flags[id] & lighting)) {
                            if (cyclic) ++tagged;
                            else pending.push_back({id, 0});
                        }
                        flags[id] |= bit;
                        if (++column == dims.x) column = 0;
                    }
                }
            }
            return true;
        };
        // A pose must never relocate or classify a probe. Preserve any
        // independently queued rigid check when both affect the same cell.
        if (lightOnly) return mark(glm::vec3(radius), lighting | light);
        if (animated) return mark(glm::vec3(radius), lighting | skin | (primary ? skinSurface : 0));
        return mark(reach + 0.45f, placement) && mark(glm::vec3(radius), lighting | rigid);
    }

    // The ordinary cyclic scheduler consumes only per-cell response tags.
    // This cannot change the order, sampling phase or budget of its walk.
    bool HasTags() const { return tagged != 0; }
    std::uint32_t ConsumeTag(std::uint32_t id, DdgiStatus& status) {
        if (!(flags[id] & skin)) return 0;
        const auto task = kSkin | ((flags[id] & skinSurface) ? kSkinSurface : 0u);
        flags[id] = 0;
        --tagged;
        ++status.skinnedUpdated;
        return task;
    }

    // A task stays at its original FIFO position while an object keeps
    // moving. Mandatory new cells come first. Leave at least one slot for
    // the cyclic walk and return unused priority slots in this submission.
    template<class Order, class Write>
    std::uint32_t Schedule(std::span<std::uint8_t> samples, std::uint32_t& valid, std::uint32_t& cursor,
                           std::uint32_t budget, float fraction, std::uint32_t base,
                           Order order, Write write, DdgiStatus& status, bool fixedDirections = false,
                           std::span<const std::uint32_t> preferred = {}) {
        const auto n = static_cast<std::uint32_t>(samples.size());
        if (valid < n) preferred = {}; // A final cold slot could also be in the preferred set.
        std::uint32_t written = 0, advanced = 0;
        auto take = [&](std::uint32_t id, bool priority) {
            auto& phase = samples[id];
            if (!phase) ++valid;
            auto entry = (base + id) | ((phase & 127u) << 16);
            phase = (phase & 127u) + 1u;
            if (flags[id] & placement) { entry |= kCheck; ++status.placementChecks; }
            if (flags[id] & lighting) { entry |= kLocal; ++status.localUpdated; }
            if (flags[id] & skin) { entry |= kSkin; ++status.skinnedUpdated; }
            if (flags[id] & skinSurface) entry |= kSkinSurface;
            if (flags[id] & rigid) entry |= kRigid;
            if (flags[id] & light) entry |= kLight;
            if (priority) { entry |= kPriority; ++status.prioritized; }
            flags[id] = priority ? selected : 0;
            write(written++, entry);
        };
        auto regular = [&] {
            const auto id = order(cursor);
            if (++cursor == n) cursor = 0;
            ++advanced;
            if (!(flags[id] & selected)) take(id, false);
        };
        // At startup and after a scroll the unvisited part of the permutation
        // is contiguous. No priority task can displace an empty slot.
        while (valid < n && written < budget) regular();
        // Round down per layer so a split budget never rounds both halves
        // up. A nonzero share gets at least one slot if the layer has room.
        const auto limit = fraction > 0.f ? std::min(budget - 1u,
            std::max(1u, std::uint32_t(fraction * budget))) : 0u;
        std::uint32_t used = 0;
        for (const auto task : pending) {
            if (used >= limit || written == budget) break;
            // Adapted city volumes repeat the exact same ray directions.
            // Give a just-refreshed cell one frame off the priority path.
            // Leave it queued and eligible for the normal walk throughout.
            if ((flags[task.id] & (lighting | recent)) == lighting) {
                take(task.id, true);
                ++used;
            }
        }
        // Warm cache cells get a small, bounded share after object/lighting
        // changes. Never consume the final cyclic slot or reissue a dirty cell.
        if (!preferred.empty()) {
            const auto ceiling = std::min(budget - 1u, written + budget / 6u);
            for (auto id : preferred) {
                if (written >= ceiling) break;
                if (!(flags[id] & (lighting | recent | selected))) take(id, true);
            }
        }
        while (written < budget) regular();
        for (auto id : preferred) flags[id] &= ~selected;
        for (auto id : lastUpdates) flags[id] &= ~recent;
        lastUpdates.clear();
        std::size_t kept = 0;
        for (auto task : pending) {
            if (flags[task.id] & lighting) {
                ++task.age;
                status.oldestPending = std::max(status.oldestPending, task.age);
                pending[kept++] = task;
            } else {
                flags[task.id] = fixedDirections ? recent : 0;
                if (fixedDirections) lastUpdates.push_back(task.id);
            }
        }
        pending.resize(kept);
        status.localPending += static_cast<std::uint32_t>(kept);
        return advanced;
    }
};
} // namespace engine::ddgi

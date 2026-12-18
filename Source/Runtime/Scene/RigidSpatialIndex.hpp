#pragma once

#include "RenderBatch.hpp"
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>
#include <type_traits>
#include <vector>

namespace engine {

// Partition the city's source slots into small spatial clusters. The ordering
// survives camera/HLOD changes. Moving objects only refit their own cluster.
// A bitset restores extraction order for blending, temporal keys and shadows.
class RigidSpatialIndex {
    static constexpr size_t ClusterSize = 32;
    struct Cluster {
        RenderBounds bounds;
        uint32_t begin, end;
        bool dirty = true;
        uint64_t lastRefit = 0;
    };
    std::vector<Cluster> mClusters;
    std::vector<uint32_t> mOrder, mOwner;
    // Keep the coarse object bounds in traversal order. Collecting the
    // visibility statistic or testing a light no longer touches the much
    // larger RenderBatch for every GPU-resident part.
    std::vector<RenderBounds> mBounds;
    std::vector<uint64_t> mHits;
    uint64_t mRevision = 0;

    // Collection already invalidated every surviving slot whose contents
    // changed. A pickup removes a few packed slots at the end, so only
    // their owning clusters need to shrink. Leave gaps between clusters
    // until the next growth or a substantial reduction in population.
    void RemoveTail(size_t count) {
        while (mOwner.size() > count) {
            const auto slot = uint32_t(mOwner.size() - 1);
            auto& cluster = mClusters[mOwner.back()];
            const auto last = mOrder.begin() + cluster.end;
            const auto entry = std::find(mOrder.begin() + cluster.begin, last, slot);
            *entry = mOrder[--cluster.end];
            cluster.dirty = true;
            mOwner.pop_back();
        }
    }

    void Partition(std::span<const RenderBatch> source, uint32_t begin, uint32_t end) {
        if (end - begin <= ClusterSize) {
            for (auto i = begin; i < end; ++i) mOwner[mOrder[i]] = uint32_t(mClusters.size());
            mClusters.push_back({{}, begin, end});
            return;
        }
        auto minimum = source[mOrder[begin]].bounds.center, maximum = minimum;
        for (auto i = begin + 1; i < end; ++i) {
            const auto center = source[mOrder[i]].bounds.center;
            minimum = glm::min(minimum, center);
            maximum = glm::max(maximum, center);
        }
        const auto span = maximum - minimum;
        int axis = span.x > span.z ? 0 : 2;
        if (span.y > span[axis]) axis = 1;
        const auto mid = begin + (end - begin) / 2;
        std::nth_element(mOrder.begin() + begin, mOrder.begin() + mid, mOrder.begin() + end,
            [&](uint32_t a, uint32_t b) { return source[a].bounds.center[axis] < source[b].bounds.center[axis]; });
        Partition(source, begin, mid);
        Partition(source, mid, end);
    }

public:
    void Invalidate(size_t slot) {
        if (slot < mOwner.size()) mClusters[mOwner[slot]].dirty = true;
    }

    void Update(std::span<const RenderBatch> source, size_t reassigned) {
        ++mRevision;
        // Invalidate() already marked every changed slot. Refitting a few
        // owners is sufficient even if a removal swapped two live entities.
        if (reassigned <= ClusterSize && source.size() < mOwner.size() && mOwner.size() - source.size() <= ClusterSize &&
            source.size() >= mOrder.size() - mOrder.size() / 8) {
            RemoveTail(source.size());
        } else if (reassigned > ClusterSize || mOwner.size() != source.size()) {
            mClusters.clear();
            mOrder.resize(source.size());
            mOwner.resize(source.size());
            mBounds.resize(source.size());
            std::iota(mOrder.begin(), mOrder.end(), 0u);
            if (!source.empty()) Partition(source, 0, uint32_t(source.size()));
        }
        for (auto& cluster : mClusters) {
            if (!cluster.dirty) continue;
            cluster.dirty = false;
            cluster.lastRefit = mRevision;
            cluster.bounds = {};
            glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
            bool known = true;
            for (auto i = cluster.begin; i < cluster.end; ++i) {
                const auto& b = mBounds[i] = source[mOrder[i]].bounds;
                known &= b.Valid();
                if (!known) continue; // Unknown bounds must never reject a cluster.
                lo = glm::min(lo, b.center - b.halfExtent);
                hi = glm::max(hi, b.center + b.halfExtent);
                if (i + 1 == cluster.end) {
                    // Round outwards, including when a small box is far from the origin.
                    const auto center = lo * 0.5f + hi * 0.5f;
                    const auto guard = glm::max(glm::abs(lo), glm::abs(hi)) *
                        (8.0f * std::numeric_limits<float>::epsilon());
                    cluster.bounds = {center, glm::max(center - lo, hi - center) + guard};
                }
            }
        }
    }

    template<class Emit>
    void Visit(std::span<const uint8_t> replaced,
        const Frustum& frustum, float padding, Emit emit) {
        VisitIf(replaced, [&](const RenderBounds& b) { return IntersectsBounds(frustum, b, padding); }, emit);
    }

    // The receiver mask is conservative. One cluster box can stand in for
    // all its source receivers, including GPU residents and replaced parts.
    // Proxies and moving objects are also included at their actual bounds.
    template<class Emit>
    void VisitReceiverClusters(const Frustum& slice, Emit emit) const {
        for (const auto& cluster : mClusters) {
            if (cluster.begin == cluster.end || !IntersectsBounds(slice, cluster.bounds, 0.05f)) continue;
            if (cluster.bounds.Valid()) emit(cluster.bounds);
            else for (auto i = cluster.begin; i < cluster.end; ++i)
                if (IntersectsBounds(slice, mBounds[i], 0.05f)) emit(mBounds[i]);
        }
    }

    struct QueryCache {
        std::vector<uint64_t> hits;
        uint64_t revision = 0;
    };

    // Cache only spatial membership. A stationary sun can reuse clean
    // clusters across frames, even when HLOD or material flags change.
    template<class Intersects, class Emit, class Contains = std::nullptr_t>
    void VisitIf(std::span<const uint8_t> replaced, Intersects intersects, Emit emit, QueryCache* cache = nullptr,
        Contains contains = nullptr) {
        auto& hits = cache ? cache->hits : mHits;
        const uint64_t previous = cache ? cache->revision : 0;
        const auto words = (mOwner.size() + 63) / 64;
        if (!previous) hits.assign(words, 0);
        else {
            hits.resize(words);
            // Tail removal can retire slots without visiting them again.
            if (mOwner.size() % 64) hits.back() &= (uint64_t(1) << (mOwner.size() % 64)) - 1;
        }
        for (const auto& cluster : mClusters) {
            if (cluster.lastRefit <= previous) continue;
            if (previous) {
                for (auto i = cluster.begin; i < cluster.end; ++i) {
                    const auto slot = mOrder[i];
                    hits[slot / 64] &= ~(uint64_t(1) << (slot % 64));
                }
            }
            if (!intersects(cluster.bounds)) continue;
            bool inside = false;
            if constexpr (!std::is_same_v<Contains, std::nullptr_t>) inside = contains(cluster.bounds);
            for (auto i = cluster.begin; i < cluster.end; ++i) {
                const auto slot = mOrder[i];
                if (!cache && !replaced.empty() && replaced[slot]) continue;
                if (inside || intersects(mBounds[i]))
                    hits[slot / 64] |= uint64_t(1) << (slot % 64);
            }
        }
        if (cache) cache->revision = mRevision;
        for (size_t i = 0; i < hits.size(); ++i)
            for (auto bits = hits[i]; bits; bits &= bits - 1) {
                const auto slot = 64 * i + std::countr_zero(bits);
                if (!cache || replaced.empty() || !replaced[slot]) emit(slot);
            }
    }
};
} // namespace engine

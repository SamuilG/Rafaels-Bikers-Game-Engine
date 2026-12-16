#pragma once

#include "RenderBatch.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>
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
    };
    std::vector<Cluster> mClusters;
    std::vector<uint32_t> mOrder, mOwner;
    // Keep the coarse object bounds in traversal order. Collecting the
    // visibility statistic or testing a light no longer touches the much
    // larger RenderBatch for every GPU-resident part.
    std::vector<RenderBounds> mBounds;
    std::vector<uint64_t> mHits;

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

    void Update(std::span<const RenderBatch> source, bool reordered) {
        if (reordered || mOrder.size() != source.size()) {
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
        mHits.assign((mOrder.size() + 63) / 64, 0);
        for (const auto& cluster : mClusters) {
            if (!IntersectsBounds(frustum, cluster.bounds, padding)) continue;
            for (auto i = cluster.begin; i < cluster.end; ++i) {
                const auto slot = mOrder[i];
                if (!replaced.empty() && replaced[slot]) continue;
                if (IntersectsBounds(frustum, mBounds[i], padding))
                    mHits[slot / 64] |= uint64_t(1) << (slot % 64);
            }
        }
        for (size_t i = 0; i < mHits.size(); ++i)
            for (auto bits = mHits[i]; bits; bits &= bits - 1)
                emit(64 * i + std::countr_zero(bits));
    }
};
} // namespace engine

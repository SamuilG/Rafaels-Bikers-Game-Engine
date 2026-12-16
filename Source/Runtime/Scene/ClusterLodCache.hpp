#pragma once

#include "ClusterLod.hpp"

namespace engine {

struct ClusterLodCacheEntry {
    const EngineMesh* mesh;
    bool split;
    std::vector<uint32_t>* ordered;
    std::vector<Meshlet>* leaves;
    ClusterLod* lod;
};

// Pass the same queue and source geometry to all three calls. On a miss,
// rebuild the entire queue. A failed read never leaves partial results.
uint64_t ClusterLodCacheKey(std::span<const ClusterLodCacheEntry> entries);
bool LoadClusterLodCache(uint64_t key, std::span<const ClusterLodCacheEntry> entries);
bool SaveClusterLodCache(uint64_t key, std::span<const ClusterLodCacheEntry> entries);

} // namespace engine

#pragma once

#include <cstdint>
#include <string>

namespace engine {

// Debug views are transient. Their numeric values are also used in ray_query.comp.
enum class RayQueryView : std::uint32_t { Off, Distance, Normals, Instances, Panorama };

struct RayQueryStatistics {
    bool active = false;
    std::uint32_t blasCount{}, instanceCount{}, skippedCount{};
    std::uint64_t triangleCount{}, blasBuilds{}, tlasBuilds{}, bytes{};
    std::uint64_t blasUpdates{}, tlasUpdates{};
    std::uint64_t tlasUploadBytes{}; // instance records written for this submission
    std::uint64_t rigidRevision{}; // DDGI placement is independent of skinned AS work.
    std::uint32_t skinnedInstances{}, skinnedTriangles{}, skippedSkins{};
    std::uint64_t skinnedBytes{}; // live dynamic allocations across all in-flight slots
    std::uint32_t cutoutInstances{}, cutoutMaps{};
    std::uint64_t cutoutBytes{};
    std::string cutoutMessage;
    std::string skinMessage;
    std::string message;
};

} // namespace engine

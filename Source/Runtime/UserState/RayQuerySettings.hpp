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
    std::string message;
};

} // namespace engine

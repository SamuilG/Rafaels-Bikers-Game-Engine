#pragma once

#include <cstdint>

namespace engine {
// Runtime binding for a point light mounted on a compound actor. The two
// spare TLAS mask bits encode one shared exclusion group per scene.
struct LocalShadowExclusion {
    std::uint64_t owner{};
    std::uint32_t body = UINT32_MAX;

    bool operator==(const LocalShadowExclusion&) const = default;

    bool Contains(std::uint64_t entity, std::uint64_t attached, std::uint32_t compound) const {
        return owner && (owner == entity || owner == attached || (body != UINT32_MAX && body == compound));
    }

    // Preserve all ordinary caster and surface bits. The filtered light
    // only queries bits 6 (opaque) and 7 (alpha-tested).
    std::uint32_t CasterBits(std::uint32_t mask, std::uint64_t entity,
                             std::uint64_t attached, std::uint32_t compound) const {
        if (!owner || Contains(entity, attached, compound)) return mask;
        if (mask & 0x0cu) mask |= 0x40u;
        if (mask & 0x30u) mask |= 0x80u;
        return mask;
    }
};

// GpuLight.params.w for a linked point. Values 1 and 2 belong to the
// directional and spot shadow maps in the raster pipeline.
inline constexpr float kLinkedPointShadow = 3.f;
} // namespace engine

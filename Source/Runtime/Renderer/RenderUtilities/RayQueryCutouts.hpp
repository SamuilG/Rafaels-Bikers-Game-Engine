#pragma once

#include <cstdint>
#include <memory>
#include <vector>

struct EngineTexture;

namespace engine {

// Only MASK textures retain a bounded linear alpha plane after the source
// RGBA is released. Slots may be recycled, so use ownership, not the slot
// number, to identify the pixels in the in-flight GPU cache.
struct RayAlphaMap {
    static constexpr std::uint32_t kMaxSide = 1024;
    std::uint32_t dimensions{};
    std::vector<std::uint32_t> pixels;
};
using RayAlphaSource = std::shared_ptr<const RayAlphaMap>;
RayAlphaSource CaptureRayAlpha(const EngineTexture& texture);

} // namespace engine

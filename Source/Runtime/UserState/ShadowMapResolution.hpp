#pragma once
#include <cstdint>

namespace engine {
inline constexpr uint32_t kDefaultShadowMapResolution = 4096;
inline constexpr uint32_t kShadowMapResolutions[] = {1024, 2048, kDefaultShadowMapResolution};

constexpr uint32_t ValidatedShadowMapResolution(uint32_t resolution) {
    for (const auto supported : kShadowMapResolutions)
        if (resolution == supported) return resolution;
    return kDefaultShadowMapResolution;
}
} // namespace engine

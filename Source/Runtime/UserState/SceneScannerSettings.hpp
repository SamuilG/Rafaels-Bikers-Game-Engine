#pragma once

#include <cstdint>

namespace engine {

enum class GaussianScanTemplate : std::uint32_t {
    Horizontal = 0,
    Vertical = 1,
    Staggered = 2,
    Spiral = 3
};

struct SceneScannerSettings {
    static constexpr int MinGaussianSampleCount = 20736;
    static constexpr int DefaultGaussianSampleCount = 950'000;
    static constexpr int MaxGaussianSampleCount = 1'000'000;
    static constexpr float MinRestrictedMinRadiusPixels = 0.5f;
    static constexpr float DefaultRestrictedMinRadiusPixels = 3.0f;
    static constexpr float MaxRestrictedMinRadiusPixels = 5.0f;

    int gaussianSampleCount = DefaultGaussianSampleCount;
    float restrictedMinRadiusPixels = DefaultRestrictedMinRadiusPixels;
    GaussianScanTemplate gaussianScanTemplate = GaussianScanTemplate::Horizontal;
    bool operator==(const SceneScannerSettings&) const = default;
};

} // namespace engine

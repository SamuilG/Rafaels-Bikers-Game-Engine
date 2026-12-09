#pragma once

namespace engine {

struct SceneScannerSettings {
    static constexpr int MinGaussianSampleCount = 20736;
    static constexpr int DefaultGaussianSampleCount = 950'000;
    static constexpr int MaxGaussianSampleCount = 1'000'000;
    static constexpr float MinRestrictedMinRadiusPixels = 0.5f;
    static constexpr float DefaultRestrictedMinRadiusPixels = 3.0f;
    static constexpr float MaxRestrictedMinRadiusPixels = 5.0f;

    int gaussianSampleCount = DefaultGaussianSampleCount;
    float restrictedMinRadiusPixels = DefaultRestrictedMinRadiusPixels;
    bool operator==(const SceneScannerSettings&) const = default;
};

} // namespace engine

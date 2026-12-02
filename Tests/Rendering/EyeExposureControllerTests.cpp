#include "Runtime/Renderer/RenderUtilities/EyeExposureController.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace engine;

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void Near(float actual, double expected, const char* message, double tolerance = 0.0001) {
    if (std::isfinite(actual) && std::abs(actual - expected) <= tolerance) return;
    std::cerr << actual << " vs " << expected << '\n';
    throw std::runtime_error(message);
}

auto SceneForExposure(double exposure) {
    return std::array{static_cast<float>(std::log2(0.18 / exposure))};
}

void TestMetering() {
    EyeExposureController controller;
    EyeAdaptationSettings settings;
    settings.enabled = true;
    std::array<float, 20> logs{};
    const float logDim = std::log2(0.18f), logBright = std::log2(0.72f);
    for (std::size_t i = 0; i < logs.size(); ++i)
        logs[i] = i < 2 ? -16.0f : i >= 18 ? 16.0f : i < 10 ? logDim : logBright;
    auto status = controller.Update(settings, 1.0f, 0.0f, logs);
    Require(status.hasMeasurement, "Histogram did not accept valid log samples.");
    Near(status.sceneLuminance, 0.36, "Meter must use a trimmed geometric mean.");
    Near(status.targetExposure, 0.50, "HDR middle grey must be 0.18 after exposure.");

    settings.lowPercent = 25.0f;
    settings.highPercent = 100.0f;
    status = controller.Update(settings, 1.0f, 0.0f, std::array{0.0f, 2.0f});
    Near(status.sceneLuminance, std::exp2(4.0 / 3.0), "Percentile endpoints require proportional bin coverage.");
    settings.lowPercent = 1.0f;
    settings.highPercent = 100.0f;
    status = controller.Update(settings, 1.0f, 0.0f, std::array{0.1f});
    Near(status.sceneLuminance, std::exp2(0.1), "Singleton bins retain the measured log value.");
    std::cout << "[PASS] Log-luminance metering, outlier rejection and fractional percentiles.\n";
}

void TestResponse() {
    EyeAdaptationSettings settings;
    settings.enabled = true;
    const auto shadow = SceneForExposure(8.0);
    const auto sun = SceneForExposure(0.125);

    EyeExposureController darker, brighter;
    const auto sunStatus = brighter.Update(settings, 1.0f, 0.25f, sun);
    const auto shadowStatus = darker.Update(settings, 1.0f, 0.25f, shadow);
    Near(sunStatus.exposure, std::exp2(-0.75), "Moving into light must lower exposure using speedUp.");
    Near(shadowStatus.exposure, std::exp2(0.375), "Moving into shadow must raise exposure using speedDown.");
    Require(sunStatus.targetExposure < sunStatus.exposure && shadowStatus.exposure < shadowStatus.targetExposure,
        "Exposure adaptation overshot its target.");

    settings.speedDown = 2.0f;
    EyeExposureController whole, split;
    const auto nearShadow = SceneForExposure(2.0);
    const auto oneStep = whole.Update(settings, 0.5f, 1.0f, nearShadow);
    auto smallSteps = split.Update(settings, 0.5f, 0.25f, nearShadow);
    for (int step = 0; step < 3; ++step) smallSteps = split.Update(settings, 0.5f, 0.25f, {});
    Near(oneStep.exposure, std::exp2(1.0 - std::exp(-1.0)), "Analytic adaptation must continue smoothly into its near-stop response.");
    Near(smallSteps.exposure, oneStep.exposure, "Exposure must be invariant to time step subdivision across the crossover.");
    Near(split.Update(settings, 0.5f, 10.0f, {}).exposure, 2.0, "Exposure must settle at its latest target.");

    settings.speedDown = 0.0f;
    darker.Reset();
    Near(darker.Update(settings, 1.0f, 5.0f, shadow).exposure, 1.0, "Zero speed must hold the current exposure.");
    std::cout << "[PASS] Asymmetric exposure response, initial ramp, crossover and elapsed-time invariance.\n";
}

void TestSettingsAndReset() {
    EyeExposureController controller;
    EyeAdaptationSettings settings;
    constexpr float manual = 2.0f;
    const auto shadow = SceneForExposure(64.0);
    const auto sun = SceneForExposure(0.03125);
    const auto invalid = std::array{-100.0f, 17.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()};
    auto status = controller.Update(settings, manual, 1.0f, sun);
    Require(!status.hasMeasurement && status.exposure == manual && status.targetExposure == manual,
        "Disabled Eye Adaptation must use the manual exposure.");
    settings.enabled = true;
    status = controller.Update(settings, manual, 1.0f, invalid);
    Require(!status.hasMeasurement && status.exposure == manual, "Invalid metering must use the manual fallback before the first sample.");

    settings.minEv = -1.0f;
    settings.maxEv = 1.0f;
    status = controller.Update(settings, manual, -1.0f, shadow);
    Near(status.exposure, manual, "Negative elapsed time must not change exposure.");
    Near(status.targetExposure, 4.0f, "Maximum EV must be relative to the manual exposure reference.");
    status = controller.Update(settings, manual, std::numeric_limits<float>::quiet_NaN(), sun);
    Near(status.exposure, manual, "Invalid elapsed time must not change exposure.");
    Near(status.targetExposure, 1.0f, "Minimum EV must be relative to the manual exposure reference.");
    const auto retained = controller.Update(settings, manual, 0.125f, invalid);
    Require(retained.hasMeasurement && retained.targetExposure == status.targetExposure && retained.sceneLuminance == status.sceneLuminance,
        "An empty or invalid readback must retain the last valid metering.");
    Require(retained.exposure < status.exposure, "Exposure must keep approaching the last valid target without a new measurement.");

    settings.compensation = 1.0f;
    status = controller.Update(settings, manual, 0.0f, SceneForExposure(1.5));
    Near(status.targetExposure, 3.0f, "One stop of compensation must double the unclamped target exposure.");
    settings.minEv = settings.maxEv = 1.0f;
    Near(controller.Update(settings, manual, 0.0f, {}).exposure, 4.0f, "Live limits must clamp current exposure immediately.");

    settings.enabled = false;
    status = controller.Update(settings, manual, 0.0f, {});
    Require(!status.hasMeasurement && status.exposure == manual, "Disabling adaptation must clear the active exposure and measurement.");
    settings.enabled = true;
    status = controller.Update(settings, manual, 0.0f, {});
    Require(!status.hasMeasurement && status.exposure == manual, "Re-enabling adaptation must wait for a fresh readback.");
    controller.Update(settings, manual, 1.0f, shadow);
    controller.Reset();
    status = controller.Update(settings, manual, 0.0f, {});
    Require(!status.hasMeasurement && status.exposure == manual, "Scene reset must invalidate the previous measurement.");
    std::cout << "[PASS] Manual fallback, asynchronous gaps, EV limits, compensation and history reset.\n";
}
} // namespace

int main() try {
    TestMetering();
    TestResponse();
    TestSettingsAndReset();
    return 0;
}
catch (const std::exception& error) {
    std::cerr << "[FAIL] " << error.what() << '\n';
    return 1;
}

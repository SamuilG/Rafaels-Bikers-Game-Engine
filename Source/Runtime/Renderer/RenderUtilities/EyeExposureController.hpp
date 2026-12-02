#pragma once

#include "../../UserState/RenderSettings.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

namespace engine {

class EyeExposureController {
public:
    void Reset() {
        mLogLuminance.reset();
        mLogExposure = 0.0;
    }

    EyeAdaptationStatus Update(const EyeAdaptationSettings& settings, float manualExposure, float dt,
        std::span<const float> logLuminanceSamples) {
        const float reference = std::isfinite(manualExposure) && manualExposure > 0.0f
            ? manualExposure : RenderSettings{}.bloomExposure;
        EyeAdaptationStatus status{};
        status.exposure = status.targetExposure = reference;
        if (!settings.enabled) {
            Reset();
            return status;
        }

        const bool hadMeasurement = mLogLuminance.has_value();
        if (const auto logLuminance = Meter(settings, logLuminanceSamples))
            mLogLuminance = logLuminance;
        if (!mLogLuminance) return status;

        constexpr EyeAdaptationSettings defaults;
        const double referenceEv = std::log2(double(reference));
        const auto [minAdjustment, maxAdjustment] = std::minmax({
            std::clamp(FiniteOr(settings.minEv, defaults.minEv), -12.0f, 12.0f),
            std::clamp(FiniteOr(settings.maxEv, defaults.maxEv), -12.0f, 12.0f)});
        const double minExposureEv = referenceEv + minAdjustment;
        const double maxExposureEv = referenceEv + maxAdjustment;
        const double compensation = std::clamp(FiniteOr(settings.compensation, defaults.compensation), -6.0f, 6.0f);
        const double targetEv = std::clamp(std::log2(0.18) - *mLogLuminance + compensation, minExposureEv, maxExposureEv);
        mLogExposure = std::clamp(hadMeasurement ? mLogExposure : referenceEv, minExposureEv, maxExposureEv);
        const double speed = targetEv < mLogExposure ? FiniteOr(settings.speedUp, defaults.speedUp)
                                                      : FiniteOr(settings.speedDown, defaults.speedDown);
        const double travel = std::max(speed, 0.0) * std::max(FiniteOr(dt, 0.0f), 0.0f);
        mLogExposure = Adapt(mLogExposure, targetEv, travel);

        status.hasMeasurement = true;
        status.sceneLuminance = static_cast<float>(std::exp2(*mLogLuminance));
        status.exposure = ToExposure(mLogExposure);
        status.targetExposure = ToExposure(targetEv);
        return status;
    }

private:
    static float FiniteOr(float value, float fallback) {
        return std::isfinite(value) ? value : fallback;
    }

    static float ToExposure(double ev) {
        return static_cast<float>(std::clamp(std::exp2(ev),
            double(std::numeric_limits<float>::denorm_min()), double(std::numeric_limits<float>::max())));
    }

    static double Adapt(double currentEv, double targetEv, double travel) {
        // Move at a constant EV/s outside one stop. Inside, decay the remaining
        // difference exponentially. Solving both segments keeps the transition
        // smooth and independent of how elapsed time is split across frames.
        constexpr double crossover = 1.0;
        const double difference = targetEv - currentEv;
        const double distance = std::abs(difference);
        const double farDistance = std::max(distance - crossover, 0.0);
        if (travel <= farDistance) return currentEv + std::copysign(travel, difference);
        const double remaining = std::min(distance, crossover) * std::exp((farDistance - travel) / crossover);
        return targetEv - std::copysign(remaining, difference);
    }

    static std::optional<double> Meter(const EyeAdaptationSettings& settings, std::span<const float> samples) {
        if (samples.empty()) return std::nullopt;

        // Each bin retains the mean of its actual samples. Fractional overlap
        // at percentile boundaries avoids over-weighting a partially kept bin.
        struct Bin { double sum = 0.0; std::size_t count = 0; };
        constexpr float minLog = -16.0f;
        constexpr float maxLog = 16.0f;
        constexpr std::size_t binCount = 128;
        std::array<Bin, binCount> histogram{};
        std::size_t count = 0;
        for (const float sample : samples) {
            if (!std::isfinite(sample) || sample < minLog || sample > maxLog) continue;
            const auto index = static_cast<std::size_t>((sample - minLog) * (binCount / (maxLog - minLog)));
            auto& bin = histogram[std::min(index, binCount - 1)];
            bin.sum += sample;
            ++bin.count;
            ++count;
        }
        if (!count) return std::nullopt;

        constexpr EyeAdaptationSettings defaults;
        const double lowPercent = std::clamp(FiniteOr(settings.lowPercent, defaults.lowPercent), 0.0f, 99.0f);
        const double highPercent = std::clamp(double(FiniteOr(settings.highPercent, defaults.highPercent)), lowPercent + 1.0, 100.0);
        const double lower = lowPercent * count / 100.0;
        const double upper = highPercent * count / 100.0;
        double position = 0.0;
        double weightedSum = 0.0;
        for (const auto& bin : histogram) {
            const double end = position + bin.count;
            const double overlap = std::min(upper, end) - std::max(lower, position);
            if (overlap > 0.0) weightedSum += overlap * (bin.sum / bin.count);
            if (end >= upper) break;
            position = end;
        }
        return weightedSum / (upper - lower);
    }

    std::optional<double> mLogLuminance;
    double mLogExposure = 0.0;
};

} // namespace engine

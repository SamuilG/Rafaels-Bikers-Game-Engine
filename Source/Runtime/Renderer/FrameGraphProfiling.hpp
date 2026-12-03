#pragma once
#include "FrameGraph.hpp"
#include <cmath>
#include <span>

namespace engine {
class ProfileHash {
public:
    uint64_t value = 14695981039346656037ull;
    void Bytes(const void* pointer, size_t count) {
        const auto* bytes = static_cast<const unsigned char*>(pointer);
        for (size_t i = 0; i < count; ++i) { value ^= bytes[i]; value *= 1099511628211ull; }
    }
    template<class T> void Add(const T& value) { Bytes(&value, sizeof(value)); }
    void Text(const std::string& value) { Bytes(value.data(), value.size()); Add(value.size()); }
};
inline uint64_t PassLayoutSignature(const FrameGraph& graph) {
    ProfileHash hash;
    for (const auto& pass : graph.passes) {
        hash.Text(pass.name); hash.Text(pass.category);
        hash.Add(pass.viewportWidth); hash.Add(pass.viewportHeight);
    }
    return hash.value;
}
inline bool SameProfileLayout(const FrameGraph& a, const FrameGraph& b) {
    return a.profileContext.renderer == b.profileContext.renderer && a.profileContext.settings == b.profileContext.settings &&
        PassLayoutSignature(a) == PassLayoutSignature(b);
}
inline bool ComparableProfiles(const FrameGraph::ProfileSummary& a, const FrameGraph::ProfileSummary& b) {
    return a.samples >= 30 && b.samples >= 30 && a.stableScene && b.stableScene &&
        a.context.settings == b.context.settings && a.context.sceneCamera == b.context.sceneCamera;
}
// CPU-only histories. Snapshot data contains no query pools or live GPU objects.
class FrameGraphProfiling {
public:
    static constexpr size_t Capacity = 120;
    template<class Result> void Complete(FrameGraph& graph, const Result& result) {
        if (result.frame != graph.frame || !result.totalMs || !std::isfinite(*result.totalMs) || *result.totalMs < 0) {
            graph.gpu = {}; for (auto& pass : graph.passes) pass.gpu = {};
            graph.timingState = FrameGraph::TimingState::Unavailable; return;
        }
        graph.gpu.milliseconds = result.totalMs;
        graph.timingState = result.overflow ? FrameGraph::TimingState::Overflow : FrameGraph::TimingState::Ready;
        for (const auto& sample : result.passes) if (sample.pass < graph.passes.size() && Valid(sample.milliseconds))
            graph.passes[sample.pass].gpu.milliseconds = sample.milliseconds;
        auto& history = mProfiles[graph.profileContext.renderer == "Deferred" ? 1 : 0];
        const auto layout = PassLayoutSignature(graph);
        if (history.layout != layout || history.context.settings != graph.profileContext.settings) {
            history = {}; history.layout = layout; history.passes.resize(graph.passes.size());
        }
        history.context = graph.profileContext;
        history.total.Add(*result.totalMs);
        history.fingerprints[history.fingerprintNext] = graph.profileContext.sceneCamera;
        history.fingerprintNext = (history.fingerprintNext + 1) % Capacity;
        for (size_t i = 0; i < graph.passes.size(); ++i) {
            if (graph.passes[i].gpu.milliseconds) history.passes[i].Add(*graph.passes[i].gpu.milliseconds);
            history.passes[i].Decorate(graph.passes[i].gpu);
        }
        history.total.Decorate(graph.gpu);
        graph.comparison = Summaries();
    }
    std::array<FrameGraph::ProfileSummary, 2> Summaries() const {
        std::array<FrameGraph::ProfileSummary, 2> result;
        for (size_t i = 0; i < result.size(); ++i) {
            const auto& history = mProfiles[i]; auto& output = result[i];
            output.context = history.context; output.samples = uint32_t(history.total.count);
            if (!output.samples) continue;
            output.averageMs = history.total.Mean(); output.p95Ms = history.total.Percentile95();
            output.stableScene = std::all_of(history.fingerprints.begin(), history.fingerprints.begin() + output.samples,
                [&](auto value) { return value == history.context.sceneCamera; });
        }
        return result;
    }
    void Reset() { mProfiles = {}; }
private:
    static bool Valid(double value) { return std::isfinite(value) && value >= 0; }
    struct History {
        std::array<double, Capacity> values{};
        size_t next = 0, count = 0;
        double sum = 0;
        void Add(double value) {
            if (!Valid(value)) return;
            if (count == Capacity) sum -= values[next]; else ++count;
            values[next] = value; sum += value; next = (next + 1) % Capacity;
        }
        double Mean() const { return count ? sum / double(count) : 0; }
        double Percentile95() const {
            auto sorted = values; std::sort(sorted.begin(), sorted.begin() + count);
            return count ? sorted[size_t(std::ceil(double(count) * .95)) - 1] : 0;
        }
        void Decorate(FrameGraph::Metric& metric) const {
            metric.samples = uint32_t(count); metric.averageMs = Mean();
            metric.peakMs = count ? *std::max_element(values.begin(), values.begin() + count) : 0;
        }
    };
    struct Profile {
        FrameGraph::ProfileContext context;
        uint64_t layout = 0;
        History total;
        std::vector<History> passes;
        std::array<uint64_t, Capacity> fingerprints{};
        size_t fingerprintNext = 0;
    };
    std::array<Profile, 2> mProfiles;
};
}

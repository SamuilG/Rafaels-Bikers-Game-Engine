#include "Runtime/Renderer/FrameGraphProfiling.hpp"
#include <iostream>

using namespace engine;
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
struct Result {
    struct Sample { uint32_t pass; double milliseconds; };
    uint64_t frame; std::optional<double> totalMs; std::vector<Sample> passes; bool overflow = false;
};
int main() try {
    FrameGraphProfiling history;
    auto capture = [&](bool deferred, uint64_t frame, uint64_t settings = 11, uint64_t scene = 99) {
        FrameGraph graph; graph.Begin("Static view", frame); graph.AddPass(deferred ? "G-buffer" : "Forward"); graph.AddPass("Present", "Present");
        graph.profileContext.renderer = deferred ? "Deferred" : "Forward"; graph.profileContext.settings = settings; graph.profileContext.sceneCamera = scene;
        const double value = deferred ? 2 : 3;
        history.Complete(graph, Result{frame, value, {{0,value}}}); return graph;
    };
    auto first = capture(false, 1); Require(first.gpu.samples == 1 && first.gpu.averageMs == 3 && !first.passes[1].gpu.milliseconds, "Warmup or non-GPU presentation is incorrect");
    FrameGraph graph;
    for (uint64_t i = 0; i < 250; ++i) graph = capture(false, i + 2);
    Require(graph.gpu.samples == 120 && graph.gpu.averageMs == 3 && graph.passes[0].gpu.peakMs == 3, "History rollover changed the window");
    for (uint64_t i = 0; i < 30; ++i) graph = capture(true, i + 300);
    Require(ComparableProfiles(graph.comparison[0],graph.comparison[1]), "Matching frozen scene/config captures were not comparable");
    graph = capture(true, 331, 11, 100);
    Require(!ComparableProfiles(graph.comparison[0],graph.comparison[1]), "Moving/changed scenes were compared as equal");
    graph = capture(true, 332, 12, 99);
    Require(graph.gpu.samples == 1 && !ComparableProfiles(graph.comparison[0],graph.comparison[1]), "Different AA/effect settings mixed histories");
    const auto count = history.Summaries()[1].samples;
    history.Complete(graph, Result{999,1,{{0,1}}}); Require(graph.timingState == FrameGraph::TimingState::Unavailable && history.Summaries()[1].samples == count, "A delayed result was attached to another frame");
    history.Complete(graph, Result{graph.frame,std::nullopt,{}}); Require(history.Summaries()[1].samples == count, "Missing queries became zero-duration samples");
    history.Reset(); Require(history.Summaries()[0].samples == 0 && history.Summaries()[1].samples == 0, "Reset retained old path captures");
    std::cout << "PASS timing warmup/rollover, per-path histories, matched comparison, changing scene/settings rejection and exact-frame publication\n";
    return 0;
} catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }

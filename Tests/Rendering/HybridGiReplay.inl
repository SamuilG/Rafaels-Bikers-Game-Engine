// Use the same pose sequence, capture code and timestamp retirement as the
// three-technique comparison. Only the continuation of the diffuse path varies.
struct RestirGiReplayLane {
    const char* name;
    RtgiTechnique technique;
    bool cache = false;
    int percent = 0;
};

static constexpr RestirGiReplayLane hybridGiLanes[]{
    {"single",RtgiTechnique::RestirGi},
    {"cache",RtgiTechnique::RestirGi,true},
    {"hybrid25",RtgiTechnique::RestirGi,false,25},
    {"hybrid100",RtgiTechnique::RestirGi,false,100}
};

// Capture allocation sizes and scheduled work at submission. Ray totals
// come from the GPU when the fence for this same flight slot has signalled.
struct HybridGiSubmission {
    uint64_t cacheBytes{}, secondBytes{}, secondBudget{};
    uint32_t probes{}, updated{};

    void Record(const RtgiStatus& rt) {
        cacheBytes = rt.cache.bytes;
        secondBytes = rt.secondBounceBytes;
        secondBudget = rt.secondBounceRayBudget;
        probes = rt.cache.probeCount;
        updated = rt.cache.updated;
    }

    uint32_t Retire(std::ofstream& frames, const RestirGiReplayLane& lane, const RtgiStatus& rt,
                    const FrameGraph& graph, const RtgiTimes& times) const {
        const bool hybrid = lane.percent != 0;
        const uint32_t rays = hybrid ? rt.secondBounceRays : 0;
        const uint32_t probeRays = updated ? rt.cache.retiredRayCount : 0;
        Require(secondBudget == uint64_t(640*360)*lane.percent/100 &&
            (secondBytes != 0) == hybrid && (!hybrid || rt.secondBounceCountValid) &&
            rays <= secondBudget && probeRays <= updated*32u, "Invalid hybrid GI counters or exceeded ray budget");
        double filter = 0;
        for (const auto& pass : graph.passes)
            if (pass.name == "RTGI second bounce resolve") filter += pass.gpu.milliseconds.value_or(0);
        Require((filter>0) == hybrid, "Missing or unexpected second-bounce filter");
        frames << ',' << times.rtgi << ',' << times.ddgi << ',' << filter << ',' << cacheBytes
               << ',' << secondBytes << ',' << secondBudget << ',' << rays << ',' << int(hybrid)
               << ',' << probes << ',' << updated << ',' << probeRays;
        return rays;
    }
};

static void CaptureHybridGiDiagnostics(RenderSystem& renderer, const fs::path& output, int pose,
                                       const auto& select, const auto& submit) {
    using View = RtgiBounceView;
    struct Diagnostic { const char* name; View view; };
    constexpr Diagnostic views[]{
        {"first",View::First}, {"second",View::Second}, {"cache",View::Cache},
        {"traced",View::Traced}, {"budget",View::Budget}, {"confidence",View::Confidence},
        {"history",View::History}
    };
    auto& state = RayQueryTestAccess::State(renderer);
    for (const auto lane : hybridGiLanes) {
        if (!lane.percent) continue;
        select(lane,true);
        for (int i=0; i<96; ++i) submit(pose);
        for (const auto diagnostic : views) {
            state.render.rtgi.bounceView = diagnostic.view;
            for (int i=0; i<24; ++i) submit(pose);
            const auto path = output / (std::string(lane.name)+"-"+diagnostic.name+".png");
            const auto image = RayQueryTestAccess::Read(renderer,path);
            Require(image.rgb.size() == 1280*720*3 && state.render.rtgi.BounceInspecting(),
                "Invalid second-bounce diagnostic capture");
        }
    }
}

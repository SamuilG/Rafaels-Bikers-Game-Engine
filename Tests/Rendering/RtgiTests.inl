enum class RtgiPath { Ddgi, Ssgi, Rtgi, Off };

void ConfigureRtgiComparison(RenderSettings& r, RtgiPath requested) {
    r.giEnabled = true;
    r.eyeAdaptation.enabled = false;
    r.giLighting = {};
    r.giLighting.mode = GiLightingMode::Unified;
    r.giLighting.quality = GiQuality::Balanced;
    r.giLighting.intensity = r.giLighting.skyIntensity = 1.f;
    r.ddgi = {};
    r.ssgi = {};
    r.rtgi = {};
    r.ddgi.enabled = requested == RtgiPath::Ddgi;
    r.ddgi.skinnedOcclusion = r.ddgi.skinnedBounce = false;
    r.ssgi.enabled = requested == RtgiPath::Ssgi;
    r.ssgi.method = ScreenSpaceGiMethod::VisibilitySlices;
    r.rtgi.enabled = requested == RtgiPath::Rtgi;
    r.rtgi.fallback = true;
}

void CheckRtgiPath(RenderSystem& renderer, const std::string& id, RtgiPath path, bool fallback = false,
                   VkExtent2D extent = {1280,720}) {
    const auto& state = RayQueryTestAccess::State(renderer);
    const auto& r = state.render;
    const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
    const auto& c = state.capabilities;
    const auto& rt = c.rtgi;
    const bool probes = path == RtgiPath::Ddgi, screen = path == RtgiPath::Ssgi, traced = path == RtgiPath::Rtgi;
    const bool expected = c.ddgi.active == probes && HasPass(g, "DDGI composite") == probes &&
        HasPass(g, "SSGI upsample / HDR composition") == screen && rt.active == traced &&
        HasPass(g, "RTGI trace") == traced && HasPass(g, "RTGI temporal resolve") == traced &&
        HasPass(g, "RTGI spatial filter") == traced && HasPass(g, "RTGI HDR composition") == traced;
    if (!expected) {
        std::cerr << id << " frame " << g.frame << " expected DDGI/SSGI/RTGI " << probes << '/' << screen
                  << '/' << traced << " RTGI status " << rt.message << '\n';
        for (const auto& pass : g.passes) std::cerr << pass.category << "  " << pass.name << '\n';
        throw std::runtime_error("Unexpected GI pass selection");
    }
    if (traced) {
        const unsigned divisor = r.rtgi.halfResolution ? 2 : 1;
        Require(c.rayQueryEnabled && c.rayQuery.active && rt.width == extent.width / divisor && rt.height == extent.height / divisor &&
            rt.rayBudget == uint64_t(rt.width) * rt.height * r.rtgi.samples, "RTGI primary budget mismatch");
    }
    if (fallback) Require(!c.rayQueryEnabled && !c.rayQuery.bytes && !c.rayQuery.active &&
        !HasPass(g, "DDGI trace") && !HasPass(g, "RT reflections trace") && !HasPass(g, kContactTrace),
        "Unavailable RTGI device retained RT work");
}

struct RtgiTimes {
    double ddgi{}, ssgi{}, rtgi{}, emitters{}, trace{}, temporal{}, spatial{}, composite{};
    RtgiTimes(FrameGraph& graph, FrameGraphProfiling& timing, RenderSystem& renderer, RtgiPath path) {
        const bool probes = path == RtgiPath::Ddgi, traced = path == RtgiPath::Rtgi;
        timing.Complete(graph, RayQueryTestAccess::CompletedTiming(renderer));
        Require(graph.timingState == FrameGraph::TimingState::Ready && graph.gpu.milliseconds.value_or(0) > 0,
            "Missing completed RTGI timing");
        for (const auto& pass : graph.passes) {
            const double t = pass.gpu.milliseconds.value_or(0);
            if (pass.category == "DDGI") ddgi += t;
            if (pass.category == "Screen-space GI") ssgi += t;
            if (pass.category == "RTGI") rtgi += t;
            if (pass.name == "DDGI emitters") emitters = t;
            if (pass.name == "RTGI trace") trace = t;
            if (pass.name == "RTGI temporal resolve") temporal = t;
            if (pass.name == "RTGI horizontal filter" || pass.name == "RTGI spatial filter") spatial += t;
            if (pass.name == "RTGI HDR composition") composite = t;
        }
        Require((ddgi > 0) == probes && (ssgi > 0) == (path == RtgiPath::Ssgi) && (rtgi > 0) == traced &&
            (!traced || (trace > 0 && temporal > 0 && spatial > 0 && composite > 0)),
            "Missing or duplicate RTGI comparison timings");
    }
};

// Record before the first synchronous screenshot and between course warps.
// The current speed and camera belong to this submission, not GetFrameGraph(),
// whose timestamps arrive after the next fence for the same flight slot.
struct RtgiMotion {
    static constexpr int first = 40, end = 100;
    struct Sample {
        FrameGraph graph;
        int played{};
        float speed{}, fov{};
        glm::vec3 bike{}, eye{};
        uint64_t budget{};
    };
    std::vector<Sample> pending;
    FrameGraphProfiling timing;
    std::ofstream csv;
    fs::path output;
    GiLightingSettings lighting;
    RtgiSettings tracing;
    float exposure{}, peakSpeed{}, cameraTravel{};
    glm::vec3 firstEye{};
    int count{};

    void Begin(RenderSettings& r, const fs::path& directory) {
        ConfigureRtgiComparison(r, RtgiPath::Rtgi);
        lighting = r.giLighting;
        tracing = r.rtgi;
        exposure = r.bloomExposure;
        output = directory;
        fs::create_directories(output);
        csv.open(output / "motion.csv");
        csv.precision(9);
        csv << "game_frame,frame,bike_speed,bike_x,bike_y,bike_z,camera_x,camera_y,camera_z,fov,"
               "frame_ms,rtgi_ms,trace_ms,temporal_ms,spatial_ms,composite_ms,as_ms,reflections_ms,ray_budget\n";
        Require(csv.good(), "Cannot open RTGI motion data");
    }

    void Record(RenderSystem& renderer, const std::string& level, int played, const PlayerState& player) {
        const auto& state = RayQueryTestAccess::State(renderer);
        const auto& r = state.render;
        Require(UsesRtgi(r) && r.rtgi == tracing && r.giLighting == lighting &&
            !r.eyeAdaptation.enabled && r.bloomExposure == exposure, "Gameplay changed the RTGI comparison preset");
        if (played < 12) return; // let the initial swapchain resize settle
        CheckRtgiPath(renderer, level, RtgiPath::Rtgi);
        const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
        Require(g.warnings.empty() && g.profileContext.width == 1280 && g.profileContext.height == 720 &&
            !state.capabilities.dlssActive, "Invalid live RTGI graph or resolution");
        if (played < first) return;
        if (played == first) {
            const int lag = RayQueryTestAccess::FlightCount(renderer);
            Require(lag > 0, "Missing live RTGI timestamp slots");
            pending.resize(lag);
        }
        auto& row = pending[(played - first) % pending.size()];
        if (row.played) {
            Require(row.played == first + count, "Nonconsecutive RTGI motion samples");
            const RtgiTimes t(row.graph, timing, renderer, RtgiPath::Rtgi);
            const ReflectionTimings reflections(row.graph);
            csv << row.played << ',' << row.graph.frame << ',' << row.speed << ',' << row.bike.x << ',' << row.bike.y
                << ',' << row.bike.z << ',' << row.eye.x << ',' << row.eye.y << ',' << row.eye.z << ',' << row.fov
                << ',' << *row.graph.gpu.milliseconds << ',' << t.rtgi << ',' << t.trace << ',' << t.temporal
                << ',' << t.spatial << ',' << t.composite << ',' << reflections.builds << ',' << reflections.Total()
                << ',' << row.budget << '\n';
            peakSpeed = std::max(peakSpeed, row.speed);
            if (!count) firstEye = row.eye;
            cameraTravel = std::max(cameraTravel, glm::distance(firstEye, row.eye));
            ++count;
            row.played = 0;
        }
        if (played < end) {
            const auto& camera = renderer.GetGameCameraState();
            row.graph.frame = g.frame;
            row.graph.passes = g.passes;
            row.graph.profileContext = g.profileContext;
            row.played = played;
            row.speed = player.bikeSpeed;
            row.bike = player.position;
            row.eye = glm::vec3(camera.camera2world[3]);
            row.fov = camera.cameraFov;
            row.budget = state.capabilities.rtgi.rayBudget;
        }
        if (played == 100 || played == 108 || played == 128)
            RayQueryTestAccess::Read(renderer, output / ("motion-" + std::to_string(played) + ".png"));
    }

    void Finish() {
        csv.flush();
        Require(csv.good() && count == end - first && peakSpeed > 1.f && cameraTravel > .01f,
            "Missing live RTGI timings, bike motion or camera motion");
        std::cout << "PASS RTGI motion n=" << count << " peak speed=" << peakSpeed
                  << " camera displacement=" << cameraTravel << std::endl;
    }
};

// Phase 11.1. No world update between solvers. Fixed camera, manual exposure,
// authored lights and a single set of GI controls across all six viewpoints.
void CheckRtgi(RenderSystem& renderer, const fs::path& root, const std::string& id, bool fallback = false) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    const auto camera = renderer.GetGameCameraState();
    const auto output = root / id;
    fs::create_directories(output);
    std::ofstream frames(output / "frames.csv"), poses(output / "poses.csv");
    frames << "mode,sample,frame,frame_ms,gi_ms,ddgi_ms,ssgi_ms,rtgi_ms,trace_ms,temporal_ms,spatial_ms,"
              "composite_ms,emitters_ms,as_ms,reflections_ms,rays,updated,valid,near_valid,sleeping,ray_budget\n";
    poses << "mode,device,width,height,exposure,eye_adaptation,ibl_total,ibl_diffuse,gi_strength,sky_strength,"
             "trace_width,trace_height,samples,ray_budget,sun_shadows,max_distance,bias,clamp,history_weight,fov";
    for (int i = 0; i < 16; ++i) poses << ",m" << i;
    poses << '\n';
    poses.precision(9);
    const auto tick = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        renderer.Update(0.f);
        Require(renderer.HasPresentedFrame(), "Frozen RTGI frame not presented");
        Require(RayQueryTestAccess::SubmittedGraph(renderer).warnings.empty(), "RTGI frame graph warning");
        const auto& current = renderer.GetGameCameraState();
        Require(current.camera2world == camera.camera2world && current.cameraFov == camera.cameraFov &&
            !r.eyeAdaptation.enabled && r.bloomExposure == saved.bloomExposure && r.environment == saved.environment,
            "Camera, exposure or environment changed during RTGI comparison");
    };
    const auto warm = [&](int count) { for (int i = 0; i < count; ++i) tick(); };
    const auto capture = [&](const std::string& name) {
        return RayQueryTestAccess::Read(renderer, output / (name + ".png"));
    };
    using Path = RtgiPath;
    const auto check = [&](Path path) { CheckRtgiPath(renderer, id, path, fallback); };

    // Retire a graph and its counters together, *before* overwriting its flight
    // slot. DDGI's ray count comes from a delayed GPU readback. RTGI reports
    // the primary upper bound, including skipped pixels but no secondary rays.
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0, "Missing GPU timestamp slots");
    struct Row {
        FrameGraph graph;
        DdgiStatus probes;
        uint64_t budget{};
    };
    std::vector<Row> pending(lag);
    FrameGraphProfiling timing;
    for (auto requested : {Path::Ddgi, Path::Ssgi, Path::Rtgi}) {
        if (fallback && requested != Path::Rtgi) continue;
        const auto path = fallback ? Path::Ssgi : requested;
        const bool probes = path == Path::Ddgi, traced = path == Path::Rtgi;
        const std::string name = fallback ? "unified-fallback" :
            probes ? "unified-ddgi" : traced ? "unified-rtgi" : "unified-ssgi";
        r = saved;
        ConfigureRtgiComparison(r, requested);
        if (probes) ++state.editor.ddgiResetSequence;
        const auto d = ResolveGiLighting(r).ddgi;
        warm(80);
        check(path);
        const auto& info = RayQueryTestAccess::SubmittedGraph(renderer).profileContext;
        const auto rt = state.capabilities.rtgi;
        Require(info.width == 1280 && info.height == 720 && !state.capabilities.dlssActive,
            "Expected native 720p RTGI comparison");
        poses << name << ",\"" << info.device << "\"," << info.width << ',' << info.height << ','
            << r.bloomExposure << ',' << r.eyeAdaptation.enabled << ',' << r.environment.intensity << ','
            << r.environment.diffuseIntensity << ',' << r.giLighting.intensity << ',' << r.giLighting.skyIntensity
            << ',' << (traced ? rt.width : 0) << ',' << (traced ? rt.height : 0) << ',' << (traced ? r.rtgi.samples : 0)
            << ',' << (traced ? rt.rayBudget : 0) << ',' << (traced && r.rtgi.sunShadows) << ',' << r.rtgi.maxDistance
            << ',' << r.rtgi.normalBias << ',' << r.rtgi.radianceClamp << ',' << r.rtgi.historyWeight << ',' << camera.cameraFov;
        for (int j = 0; j < 16; ++j) poses << ',' << camera.camera2world[j / 4][j % 4];
        poses << std::endl;

        constexpr int samples = 80;
        for (int i = 0; i < samples + lag; ++i) {
            tick();
            check(path);
            auto& row = pending[i % lag];
            if (i >= lag) {
                auto& graph = row.graph;
                const RtgiTimes t(graph, timing, renderer, path);
                const auto& p = row.probes;
                const auto rays = probes && p.updated ? state.capabilities.ddgi.retiredRayCount : 0u;
                if (probes) Require(p.valid && p.updated <= unsigned(d.probesPerFrame) &&
                    rays <= p.updated * d.raysPerProbe, "DDGI probe budget exceeded");
                const ReflectionTimings reflections(graph);
                frames << name << ',' << i - lag << ',' << graph.frame << ',' << *graph.gpu.milliseconds
                    << ',' << t.ddgi + t.ssgi + t.rtgi << ',' << t.ddgi << ',' << t.ssgi << ',' << t.rtgi << ',' << t.trace
                    << ',' << t.temporal << ',' << t.spatial << ',' << t.composite << ',' << t.emitters << ',' << reflections.builds
                    << ',' << reflections.Total() << ',' << rays << ',' << p.updated << ',' << p.valid << ','
                    << p.nearValid << ',' << p.sleeping << ',' << row.budget << '\n';
            }
            if (i < samples) {
                const auto& frame = RayQueryTestAccess::SubmittedGraph(renderer);
                row.graph.frame = frame.frame;
                row.graph.passes = frame.passes;
                row.graph.profileContext = frame.profileContext;
                row.probes = probes ? state.capabilities.ddgi : DdgiStatus{};
                row.budget = traced ? state.capabilities.rtgi.rayBudget : 0;
            }
        }
        frames.flush();
        Require(frames.good() && poses.good(), "Writing RTGI timing data failed");

        const auto lit = capture(name + "-lit");
        constexpr int gap = 17; // avoid matching short power-of-two sampling periods
        double litDelta = 0;
        if (traced) {
            warm(gap);
            litDelta = MeanDelta(lit, capture(name + "-lit-later"));
        }
        r.giLighting.debugView = GiDebugView::Indirect;
        warm(traced ? 64 : 12);
        check(path);
        const auto indirect = capture(name + "-indirect");
        if (traced) {
            if (id == "main") Require(*std::max_element(indirect.rgb.begin(), indirect.rgb.end()) > 4,
                "RTGI indirect lighting is empty in Sponza");
            warm(gap);
            const double indirectDelta = MeanDelta(indirect, capture(name + "-indirect-later"));
            std::ofstream stability(output / "stability.csv");
            stability << "mode,gap,lit_mae_rgb8,indirect_mae_rgb8\n" << name << ',' << gap << ','
                      << litDelta << ',' << indirectDelta << std::endl;
            Require(stability.good(), "Writing RTGI stability data failed");
            std::cout << id << " static RGB8 MAE lit=" << litDelta << " indirect=" << indirectDelta << std::endl;
            r.giLighting.debugView = GiDebugView::Sky;
            warm(12);
            capture(name + "-sky");
            r.giLighting.debugView = GiDebugView::Visibility;
            warm(12);
            capture(name + "-visibility");
        }
        r.giLighting.debugView = GiDebugView::Off;
        std::cout << id << " measured " << name << " n=" << samples << std::endl;
    }

    if (fallback) {
        // The inactive SSGI enable flag must neither prevent nor force fallback.
        r.rtgi.fallback = false;
        r.ssgi.enabled = true;
        warm(8);
        check(Path::Off);
        r.rtgi.fallback = true;
        r.ssgi.enabled = false;
        r.ssgi.method = ScreenSpaceGiMethod::RadianceCascades;
        warm(16);
        check(Path::Ssgi);
        Require(HasPass(RayQueryTestAccess::SubmittedGraph(renderer), "RC irradiance resolve"),
            "RTGI fallback ignored the saved SSGI method");
    } else if (id == "main") {
        // RTGI must be able to own the acceleration structures on its own.
        r.ssrEnabled = false;
        r.contactShadows.mode = DirectionalShadowMode::Cascades;
        r.rtgi.fallback = false;
        r.rtgi.halfResolution = false;
        warm(24);
        check(Path::Rtgi);
        Require(!state.capabilities.reflections.active && !state.capabilities.contactShadows.active &&
            !HasPass(RayQueryTestAccess::SubmittedGraph(renderer), "RT reflections trace") &&
            !HasPass(RayQueryTestAccess::SubmittedGraph(renderer), kContactTrace),
            "RTGI unexpectedly enabled another ray query consumer");
        capture("rtgi-full-1spp");
        r.rtgi.halfResolution = true;
        r.rtgi.samples = 4;
        warm(24);
        check(Path::Rtgi);
        capture("rtgi-half-4spp");
        r.rtgi.sunShadows = false;
        r.rtgi.maxDistance = 4.f;
        r.rtgi.normalBias = .05f;
        r.rtgi.radianceClamp = .5f;
        r.rtgi.historyWeight = 0.f;
        warm(12);
        check(Path::Rtgi);
        capture("rtgi-short-no-history");
        r.giLighting.debugView = GiDebugView::Indirect;
        r.giLighting.intensity = r.giLighting.skyIntensity = 0.f;
        warm(12);
        const auto black = capture("rtgi-zero");
        Require(*std::max_element(black.rgb.begin(), black.rgb.end()) < 4, "RTGI retained light at zero gains");
        r.giEnabled = false;
        warm(8);
        check(Path::Off);
    }
    r = saved;
    std::cout << "PASS paired RTGI comparison " << id << (fallback ? " SSGI fallback" : "") << std::endl;
}

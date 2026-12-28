// Phase 11.0. Compare both diffuse solvers in the same frozen game frame.
// Do not run a world update between captures: wheel transforms advance even at dt=0.
void CheckGiLighting(RenderSystem& renderer, const fs::path& root, const std::string& id, bool fallback = false) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    const auto camera = renderer.GetGameCameraState();
    const auto output = root / id;
    fs::create_directories(output);
    std::ofstream frames(output / "frames.csv"), poses(output / "poses.csv");
    frames << "mode,sample,frame,frame_ms,gi_ms,ddgi_ms,ssgi_ms,emitters_ms,as_ms,reflections_ms,"
              "rays,updated,valid,near_valid,sleeping\n";
    poses << "mode,device,width,height,exposure,eye_adaptation,ibl_total,ibl_diffuse,gi_strength,sky_strength,"
             "sky_contribution,probes_per_frame,rays_per_probe,slices,steps,fov";
    for (int i = 0; i < 16; ++i) poses << ",m" << i;
    poses << '\n';
    poses.precision(9);
    const auto tick = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        renderer.Update(0.f);
        Require(renderer.HasPresentedFrame(), "Frozen GI frame was not presented");
        Require(RayQueryTestAccess::SubmittedGraph(renderer).warnings.empty(), "GI frame graph warning");
    };
    const auto warm = [&](int count) {
        for (int i = 0; i < count; ++i) tick();
    };
    const auto checkPath = [&](bool probes) {
        const auto& graph = RayQueryTestAccess::SubmittedGraph(renderer);
        Require(state.capabilities.ddgi.active == probes && HasPass(graph, "DDGI composite") == probes &&
            HasPass(graph, "SSGI upsample / HDR composition") != probes, "Expected exactly one GI solver");
        if (fallback) Require(!state.capabilities.rayQueryEnabled && !state.capabilities.rayQuery.bytes &&
            !HasPass(graph, "DDGI trace"), "GI fallback retained RT work");
    };
    const auto capture = [&](const std::string& name) {
        const auto& current = renderer.GetGameCameraState();
        Require(current.camera2world == camera.camera2world && current.cameraFov == camera.cameraFov,
            "Camera changed during paired GI comparison");
        return RayQueryTestAccess::Read(renderer, output / (name + ".png"));
    };
    // Match timestamps from retired command buffers to their submitted graph.
    // Pass layouts can change mid-run as probes settle and go to sleep.
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0, "Missing GPU timestamp slots");
    struct Row {
        FrameGraph graph;
        DdgiStatus probes;
    };
    std::vector<Row> pending(lag);
    FrameGraphProfiling timing;
    for (bool requestDdgi : {true, false}) {
        if (fallback && !requestDdgi) continue;
        const bool probes = requestDdgi && !fallback;
        r = saved;
        r.giEnabled = r.ssgi.enabled = true;
        r.ddgi.enabled = requestDdgi;
        r.ddgi.skinnedOcclusion = r.ddgi.skinnedBounce = false;
        r.ssgi.method = ScreenSpaceGiMethod::VisibilitySlices;
        r.ssgi.indirectOnly = r.ssgi.skyOcclusion = r.ssgi.skyOnly = false;
        r.ddgi.indirectOnly = r.ddgi.skyOcclusion = r.ddgi.skyOnly = false;
        const auto original = r;
        for (bool unified : {false, true}) {
            const std::string name = std::string(unified ? "unified-" : "legacy-") + (probes ? "ddgi" : "ssgi");
            r.giLighting = {};
            r.giLighting.mode = unified ? GiLightingMode::Unified : GiLightingMode::Legacy;
            const auto effective = ResolveGiLighting(r);
            const auto& d = effective.ddgi;
            const auto& s = effective.ssgi;
            if (unified) {
                RenderSettings reference;
                reference.giLighting.mode = GiLightingMode::Unified;
                reference.ddgi.enabled = requestDdgi;
                reference.ssgi.enabled = true;
                const auto base = ResolveGiLighting(reference);
                Require(d == base.ddgi && s == base.ssgi, "Unified preset depends on saved solver settings");
            }
            if (probes) ++state.editor.ddgiResetSequence;
            warm(80);
            checkPath(probes);
            const auto& info = RayQueryTestAccess::SubmittedGraph(renderer).profileContext;
            Require(info.width == 1280 && info.height == 720 && !state.capabilities.dlssActive,
                "Expected native 720p GI comparison");
            poses << name << ",\"" << info.device << "\"," << info.width << ',' << info.height << ','
                << r.bloomExposure << ',' << r.eyeAdaptation.enabled << ',' << r.environment.intensity << ','
                << r.environment.diffuseIntensity << ',' << (probes ? d.intensity : s.intensity) << ','
                << (probes ? d.skyIntensity : s.skyIntensity) << ',' << (probes ? d.skyContribution : s.skyContribution)
                << ',' << d.probesPerFrame << ',' << d.raysPerProbe << ',' << s.sliceCount << ',' << s.sliceSteps
                << ',' << camera.cameraFov;
            for (int j = 0; j < 16; ++j) poses << ',' << camera.camera2world[j / 4][j % 4];
            poses << std::endl;
            constexpr int samples = 80;
            for (int i = 0; i < samples + lag; ++i) {
                tick();
                checkPath(probes);
                auto& row = pending[i % lag];
                const auto& status = state.capabilities.ddgi;
                if (i >= lag) {
                    auto& graph = row.graph;
                    timing.Complete(graph, RayQueryTestAccess::CompletedTiming(renderer));
                    Require(graph.timingState == FrameGraph::TimingState::Ready && graph.gpu.milliseconds.value_or(0) > 0,
                        "Missing completed GI timing");
                    double ddgi = 0, ssgi = 0, emitters = 0;
                    for (const auto& pass : graph.passes) {
                        const double t = pass.gpu.milliseconds.value_or(0);
                        if (pass.category == "DDGI") ddgi += t;
                        if (pass.category == "Screen-space GI") ssgi += t;
                        if (pass.name == "DDGI emitters") emitters = t;
                    }
                    Require((ddgi > 0) == probes && (ssgi > 0) != probes, "Missing or duplicate solver timings");
                    const auto& p = row.probes;
                    const auto rays = probes && p.updated ? status.retiredRayCount : 0u;
                    if (probes) Require(p.valid && p.updated <= unsigned(d.probesPerFrame) &&
                        rays <= p.updated * d.raysPerProbe, "GI probe budget exceeded");
                    const ReflectionTimings rt(graph);
                    frames << name << ',' << i - lag << ',' << graph.frame << ',' << *graph.gpu.milliseconds
                        << ',' << ddgi + ssgi << ',' << ddgi << ',' << ssgi << ',' << emitters << ',' << rt.builds
                        << ',' << rt.Total() << ',' << rays << ',' << p.updated << ',' << p.valid << ','
                        << p.nearValid << ',' << p.sleeping << '\n';
                }
                if (i < samples) {
                    const auto& frame = RayQueryTestAccess::SubmittedGraph(renderer);
                    row.graph.frame = frame.frame;
                    row.graph.passes = frame.passes;
                    row.graph.profileContext = frame.profileContext;
                    row.probes = status;
                }
            }
            frames.flush();
            Require(frames.good() && poses.good(), "Writing GI timing data failed");
            const auto lit = capture(name + "-lit");
            const bool asleep = probes && state.capabilities.ddgi.sleeping;
            if (unified) r.giLighting.debugView = GiDebugView::Indirect;
            else if (probes) r.ddgi.indirectOnly = true;
            else r.ssgi.indirectOnly = true;
            warm(8);
            capture(name + "-indirect");
            r.ddgi.indirectOnly = r.ssgi.indirectOnly = false;
            if (unified) {
                r.giLighting.debugView = GiDebugView::Sky;
                warm(8);
                capture(name + "-sky");
                r.giLighting.debugView = GiDebugView::Visibility;
                warm(8);
                capture(name + "-visibility");
                r.giLighting.debugView = GiDebugView::Gains;
                warm(8);
                const auto gains = capture(name + "-gains");
                Require(*std::max_element(gains.rgb.begin(), gains.rgb.end()) > 32, "Empty GI gains view");
                if (id == "main") {
                    const auto clean = r;
                    if (asleep) Require(state.capabilities.ddgi.sleeping, "GI diagnostics woke a sleeping grid");
                    r.giLighting.skyIntensity = .25f;
                    warm(6);
                    if (asleep) Require(state.capabilities.ddgi.sleeping, "Receiver sky gain forced a relight");
                    r = clean;
                    r.environment.diffuseIntensity = .01f;
                    r.ddgi.intensity = r.ssgi.intensity = .03f;
                    r.ddgi.skyIntensity = r.ssgi.skyIntensity = .02f;
                    r.giLighting.debugView = GiDebugView::Off;
                    warm(32);
                    const double litDelta = MeanDelta(lit, capture(name + "-lit-override"));
                    std::cout << name << " legacy override lit MAE=" << litDelta << std::endl;
                    Require(litDelta < 2., "Legacy settings affected unified lighting");
                    r.giLighting.debugView = GiDebugView::Gains;
                    r.bloomExposure = .12f;
                    warm(12);
                    const double delta = MeanDelta(gains, capture(name + "-gains-override"));
                    std::cout << name << " legacy override gain MAE=" << delta << std::endl;
                    Require(delta < 1., "Unified gains depend on legacy tuning or exposure");
                    r = clean;
                    for (auto quality : {GiQuality::Low, GiQuality::High}) {
                        r.giLighting.quality = quality;
                        r.giLighting.debugView = GiDebugView::Off;
                        warm(24);
                        checkPath(probes);
                        if (probes) Require(state.capabilities.ddgi.updated <=
                            unsigned(ResolveGiLighting(r).ddgi.probesPerFrame), "DDGI quality switch exceeded budget");
                    }
                    if (!probes) for (auto method : {ScreenSpaceGiMethod::RayMarch, ScreenSpaceGiMethod::RadianceCascades}) {
                        r.ssgi.method = method;
                        warm(20);
                        checkPath(false);
                        Require(HasPass(RayQueryTestAccess::SubmittedGraph(renderer), "RC irradiance resolve") ==
                            (method == ScreenSpaceGiMethod::RadianceCascades), "SSGI method switch failed");
                    }
                    r = clean;
                    r.iblEnabled = false;
                    r.environment.ignoreSceneOverride = true;
                    warm(12);
                    checkPath(probes);
                    const auto noIbl = capture(name + "-gains-no-ibl");
                    int skyPeak = 0;
                    for (size_t i = 1; i < noIbl.rgb.size(); ++i)
                        if (i % 3 != 0) skyPeak = std::max(skyPeak, int(noIbl.rgb[i]));
                    Require(skyPeak < 4, "IBL disabled but sky gain still active");
                    r = clean;
                    r.giLighting.intensity = r.giLighting.skyIntensity = 0.f;
                    r.giLighting.debugView = GiDebugView::Indirect;
                    warm(12);
                    const auto black = capture(name + "-zero");
                    Require(*std::max_element(black.rgb.begin(), black.rgb.end()) < 4,
                        "Zero GI intensity left residual indirect lighting");
                    r = clean;
                }
                // Preview the eye meter's steady-state target. Advancing dt
                // would also advance the bike's follow camera and its FOV.
                if (!fallback && id != "corner") {
                    const auto fixed = r;
                    r.giLighting.debugView = GiDebugView::Off;
                    r.eyeAdaptation = {};
                    r.eyeAdaptation.enabled = true;
                    warm(16);
                    const auto meter = state.renderStats.eyeAdaptation;
                    Require(meter.hasMeasurement && meter.targetExposure > 0.f, "GI eye meter has no data");
                    r.eyeAdaptation.enabled = false;
                    r.bloomExposure = meter.targetExposure;
                    warm(12);
                    capture(name + "-adapted");
                    std::cout << id << " " << name << " adapted=" << state.renderStats.eyeAdaptation.exposure
                              << " target=" << meter.targetExposure << std::endl;
                    r = fixed;
                }
                r.giLighting = {};
                warm(8);
                checkPath(probes);
                const auto restored = ResolveGiLighting(r);
                Require(restored.ddgi == original.ddgi && restored.ssgi == original.ssgi,
                    "Unified mode overwrote legacy solver settings");
            }
            Require(r.bloomExposure == saved.bloomExposure && r.environment == saved.environment,
                "GI comparison changed authored exposure or environment");
            std::cout << id << " measured " << name << " n=" << samples << std::endl;
        }
    }
    r = saved;
    std::cout << "PASS paired GI lighting " << id << (fallback ? " SSGI fallback" : "") << std::endl;
}

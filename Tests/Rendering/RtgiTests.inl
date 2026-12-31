enum class RtgiPath { Ddgi, Ssgi, Rtgi, Off };

void ConfigureRtgiComparison(RenderSettings& r, RtgiPath requested) {
    r.giEnabled = true;
    // The independent DI sampler owns the light index when enabled. Keep
    // this comparison on the RTGI emitter path even in newer Leeds saves.
    r.independentEmitters = false;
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
    if (guidedRtgi && r.rtgi.enabled) r.rtgi.technique = RtgiTechnique::VarianceGuided;
    r.rtgi.ddgiCache = cacheRtgi && r.rtgi.enabled;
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
    if (cacheRtgi) {
        const auto& p = rt.cache;
        const auto settings = ResolveRtgiCache(r);
        const bool cached = traced && settings.enabled;
        if (cached && !p.active) std::cerr << "Cache unavailable: " << p.message << std::endl;
        Require(cached == p.active && (probes || !HasPass(g, "DDGI emitters")) &&
            (probes || HasPass(g, "DDGI trace") == (cached && p.updated > 0)) &&
            (probes || HasPass(g, "DDGI integrate") == (cached && p.updated > 0)),
            "Unexpected probe update or duplicate emitter resolve");
        if (cached) Require(p.probeCount && p.bytes && !p.emitterCount && p.updated <= unsigned(settings.probesPerFrame) &&
            (p.updated || p.sleeping), "Missing cache or exceeded probe budget");
    }
    if (traced) {
        const unsigned divisor = r.rtgi.halfResolution ? 2 : 1;
        Require(c.rayQueryEnabled && c.rayQuery.active && rt.width == (extent.width+divisor-1) / divisor &&
            rt.height == (extent.height+divisor-1) / divisor &&
            rt.rayBudget == uint64_t(rt.width) * rt.height * r.rtgi.samples, "RTGI primary budget mismatch");
        Require(rt.skinnedCount == (r.rtgi.UsesSkins() ? c.rayQuery.skinnedInstances : 0u), "RTGI did not obey its skin mask");
        const uint64_t cells = uint64_t(rt.width)*rt.height, rate = r.rtgi.emitterRate;
        Require(rt.emitterRayBudget <= (cells/4)*rate + std::min(cells%4, rate) &&
            ((r.rtgi.Guided() && r.rtgi.sampleEmitters) || (!rt.emitterCount && !rt.emitterRayBudget)),
            "Unexpected RTGI light index or sampling ceiling");
    }
    if (fallback) Require(!c.rayQueryEnabled && !c.rayQuery.bytes && !c.rayQuery.active &&
        !rt.cache.active && !rt.secondBounceBytes && !rt.secondBounceRayBudget &&
        !HasPass(g, "RTGI second bounce resolve") &&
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
        const bool cacheUpdate = cacheRtgi && traced && HasPass(graph, "DDGI trace");
        Require((ddgi > 0) == (probes || cacheUpdate) && (ssgi > 0) == (path == RtgiPath::Ssgi) && (rtgi > 0) == traced &&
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
               "frame_ms,rtgi_ms,trace_ms,temporal_ms,spatial_ms,composite_ms,as_ms,reflections_ms,ray_budget"
            << (cacheRtgi ? ",cache_ms,gi_ms" : "") << '\n';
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
                << ',' << row.budget;
            if (cacheRtgi) csv << ',' << t.ddgi << ',' << t.ddgi + t.rtgi;
            csv << '\n';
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

#include "RtgiCacheTests.inl"

// Phase 11.1. No world update between solvers. Fixed camera, manual exposure,
// authored lights and a single set of GI controls across all six viewpoints.
void CheckRtgi(RenderSystem& renderer, const fs::path& root, const std::string& id, bool fallback = false) {
    if (cacheRtgi && !fallback) return CheckRtgiCache(renderer, root / id, id);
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
    if (guidedRtgi) poses << ",variance_strength,sample_emitters,emitter_candidates,emitter_rate,"
                              "skin_occlusion,skin_bounce,pose_response,adaptive,stable_rate,noise_threshold";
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
    std::ofstream adjacent;
    if (guidedRtgi && !fallback) {
        adjacent.open(output / "comparison.csv");
        adjacent << "mode,view,frames,mean_rgb8,mae_rgb8,drift17_rgb8,skins,emitters,max_emitter_rays\n";
    }
    // In the 11.4 suite compare two RTGI methods without advancing the
    // physical world. The original three-way 11.1 suite stays available.
    std::vector<std::pair<Path,bool>> runs;
    if (guidedRtgi) {
        if (!fallback) runs.emplace_back(Path::Rtgi, false);
    } else {
        runs.emplace_back(Path::Ddgi, false);
        runs.emplace_back(Path::Ssgi, false);
    }
    runs.emplace_back(Path::Rtgi, guidedRtgi);
    for (auto [requested, guided] : runs) {
        if (fallback && requested != Path::Rtgi) continue;
        const auto path = fallback ? Path::Ssgi : requested;
        const bool probes = path == Path::Ddgi, traced = path == Path::Rtgi;
        const std::string name = fallback ? "unified-fallback" : guided ? "guided-rtgi" :
            probes ? "unified-ddgi" : traced ? "unified-rtgi" : "unified-ssgi";
        r = saved;
        ConfigureRtgiComparison(r, requested);
        if (fallback && restirGiTest) {
            r.rtgi.technique = RtgiTechnique::RestirGi;
            const auto* hybrid = std::getenv("STEER_HYBRID_GI_TEST");
            r.rtgi.hybridBounce = hybrid && std::string(hybrid) == "1";
        }
        else if (!guided) r.rtgi.technique = RtgiTechnique::Classic;
        if (probes) ++state.editor.ddgiResetSequence;
        const auto d = ResolveGiLighting(r).ddgi;
        warm(80);
        check(path);
        const auto& info = RayQueryTestAccess::SubmittedGraph(renderer).profileContext;
        const auto rt = state.capabilities.rtgi;
        if (guided && !fallback && (id == "level1" || id == "level2"))
            Require(rt.skinnedCount > 0, "Missing animated rider in the RTGI scene");
        Require(info.width == 1280 && info.height == 720 && !state.capabilities.dlssActive,
            "Expected native 720p RTGI comparison");
        poses << name << ",\"" << info.device << "\"," << info.width << ',' << info.height << ','
            << r.bloomExposure << ',' << r.eyeAdaptation.enabled << ',' << r.environment.intensity << ','
            << r.environment.diffuseIntensity << ',' << r.giLighting.intensity << ',' << r.giLighting.skyIntensity
            << ',' << (traced ? rt.width : 0) << ',' << (traced ? rt.height : 0) << ',' << (traced ? r.rtgi.samples : 0)
            << ',' << (traced ? rt.rayBudget : 0) << ',' << (traced && r.rtgi.sunShadows) << ',' << r.rtgi.maxDistance
            << ',' << r.rtgi.normalBias << ',' << r.rtgi.radianceClamp << ',' << r.rtgi.historyWeight << ',' << camera.cameraFov;
        for (int j = 0; j < 16; ++j) poses << ',' << camera.camera2world[j / 4][j % 4];
        if (guidedRtgi) {
            const auto& t = r.rtgi;
            poses << ',' << t.varianceStrength << ',' << t.sampleEmitters << ',' << t.emitterCandidates << ','
                  << t.emitterRate << ',' << t.skinnedOcclusion << ',' << t.skinnedBounce << ',' << t.poseResponse
                  << ',' << t.adaptive << ',' << t.stableRate << ',' << t.noiseThreshold;
        }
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
        auto compareFrames = [&](const Capture& first, const std::string& label) {
            if (!guidedRtgi) {
                warm(gap);
                return MeanDelta(first, capture(name + "-" + label + "-later"));
            }
            Capture last = first;
            double delta = 0, mean = 0;
            for (auto channel : first.rgb) mean += channel;
            for (int i = 1; i <= gap; ++i) {
                tick();
                auto next = capture(name + "-" + label + (i == gap ? "-later" : "-" + std::to_string(i)));
                delta += MeanDelta(next, last);
                for (auto channel : next.rgb) mean += channel;
                last = std::move(next);
            }
            const double drift = MeanDelta(first, last);
            adjacent << name << ',' << label << ',' << gap + 1 << ',' << mean / (double(last.rgb.size()) * (gap + 1))
                     << ',' << delta / gap << ',' << drift << ',' << rt.skinnedCount << ',' << rt.emitterCount
                     << ',' << rt.emitterRayBudget << std::endl;
            Require(adjacent.good(), "Writing paired RTGI results failed");
            return drift;
        };
        double litDelta = 0;
        if (traced) litDelta = compareFrames(lit, "lit");
        r.giLighting.debugView = GiDebugView::Indirect;
        warm(traced ? 64 : 12);
        check(path);
        const auto indirect = capture(name + "-indirect");
        if (traced) {
            if (id == "main") Require(*std::max_element(indirect.rgb.begin(), indirect.rgb.end()) > 4,
                "RTGI indirect lighting is empty in Sponza");
            const double indirectDelta = compareFrames(indirect, "indirect");
            std::ofstream stability(output / (guided ? "guided-stability.csv" : "stability.csv"));
            stability << "mode,gap,lit_mae_rgb8,indirect_mae_rgb8\n" << name << ',' << gap << ','
                      << litDelta << ',' << indirectDelta << std::endl;
            Require(stability.good(), "Writing RTGI stability data failed");
            std::cout << id << " RGB8 MAE over " << gap << "-frame gap lit=" << litDelta
                      << " indirect=" << indirectDelta << std::endl;
            r.giLighting.debugView = GiDebugView::Sky;
            warm(12);
            capture(name + "-sky");
            r.giLighting.debugView = GiDebugView::Visibility;
            warm(12);
            capture(name + "-visibility");
            if (guided) {
                r.giLighting.debugView = GiDebugView::Off;
                r.rtgi.debug = RtgiDebug::Sampling;
                warm(52);
                check(path);
                // Count actual work from the unitless view, not the nominal
                // budget. Each 2x2 display block maps to one trace cell.
                std::ofstream work(output / "work.csv");
                work << "frame,reused,primary,emitter,active\n";
                auto counts = [&](const Capture& img) {
                    unsigned reused = 0, primary = 0, emitter = 0;
                    for (uint32_t y=0; y<rt.height; ++y) for (uint32_t x=0; x<rt.width; ++x) {
                        auto rgb = &img.rgb[3 * (2 * y * 1280 + 2 * x)];
                        if (rgb[1] > 200) { ++primary; if (rgb[2] > 200) ++emitter; }
                        else if (rgb[2] > 200) ++reused;
                    }
                    return std::array{reused, primary, emitter};
                };
                for (int i = 0; i < 4; ++i) {
                    tick();
                    const auto [reused, primary, emitter] = counts(capture("guided-work-" + std::to_string(i)));
                    work << i << ',' << reused << ',' << primary << ',' << emitter << ',' << primary+reused << '\n';
                    Require(primary > 0 && primary <= rt.rayBudget && emitter <= rt.emitterRayBudget,
                        "Invalid guided RTGI work view or exceeded ray budget");
                    if (id == "main") Require(reused > primary/4, "Static RTGI schedule did not engage");
                    if (id == "pbr-studio" || id == "level2")
                        Require(emitter && rt.emitterCount && !rt.emitterFallback, "No guided emission rays");
                }
                if (id == "pbr-studio") {
                    const auto savedTracing = r.rtgi;
                    // A zero history weight must not suppress guided light
                    // sampling. Conversely, skipping the light index must
                    // leave adaptive primary rays available.
                    r.rtgi.historyWeight = 0.f;
                    r.rtgi.emitterRate = 1;
                    warm(24);
                    check(path);
                    const auto budget = state.capabilities.rtgi.emitterRayBudget;
                    const auto [stale, fresh, lights] = counts(capture("guided-no-history"));
                    Require(!stale && fresh && lights && lights <= budget && budget == rt.rayBudget / 4,
                        "Zero history reused a pixel or broke the quarter-rate light budget");
                    r.rtgi = savedTracing;
                    r.rtgi.sampleEmitters = false;
                    r.rtgi.stableRate = 1;
                    warm(52);
                    check(path);
                    const auto [held, updated, extra] = counts(capture("guided-no-emitters"));
                    Require(held > updated && updated && !extra && !state.capabilities.rtgi.emitterCount,
                        "Quarter-rate reuse or light index release failed");
                    r.rtgi = savedTracing;
                    r.rtgi.adaptive = r.rtgi.sampleEmitters = false;
                    warm(24);
                    check(path);
                    const auto [reused, primary, emitter] = counts(capture("guided-fixed-work"));
                    Require(!reused && primary && !emitter && !state.capabilities.rtgi.emitterCount,
                        "Disabled emitter or reuse work is still active");
                    r.rtgi = savedTracing;
                }
                for (auto debug : {RtgiDebug::History, RtgiDebug::Variance, RtgiDebug::Characters, RtgiDebug::Sun,
                                   RtgiDebug::LocalLights, RtgiDebug::Emission}) {
                    if (id != "main" && debug != RtgiDebug::Characters && debug != RtgiDebug::Emission) continue;
                    r.rtgi.debug = debug;
                    warm(32);
                    check(path);
                    const auto img = capture("guided-view-" + std::to_string(int(debug)));
                    if (debug == RtgiDebug::Characters && (id == "level1" || id == "level2")) {
                        bool hit = false;
                        for (size_t i=0; i<img.rgb.size(); i+=3)
                            if (img.rgb[i]>225 && img.rgb[i+1]>60 && img.rgb[i+2]<20) { hit = true; break; }
                        Require(hit, "The live rider never blocked a guided RTGI ray");
                    }
                }
                r.rtgi.debug = RtgiDebug::Off;
            }
            // The glossy test block and the floor can flicker independently
            // of diffuse GI. Isolate the reflection pass after normal captures.
            if (guidedRtgi && id == "level1" && saved.ssrEnabled) {
                r.giLighting.debugView = GiDebugView::Off;
                r.ssrEnabled = false;
                warm(128);
                check(path);
                Require(!state.capabilities.reflections.active, "Reflections still active in RTGI isolation");
                compareFrames(capture(name + "-no-reflections"), "no-reflections");
                r.ssrEnabled = saved.ssrEnabled;
            }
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
    } else if (guidedRtgi && id == "level1") {
        r.ssrEnabled = false;
        r.contactShadows.mode = DirectionalShadowMode::Cascades;
        r.rtgi.skinnedBounce = false;
        r.rtgi.debug = RtgiDebug::Characters;
        warm(20);
        check(Path::Rtgi);
        Require(state.capabilities.rtgi.skinnedCount && !state.capabilities.reflections.active &&
            !state.capabilities.contactShadows.active, "RTGI needs another effect to request skins");
        capture("occlusion-only");
        r.rtgi.skinnedOcclusion = false;
        warm(12);
        check(Path::Rtgi);
        Require(!state.capabilities.rayQuery.skinnedInstances, "Disabled RTGI held the animated geometry");
        const auto absent = capture("characters-off");
        Require(*std::max_element(absent.rgb.begin(), absent.rgb.end()) < 4, "Stale RTGI character heat");
        r.rtgi.skinnedBounce = r.rtgi.skinnedOcclusion = true;
        r.reflections.skinnedBudget = ReflectionSettings::kMinSkinTriangles;
        warm(12);
        check(Path::Rtgi);
        Require(!state.capabilities.rtgi.skinnedCount, "RTGI ignored shared skin budget");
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

#include "RtgiRideSweep.inl"
#include "RestirGiCacheComparison.inl"
#include "RestirGiReplay.inl"

// Alternate solver order while replaying an identical ride. Frame timings
// are retired with the corresponding graph before running the readback test.
void CheckRtgiReplay(RenderSystem& renderer, const fs::path& output, const RiderReplay& ride) {
    if (restirGiTest) return CheckRestirGiReplay(renderer, output, ride);
    Require(ride.frames.size() == 61 && ride.frames.front().bones != ride.frames.back().bones,
        "No skeletal motion in the recorded RTGI ride");
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    auto submit = [&](int step) {
        const int i = step % 120;
        const int pose = i <= 60 ? i : 120-i;
        ride.Apply(pose);
        SkinTick(renderer, ride.frames[pose].camera);
        CheckRtgiPath(renderer, "ride", RtgiPath::Rtgi);
        Require(renderer.HasPresentedFrame() && RayQueryTestAccess::SubmittedGraph(renderer).warnings.empty(),
            "RTGI replay frame was not presented cleanly");
    };
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0, "RTGI replay requires timestamp slots");
    std::vector<FrameGraph> pending(lag);
    FrameGraphProfiling timing;
    std::ofstream csv(output / "ride.csv");
    csv << "round,mode,sample,frame,frame_ms,rtgi_ms,trace_ms,temporal_ms,spatial_ms,composite_ms,"
           "as_ms,skinning_ms,reflections_ms,skin_blas_ms,tlas_ms"
        << (cacheRtgi ? ",cache_ms,gi_ms" : "") << '\n';
    const auto select = [&](bool variant) {
        r = saved;
        ConfigureRtgiComparison(r, RtgiPath::Rtgi);
        if (cacheRtgi) r.rtgi.ddgiCache = variant;
        else if (!variant) r.rtgi.technique = RtgiTechnique::Classic;
        return cacheRtgi ? (variant ? "cached-rtgi" : "guided-rtgi") : (variant ? "guided-rtgi" : "unified-rtgi");
    };
    for (int round = 0; round < 2; ++round) for (int j = 0; j < 2; ++j) {
        const auto name = select((round + j) % 2 != 0);
        for (int i=cacheRtgi ? 24 : 80; i<120; ++i) submit(i);
        Require(!r.rtgi.Guided() || state.capabilities.rtgi.skinnedCount >= 2, "Rider missing from RTGI replay");
        for (int i=0; i<120 + lag; ++i) {
            submit(i);
            auto& g = pending[i % lag];
            if (i >= lag) {
                const RtgiTimes t(g, timing, renderer, RtgiPath::Rtgi);
                const ReflectionTimings refl(g);
                csv << round << ',' << name << ',' << i-lag << ',' << g.frame
                    << ',' << *g.gpu.milliseconds << ',' << t.rtgi << ',' << t.trace << ',' << t.temporal << ','
                    << t.spatial << ',' << t.composite << ',' << refl.builds << ',' << refl.skinning << ','
                    << refl.Total() << ',' << refl.skinBlas << ',' << refl.tlas;
                if (cacheRtgi) csv << ',' << t.ddgi << ',' << t.ddgi + t.rtgi;
                csv << '\n';
            }
            const auto& frame = RayQueryTestAccess::SubmittedGraph(renderer);
            g.frame = frame.frame;
            g.passes = frame.passes;
            g.profileContext = frame.profileContext;
        }
    }
    csv.flush();
    Require(csv.good(), "RTGI replay timing write failed");

    // Compare a pose to itself on the return path. Camera movement, rider
    // deformation and bike transforms are replayed in both directions.
    std::ofstream difference(output / "ride-delta.csv");
    difference << "mode,pose,mae_rgb8\n";
    std::ofstream settled;
    if (cacheRtgi) {
        settled.open(output / "ride-settled.csv");
        settled << "mode,pose,mae_rgb8\n";
    }
    const auto compareCycle = [&](const std::string& name, const std::string& prefix, std::ofstream& result) {
        std::array<Capture, 15> outward;
        for (int i=0; i<120; ++i) {
            submit(i);
            if (i % 4 != 2) continue;
            const int pose = std::min(i,120-i);
            auto frame = RayQueryTestAccess::Read(renderer, output / (prefix + "-ride-" + std::to_string(i) + ".png"));
            if (i < 60) outward[pose/4] = std::move(frame);
            else result << name << ',' << pose << ',' << MeanDelta(frame, outward[pose/4]) << '\n';
        }
        result.flush();
        Require(result.good(), "RTGI rider image comparison failed");
    };
    for (bool variant : {false, true}) {
        const std::string name = select(variant);
        r.giLighting.debugView = GiDebugView::Indirect;
        for (int i=56; i<120; ++i) submit(i);
        compareCycle(name, name, difference);
        // Replay the identical poses once more with a mature cache.
        // Do not conflate startup drift with motion-induced differences.
        if (cacheRtgi) compareCycle(name, name + "-settled", settled);
    }
    r = saved;
    std::cout << "PASS paired RTGI rider replay and matched frames" << std::endl;
    if (sweepRtgi) CheckRtgiRideSweep(renderer, output, submit);
}

// Retire the matching flight slot before storing its next graph. Image
// readbacks run outside this window and never enter the trace timings.
static std::pair<double,double> MeasureLightingTrace(RenderSystem& renderer, const auto& submit) {
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0, "RTGI timing requires a flight slot");
    std::vector<FrameGraph> pending(lag);
    FrameGraphProfiling timing;
    constexpr int samples = 40;
    std::array<double,samples> trace{};
    for (int i=0; i<samples+lag; ++i) {
        submit();
        auto& graph = pending[i % lag];
        if (i >= lag) trace[i-lag] = RtgiTimes(graph, timing, renderer, RtgiPath::Rtgi).trace;
        const auto& latest = RayQueryTestAccess::SubmittedGraph(renderer);
        graph.frame = latest.frame;
        graph.passes = latest.passes;
        graph.profileContext = latest.profileContext;
    }
    std::sort(trace.begin(), trace.end());
    return {0.5*(trace[19]+trace[20]), trace[37]};
}

#include "RtgiLocalLightTests.inl"
#include "RtgiTinyEmitterTests.inl"
#include "RestirGiChecks.inl"

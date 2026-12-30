#include "RtgiCacheResponse.inl"

// Compare exactly the same guided solver with and without the world cache.
// Scene lighting is authored. All GI knobs, resolution and exposure policy
// are set by ConfigureRtgiComparison, independent of the scene name.
void CheckRtgiCache(RenderSystem& renderer, const fs::path& output, const std::string& id) {
    using Path = RtgiPath;
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    const auto camera = renderer.GetGameCameraState();
    const auto& rt = state.capabilities.rtgi;
    const auto& cache = rt.cache;
    fs::create_directories(output);
    std::ofstream frames(output / "frames.csv"), heaps(output / "heaps.csv"), difference(output / "images.csv");
    frames << "mode,round,sample,frame,frame_ms,gi_ms,rtgi_ms,cache_ms,trace_ms,temporal_ms,spatial_ms,"
              "composite_ms,as_ms,tlas_ms,reflections_ms,cache_bytes,updated,valid,probes,rays,sleeping,schedule_us,"
              "width,height,spp,gain,sky_gain,strength,budget,rays_per_probe,feedback,exposure,skinned,emitters\n";
    heaps << "mode,round,block,heap,local,capacity,block_bytes,allocated_bytes\n";
    difference << "mode,view,mean_rgb8,mae_rgb8,drift17_rgb8,delta16_p99,delta16_max\n";
    const auto submit = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        renderer.Update(0.f);
        const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
        const auto& current = renderer.GetGameCameraState();
        Require(renderer.HasPresentedFrame() && g.warnings.empty() && g.profileContext.width == 1280 &&
            g.profileContext.height == 720 && !state.capabilities.dlssActive, "Invalid cache comparison frame");
        Require(camera.camera2world == current.camera2world && camera.cameraFov == current.cameraFov &&
            r.environment == saved.environment && r.bloomExposure == saved.bloomExposure && !r.eyeAdaptation.enabled,
            "Scene, exposure or camera changed during cache comparison");
        if (rt.active && (r.giLighting.debugView == GiDebugView::Indirect || (cache.active && r.rtgi.cacheOnly)))
            Require(!HasPass(g, "Scanner drone and terrain links"), "Overlay contaminated the GI diagnostic");
    };
    const auto tick = [&](Path path = Path::Rtgi) {
        submit();
        CheckRtgiPath(renderer, id, path);
    };
    const auto warm = [&](int count, Path path = Path::Rtgi) {
        for (int i=0; i<count; ++i) tick(path);
    };
    const auto read = [&](const std::string& name) {
        return RayQueryTestAccess::Read(renderer, output / (name + ".png"));
    };
    const auto series = [&](const std::string& name, const std::string& view) {
        const auto first = read(name + "-" + view);
        auto last = first;
        // A whole patch can pulse even when the full-frame MAE is small.
        // Compare 16x16 patch *means* so dithering and single-pixel
        // fireflies do not masquerade as a coherent luminance change.
        Require(first.rgb.size() == 1280*720*3, "Unexpected cache readback dimensions");
        std::vector<double> blocks;
        blocks.reserve(80*45*17);
        double sum = 0., delta = 0.;
        for (int i=0; i<=17; ++i) {
            if (i) {
                tick();
                auto next = read(name + "-" + view + "-" + std::to_string(i));
                delta += MeanDelta(last, next);
                for (int y=0; y<720; y+=16) for (int x=0; x<1280; x+=16) {
                    double change = 0.;
                    for (int v=y; v<y+16; ++v) for (int u=x; u<x+16; ++u) {
                        const int p = (v*1280+u)*3;
                        change += .2126*(next.rgb[p]-last.rgb[p]) + .7152*(next.rgb[p+1]-last.rgb[p+1])
                            + .0722*(next.rgb[p+2]-last.rgb[p+2]);
                    }
                    blocks.push_back(std::abs(change)/256.);
                }
                last = std::move(next);
            }
            for (auto channel : last.rgb) sum += channel;
        }
        std::sort(blocks.begin(), blocks.end());
        difference << name << ',' << view << ',' << sum/(first.rgb.size()*18.) << ','
                   << delta/17. << ',' << MeanDelta(first, last) << ','
                   << blocks[(blocks.size()*99-1)/100] << ',' << blocks.back() << std::endl;
    };

    if (id == "main") {
        // Warm the ordinary trace before the first optional pipeline load.
        // Redirect this process's lookup for one frame, leaving installed
        // assets untouched. A retry after toggling must then work normally.
        ConfigureRtgiComparison(r, Path::Rtgi);
        r.rtgi.ddgiCache = false;
        warm(8);
        {
            struct RestoreAssets {
                fs::path root = labut2::engine_asset_path("");
                ~RestoreAssets() { labut2::set_engine_asset_directory(root); }
            } restore;
            labut2::set_engine_asset_directory(output / "absent-cache-shaders");
            r.rtgi.ddgiCache = true;
            submit();
            const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
            Require(rt.active && !cache.active && !cache.message.empty() && !cache.bytes &&
                HasPass(g, "RTGI trace") && HasPass(g, "RTGI HDR composition") &&
                !HasPass(g, "DDGI trace") && !HasPass(g, "DDGI composite") &&
                !HasPass(g, "SSGI upsample / HDR composition"), "Optional cache failure lost single-bounce RTGI");
        }
        r.rtgi.ddgiCache = false;
        tick();
        std::cout << "PASS cache resource fallback to single-bounce RTGI" << std::endl;
    }
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0, "Missing cache timing slots");
    struct Pending { FrameGraph graph; DdgiStatus cache; };
    std::vector<Pending> pending(lag);
    FrameGraphProfiling timing;
    // ABBA. Keep screenshots outside both timed windows and pair retired
    // GPU counters with the exact submission that generated them.
    constexpr int samples = 64;
    for (int round=0; round<2; ++round) for (int j=0; j<2; ++j) {
        const bool on = (round + j) % 2 != 0;
        const char* name = on ? "cached-rtgi" : "guided-rtgi";
        r = saved;
        ConfigureRtgiComparison(r, Path::Rtgi);
        r.rtgi.ddgiCache = on;
        if (on) ++state.editor.ddgiResetSequence;
        const auto d = ResolveRtgiCache(r);
        warm(96);
        Require(!on || cache.valid > 0, "Probe grid stayed cold");
        if (id == "level1" || id == "level2") Require(rt.skinnedCount > 0, "No animated rider");
        RayQueryTestAccess::WriteHeaps(renderer, heaps, name, round, 0);
        for (int i=0; i<samples+lag; ++i) {
            tick();
            auto& row = pending[i % lag];
            if (i >= lag) {
                auto& g = row.graph;
                const auto& p = row.cache;
                const RtgiTimes t(g, timing, renderer, Path::Rtgi);
                const ReflectionTimings refl(g);
                const auto rays = p.updated ? cache.retiredRayCount : 0u;
                Require(rays <= p.updated * d.raysPerProbe, "Cache exceeded the probe ray budget");
                frames << name << ',' << round << ',' << i-lag << ',' << g.frame << ',' << *g.gpu.milliseconds
                    << ',' << t.rtgi+t.ddgi << ',' << t.rtgi << ',' << t.ddgi << ',' << t.trace << ',' << t.temporal
                    << ',' << t.spatial << ',' << t.composite << ',' << refl.builds << ',' << refl.tlas << ',' << refl.Total()
                    << ',' << p.bytes << ',' << p.updated << ',' << p.valid << ',' << p.probeCount << ',' << rays
                    << ',' << p.sleeping << ',' << p.scheduleUs << ',' << rt.width << ',' << rt.height << ',' << r.rtgi.samples
                    << ',' << r.giLighting.intensity << ',' << r.giLighting.skyIntensity << ',' << d.intensity
                    << ',' << d.probesPerFrame << ',' << d.raysPerProbe << ',' << d.feedback << ',' << r.bloomExposure
                    << ',' << rt.skinnedCount << ',' << rt.emitterCount << '\n';
            }
            if (i < samples) {
                const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
                row.graph.frame = g.frame;
                row.graph.passes = g.passes;
                row.graph.profileContext = g.profileContext;
                row.cache = cache;
            }
        }
        frames.flush();
        std::cout << id << " measured " << name << " round=" << round << " valid=" << cache.valid
                  << "/" << cache.probeCount << " bytes=" << cache.bytes << std::endl;
        if (!round) {
            series(name, "lit");
            r.giLighting.debugView = GiDebugView::Indirect;
            warm(64);
            series(name, "gi");
            if (id == "corner") {
                // Keep the common windows aligned, then separate slow
                // startup convergence from pulsing in a closed corner.
                r.giLighting.debugView = GiDebugView::Off;
                warm(320);
                series(name, "settled");
            }
        }
    }

    r = saved;
    ConfigureRtgiComparison(r, Path::Rtgi);
    r.rtgi.cacheOnly = true;
    ++state.editor.ddgiResetSequence;
    tick();
    const auto cold = read("cache-cold");
    warm(96);
    const auto raw = read("cache-only");
    // At midnight the actual secondary signal is below a few display
    // codes. Use the same +4 EV preview for every scene, leaving all
    // timed comparisons and the unscaled capture at authored exposure.
    r.rtgi.cachePreviewEv = 4;
    tick();
    const auto hot = read("cache-preview");
    Require(cache.valid > cache.updated && MeanDelta(raw, hot) > .001,
        "Preview exposure restarted the volume or did not amplify the filtered result");
    const auto peak = [](const Capture& c) { return *std::max_element(c.rgb.begin(), c.rgb.end()); };
    Require(peak(cold) < 4 && peak(hot) > 4 && MeanDelta(cold, hot) > .001,
        "Cache-only output leaked direct light or the cache stayed dark");
    Require(!rt.emitterRayBudget, "Diagnostic still firing emitter proposals");
    ++state.editor.ddgiResetSequence;
    tick();
    Require(peak(read("cache-reset")) < 4, "Reset retained the old cache history");

    // Exercise both trace layouts, no-sky transport, and live switches
    // without changing any authored GI settings on disk.
    r.rtgi.technique = RtgiTechnique::Classic;
    warm(88);
    Require(peak(read("cache-classic")) > 4, "Classic did not read the cache");
    r.rtgi.cacheOnly = false;
    r.rtgi.cacheStrength = 0.f;
    warm(4);
    Require(!cache.active && !cache.bytes, "Cache retained work at zero strength");
    if (id == "level1") {
        ConfigureRtgiComparison(r, Path::Rtgi);
        r.rtgi.skinnedBounce = false;
        warm(64);
        Require(cache.skinnedDraws > 0 && rt.skinnedCount > 0, "Occlusion-only rider missing from cache");
        r.rtgi.skinnedOcclusion = false;
        warm(4);
        Require(!cache.skinnedDraws && !rt.skinnedCount, "Disabled rider retained by cache");
    }
    if (id == "main") {
        ConfigureRtgiComparison(r, Path::Rtgi);
        r.rtgi.cacheOnly = true;
        r.rtgi.cachePreviewEv = 4;
        r.giLighting.skyIntensity = 0.f;
        r.rtgi.cacheFeedback = 0.f;
        warm(96);
        // Two bounces under the arcade can quantize to only 1-2 code
        // values. Check distributed signal above the black reset image.
        const auto local = read("cache-local");
        Require(MeanDelta(cold, local) > .0001 && MeanDelta(hot, local) > .001,
            "Lost local transport or sky and recursion controls did not change the cache");
        r.rtgi.cacheOnly = false;
        r.giLighting.intensity = 0.f;
        r.giLighting.debugView = GiDebugView::Indirect;
        warm(12);
        Require(peak(read("zero-gains")) < 4, "Cache bypassed the unified gains");
        ConfigureRtgiComparison(r, Path::Ddgi);
        warm(16, Path::Ddgi);
        ConfigureRtgiComparison(r, Path::Rtgi);
        warm(6);
        ConfigureRtgiComparison(r, Path::Ssgi);
        warm(6, Path::Ssgi);
        r.giEnabled = false;
        warm(4, Path::Off);
    }
    Require(frames.good() && heaps.good() && difference.good(), "Writing RTGI cache metrics failed");
    r = saved;
    std::cout << "PASS paired RTGI cache comparison " << id << std::endl;
}

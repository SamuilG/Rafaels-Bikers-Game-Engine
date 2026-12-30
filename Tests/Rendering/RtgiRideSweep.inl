// -RtgiSweep. All lanes replay the same
// captured camera, bike and rider. Readbacks never run in a timing window.
void CheckRtgiRideSweep(RenderSystem& renderer, const fs::path& output, const auto& submit) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    auto select = [&](int spp, int gain, bool reflections, bool indirect) {
        r = saved;
        ConfigureRtgiComparison(r, RtgiPath::Rtgi);
        r.rtgi.samples = spp;
        r.giLighting.intensity = r.giLighting.skyIntensity = float(gain);
        r.giLighting.debugView = indirect ? GiDebugView::Indirect : GiDebugView::Off;
        r.ssrEnabled = reflections;
        r.reflections.mode = ReflectionMode::Hybrid;
        renderer.ResetTemporalHistory();
    };
    constexpr int count = 120;
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    std::vector<FrameGraph> pending(lag);
    FrameGraphProfiling timing;
    std::ofstream frames(output / "sweep-frames.csv"), summary(output / "sweep-summary.csv");
    std::ofstream stability(output / "sweep-stability.csv");
    frames << "spp,gain,hybrid,sample,pose,frame,frame_ms,gi_ms,trace_ms,temporal_ms,spatial_ms,composite_ms,"
              "reflections_ms,rt_reflection_trace_ms,as_ms,tlas_ms,skin_blas_ms,skinning_ms\n";
    summary << "spp,gain,hybrid,frames,ray_budget,frame_ms,p95_frame_ms,gi_ms,p95_gi_ms,trace_ms,p95_trace_ms,"
               "reflections_ms,p95_reflections_ms,rt_reflection_trace_ms,p95_rt_reflection_trace_ms,tlas_ms,p95_tlas_ms\n";
    stability << "spp,gain,pose_stride,pose,pair,mae_rgb8,dark_pixels,dark_mean_y8,dark_mae_y8\n";
    Require(frames.good() && summary.good() && stability.good(), "Cannot open RTGI sweep results");
    bool firstHybrid = true;
    for (int gain : {1,4}) for (int spp : {1,2,4}) {
        // Alternate the order of the two reflection states to reduce warm-up bias.
        for (bool hybrid : {firstHybrid, !firstHybrid}) {
            select(spp, gain, hybrid, false);
            for (int i=96; i<count; ++i) submit(i);
            std::array<std::array<double,count>,6> times{};
            const uint64_t budget = 640ull * 360 * spp;
            for (int i=0; i<count+lag; ++i) {
                submit(i);
                const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
                const auto& caps = state.capabilities;
                Require(g.profileContext.width == 1280 && g.profileContext.height == 720 && !caps.dlssActive &&
                    r.rtgi.Guided() && r.rtgi.halfResolution && caps.rtgi.rayBudget == budget && caps.rtgi.skinnedCount >= 2 &&
                    r.giLighting.intensity == gain && r.giLighting.skyIntensity == gain && !r.eyeAdaptation.enabled &&
                    r.bloomExposure == saved.bloomExposure && caps.reflections.active == hybrid &&
                    HasPass(g, "RT reflections trace") == hybrid && HasPass(g, "SSR") == hybrid,
                    "RTGI sweep configuration changed");
                auto& old = pending[i % lag];
                if (i >= lag) {
                    const int j = i-lag;
                    const RtgiTimes t(old, timing, renderer, RtgiPath::Rtgi);
                    const ReflectionTimings refl(old);
                    Require((refl.trace > 0) == hybrid, "RTGI sweep missing reflection timing");
                    times[0][j] = *old.gpu.milliseconds;
                    times[1][j] = t.rtgi;
                    times[2][j] = t.trace;
                    times[3][j] = refl.Total();
                    times[4][j] = refl.trace;
                    times[5][j] = refl.tlas;
                    frames << spp << ',' << gain << ',' << hybrid << ',' << j << ',' << std::min(j,count-j)
                           << ',' << old.frame << ',' << *old.gpu.milliseconds << ',' << t.rtgi << ',' << t.trace
                           << ',' << t.temporal << ',' << t.spatial << ',' << t.composite << ',' << refl.Total()
                           << ',' << refl.trace << ',' << refl.builds << ',' << refl.tlas << ',' << refl.skinBlas
                           << ',' << refl.skinning << '\n';
                }
                old.frame = g.frame;
                old.passes = g.passes;
                old.profileContext = g.profileContext;
            }
            summary << spp << ',' << gain << ',' << hybrid << ',' << count << ',' << budget;
            for (auto& values : times) {
                std::sort(values.begin(), values.end());
                summary << ',' << (values[count/2-1]+values[count/2])*.5 << ',' << values[(count*95-1)/100];
            }
            summary << std::endl;
        }
        firstHybrid = !firstHybrid;
    }
    frames.flush();
    Require(frames.good() && summary.good(), "RTGI sweep timing write failed");

    // Pick *one* set of dark surface pixels per pose from the 4 spp, 1/1
    // reference. Reclassifying pixels at higher gains hides amplified noise.
    // Exclude black background and restrict the mask to the lower half.
    std::array<std::vector<int>,6> masks;
    const auto luma = [](const Capture& image, int i) {
        return .2126*image.rgb[i] + .7152*image.rgb[i+1] + .0722*image.rgb[i+2];
    };
    for (int gain : {1,4}) for (int spp : {4,2,1}) {
        auto measure = [&](const Capture& a, const Capture& b, int stride, int pose, int pair) {
            auto& mask = masks[pose/12];
            if (mask.empty()) {
                for (int i=3*1280*360; i<3*1280*720; i+=3) {
                    const double y = .5*(luma(a,i)+luma(b,i));
                    if (y >= 2 && y <= 64) mask.push_back(i);
                }
                Require(mask.size() >= 1024, "Insufficient dark pixels in the RTGI sweep reference");
            }
            double sum = 0, delta = 0;
            for (int i : mask) {
                const double x = luma(a,i), y = luma(b,i);
                sum += .5*(x+y);
                delta += std::abs(x-y);
            }
            stability << spp << ',' << gain << ',' << stride << ',' << pose << ',' << pair << ','
                      << MeanDelta(a,b) << ',' << mask.size() << ',' << sum/mask.size() << ',' << delta/mask.size() << '\n';
        };
        // Five matched poses in both directions at normal and tripled pose
        // increments. Differences include changed occlusion and history lag.
        for (int stride : {1,3}) {
            select(spp, gain, false, true);
            std::array<Capture,5> outward;
            for (int i=count-24*stride; i<count; i+=stride) submit(i);
            for (int i=0; i<count; i+=stride) {
                submit(i);
                if (i%12 != 6) continue;
                const int pose = std::min(i,count-i);
                auto image = RayQueryTestAccess::Read(renderer, {});
                if (i < count/2) outward[pose/12] = std::move(image);
                else measure(outward[pose/12], image, stride, pose, pose/12);
            }
        }
        // Freeze the last recorded pose to isolate adjacent-frame noise.
        select(spp, gain, false, true);
        for (int i=0; i<48; ++i) submit(60);
        auto previous = RayQueryTestAccess::Read(renderer, {});
        for (int i=0; i<8; ++i) {
            submit(60);
            auto image = RayQueryTestAccess::Read(renderer, {});
            measure(previous, image, 0, 60, i);
            previous = std::move(image);
        }
    }
    stability.flush();
    Require(stability.good(), "RTGI sweep stability write failed");
    r = saved;
    std::cout << "PASS BackToLeeds RTGI sweep 1/2/4 spp, gains 1/4, Hybrid on/off" << std::endl;
}

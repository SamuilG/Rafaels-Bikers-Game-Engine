// Paired Hybrid runs: all authored cameras and both Bikers replays use
// identical reflection settings. Keep synchronous PNG reads out of GPU timings.
void ConfigureHybridTest(RenderSettings& r) {
    ConfigureRtgiComparison(r, RtgiPath::Rtgi);
    r.rtgi.technique = RtgiTechnique::VarianceGuided;
    r.ssrEnabled = true;
    r.reflections = {};
    r.reflections.technique = ReflectionTechnique::StabilizedGgx;
}

void CheckHybridStability(RenderSystem& renderer, const fs::path& root, const std::string& id,
                          const glm::mat4& home, const RiderReplay* ride = nullptr, VkExtent2D extent = {1280,720}) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    const auto output = root / id;
    fs::create_directories(output);
    Require(!ride || ride->frames.size() == 61, "Incomplete Hybrid gameplay route");
    const uint64_t bytes = uint64_t((extent.width+1)/2)*((extent.height+1)/2)*40;
    RiderReplay stationary;
    if (ride) stationary.Record(renderer);
    const auto configure = [&](bool stable, bool combined = false) {
        // Start jitter, RTGI sampling and both reflection sequences at
        // the same phase even when consecutive lanes share a technique.
        renderer.ResetTemporalHistory();
        r = saved;
        ConfigureHybridTest(r);
        if (!stable) r.reflections.technique = ReflectionTechnique::Ggx;
        if (combined) r.reflections.debug = ReflectionDebug::Combined;
        return std::string(stable ? "stabilized" : "ggx");
    };
    const auto tick = [&](int step = -1) {
        glm::mat4 camera = home;
        if (step >= 0) {
            const int i = step % 120, pose = std::min(i, 120-i);
            if (ride) {
                ride->Apply(pose);
                camera = ride->frames[pose].camera;
            } else {
                const float t = (pose - 30.f)/30.f;
                camera = glm::rotate(glm::translate(home, glm::vec3(.18f*t,0,0)),
                                     glm::radians(4.f*t), glm::vec3(0,1,0));
            }
        }
        SkinTick(renderer, camera);
        const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
        Require(renderer.HasPresentedFrame() && g.warnings.empty(), "Hybrid frame did not present cleanly");
        if (!r.ssrEnabled) {
            Require(!HasPass(g,"SSR") && !HasPass(g,"RT reflections trace"), "Invalid reflections-off control");
            return;
        }
        Require(HasPass(g,"SSR") && HasPass(g,"RT reflections trace") &&
            HasPass(g,"RT reflections filter") && HasPass(g,"RT reflections spatial") &&
            HasPass(g,"RT reflections resolve") && RayQueryTestAccess::HybridSteps(renderer) == 64.f &&
            state.capabilities.reflections.filterBytes == bytes, "Unexpected Hybrid passes, steps or filter storage");
        if (r.reflections.debug == ReflectionDebug::Off)
            CheckRtgiPath(renderer, id, RtgiPath::Rtgi, false, extent);
    };
    std::ofstream settings(output / "settings.csv"), times(output / "timings.csv");
    std::ofstream memory(output / "memory.csv");
    memory << "stage,round,mode,local_allocated,local_reserved,filter_bytes\n";
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(RayQueryTestAccess::PhysicalDevice(renderer), &props);
    settings << "mode,width,height,half,steps,roughness,distance,strength,mirror,material,normal_maps,alpha_test,"
                "spatial,spatial_strength,temporal,history,sigma,motion,transition,skinned,filter_bytes\n";
    times << "stage,round,mode,sample,frame,frame_ms,ssr_ms,trace_ms,filter_ms,resolve_ms,correction_ms,"
             "reflection_ms,as_ms,rtgi_ms,skinning_ms,skin_blas_ms,tlas_ms\n";
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0, "No GPU timestamp slots");
    std::vector<FrameGraph> pending(lag);
    FrameGraphProfiling timing;
    const auto measure = [&](bool moving) {
        // ABBA followed by BAAB balances both the first and last slot,
        // and limits the influence of clock changes on the first run.
        constexpr std::array stableFirst{false,true,true,false};
        for (size_t round = 0; round < stableFirst.size(); ++round) for (int order = 0; order < 2; ++order) {
            const auto mode = configure(stableFirst[round] != (order == 1));
            for (int i = 56; i < 120; ++i) tick(moving ? i : -1);
            if (!moving && round == 0) {
                auto s = r.reflections;
                settings << mode << ',' << extent.width << ',' << extent.height << ',' << s.halfResolution << ','
                    << s.hybridSteps << ',' << s.maxRoughness << ',' << s.maxDistance << ',' << s.strength << ','
                    << s.mirrorRoughness << ',' << int(s.material) << ',' << s.normalMaps << ',' << s.alphaTest << ','
                    << s.spatial << ',' << s.spatialStrength << ',' << s.temporal << ',' << s.HistoryLimit() << ','
                    << s.historySigma << ',' << s.motionResponse << ',' << s.screenStability << ',' << s.skinned << ','
                    << state.capabilities.reflections.filterBytes << '\n';
                s.technique = ReflectionTechnique::Ggx;
                Require(s == ReflectionSettings{}, "Scene-specific reflection parameters");
            }
            for (int i = 0; i < 120 + lag; ++i) {
                tick(moving ? i : -1);
                auto& g = pending[i % lag];
                if (i >= lag) {
                    const RtgiTimes gi(g, timing, renderer, RtgiPath::Rtgi);
                    const ReflectionTimings t(g);
                    Require(t.trace > 0 && t.ssr > 0 && t.filter > 0 && t.resolve > 0, "Incomplete Hybrid timestamp");
                    times << (moving ? "motion" : "static") << ',' << round << ',' << mode << ',' << i-lag
                          << ',' << g.frame << ',' << *g.gpu.milliseconds << ',';
                    t.Write(times);
                    times << ',' << t.builds << ',' << gi.rtgi << ',' << t.skinning << ',' << t.skinBlas
                          << ',' << t.tlas << '\n';
                }
                const auto& frame = RayQueryTestAccess::SubmittedGraph(renderer);
                g.frame = frame.frame;
                g.passes = frame.passes;
                g.profileContext = frame.profileContext;
            }
            // End-of-block VMA counters, sampled outside GPU timestamp windows.
            VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
            vmaGetHeapBudgets(RayQueryTestAccess::Allocator(renderer), budgets);
            uint64_t allocated = 0, reserved = 0;
            for (uint32_t i = 0; i < props.memoryHeapCount; ++i) {
                if (!(props.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
                allocated += budgets[i].statistics.allocationBytes;
                reserved += budgets[i].statistics.blockBytes;
            }
            memory << (moving ? "motion" : "static") << ',' << round << ',' << mode << ','
                   << allocated << ',' << reserved << ',' << state.capabilities.reflections.filterBytes << '\n';
        }
        memory.flush();
        times.flush();
        settings.flush();
        Require(times.good() && settings.good() && memory.good(), "Failed to save Hybrid timestamps or configuration");
    };

    measure(false);
    std::ofstream still(output / "static.csv"), motion(output / "motion.csv");
    still << "mode,view,adjacent_mae,span_mae,mean_rgb8,flashes64_per_frame,flashes128_per_frame\n";
    motion << "mode,view,pose,mae_rgb8\n";
    const auto capture = [&](const std::string& prefix, int i) {
        return RayQueryTestAccess::Read(renderer, output / (prefix + "-" + std::to_string(i) + ".png"), extent);
    };
    const auto fixed = [&](const std::string& mode, const std::string& view) {
        const auto prefix = mode + "-" + view;
        for (int i = 0; i < 80; ++i) tick();
        const auto first = capture(prefix, 0);
        auto last = first;
        uint64_t diff = 0, level = 0, flashes64 = 0, flashes128 = 0;
        constexpr int pairs = 23;
        for (int i = 1; i <= pairs; ++i) {
            tick();
            auto frame = capture(prefix, i);
            Require(frame.rgb.size() == last.rgb.size() && frame.rgb.size() == size_t(extent.width)*extent.height*3,
                    "Mismatched Hybrid captures");
            // A handful of very bright impulses can disappear in the frame mean.
            // Count each pixel once even if multiple channels jump together.
            for (size_t p = 0; p < frame.rgb.size(); p += 3) {
                int peak = 0;
                for (int c = 0; c < 3; ++c) {
                    const int delta = std::abs(int(frame.rgb[p+c]) - int(last.rgb[p+c]));
                    level += frame.rgb[p+c];
                    diff += delta;
                    peak = std::max(peak, delta);
                }
                flashes64 += peak >= 64;
                flashes128 += peak >= 128;
            }
            last = std::move(frame);
        }
        const double channels = double(pairs) * last.rgb.size();
        still << mode << ',' << view << ',' << diff/channels << ',' << MeanDelta(first,last) << ','
              << level/channels << ',' << double(flashes64)/pairs << ',' << double(flashes128)/pairs << std::endl;
        std::cout << id << " " << prefix << " static MAE " << diff/channels << std::endl;
    };
    for (bool combined : {false, true}) for (bool stable : {false, true})
        fixed(configure(stable, combined), combined ? "combined" : "lit");
    configure(false);
    r.ssrEnabled = false;
    fixed("off", "lit");

    // Capture the stationary renderer's diagnostics before changing the rider pose.
    for (const auto debug : {ReflectionDebug::Source, ReflectionDebug::History, ReflectionDebug::Rejection}) {
        configure(true);
        r.reflections.debug = debug;
        for (int i = 0; i < 48; ++i) SkinTick(renderer, home);
        capture("diagnostic", int(debug));
    }
    // Replay only after the stationary captures. Applying a pose changes both
    // the skinning palette and the rigid transforms in the live Bikers world.
    measure(true);
    for (bool combined : {false, true}) for (bool stable : {false, true}) {
        const auto mode = configure(stable, combined);
        const std::string view = combined ? "combined" : "lit";
        for (int i = 56; i < 120; ++i) tick(i);
        std::array<Capture, 15> outward;
        for (int i = 0; i < 120; ++i) {
            tick(i);
            if (i % 4 != 2) continue;
            const int pose = std::min(i, 120-i);
            auto frame = capture(mode + "-" + view + "-motion", i);
            if (i < 60) outward[pose/4] = std::move(frame);
            else motion << mode << ',' << view << ',' << pose << ',' << MeanDelta(frame, outward[pose/4]) << '\n';
        }
    }
    motion.flush();
    Require(still.good() && motion.good(), "Failed to save Hybrid image metrics");

    // Keep optional DLAA resources and jitter out of both benchmark lanes.
    if (ride) stationary.Apply(0);
    if (extent.height == 720 && (id == "level2" || id == "level1-court" || id == "pbr-studio")) {
        std::ofstream aa(output / "aa.csv");
        aa << "requested,mode,active,adjacent_mae,matched_jitter_mae\n";
        for (bool dlaa : {false, true}) for (int lane = 0; lane < 3; ++lane) {
            auto mode = configure(lane == 1);
            if (lane == 2) {
                mode = "off";
                r.ssrEnabled = false;
            }
            r.taaEnabled = !dlaa;
            r.superResolution = dlaa ? SuperResolution::Dlaa : SuperResolution::Off;
            for (int i = 0; i < 96; ++i) tick();
            const auto& graph = RayQueryTestAccess::SubmittedGraph(renderer);
            const bool active = dlaa ? state.capabilities.dlssActive && HasPass(graph, "DLAA")
                                     : HasPass(graph, "TAA history resolve");
            Require(dlaa || active, "Missing Hybrid TAA resolve");
            const std::string name = dlaa ? "dlaa" : "taa";
            // Halton jitter repeats every 16 frames for TAA and 8 at 1:1
            // DLAA. Compare matching offsets as well as adjacent images.
            double change = 0, matched = 0;
            std::array<Capture, 16> images;
            std::array<glm::vec2, 16> offsets;
            images[0] = capture(mode + "-" + name, 0);
            offsets[0] = RayQueryTestAccess::Jitter(renderer);
            for (int i = 1; i <= 32; ++i) {
                tick();
                auto next = RayQueryTestAccess::Read(renderer, {}, extent);
                change += MeanDelta(images[(i-1)%16], next);
                const auto jitter = RayQueryTestAccess::Jitter(renderer);
                if (i >= 16) {
                    Require(!active || jitter == offsets[i%16], "Unexpected AA jitter phase");
                    matched += MeanDelta(images[i%16], next);
                }
                offsets[i%16] = jitter;
                images[i%16] = std::move(next);
            }
            aa << name << ',' << mode << ',' << active << ',' << change/32 << ',' << matched/17 << '\n';
        }
        aa.flush();
        Require(aa.good(), "Failed to save AA results");
    }

    r = saved;
    std::cout << "PASS " << id << " Hybrid stability and matched motion frames" << std::endl;
}

// Isolate the crossover where the smooth SSR weight and rough RT sample
// overlap. The stock mirror is the zero-roughness control in the main run.
void CheckHybridTransition(RenderSystem& renderer, const fs::path& root, const glm::mat4& camera) {
    auto& r = RayQueryTestAccess::State(renderer).render;
    const auto saved = r;
    const auto output = root / "transition";
    fs::create_directories(output);
    std::ofstream csv(output / "partial.csv");
    csv << "scale,mode,pixels,adjacent_mae,mean_rgb8\n";
    for (bool half : {true, false}) {
        const std::string scale = half ? "half" : "full";
        ConfigureHybridTest(r);
        auto& rt = r.reflections;
        rt.halfResolution = half;
        rt.debug = ReflectionDebug::Source;
        for (int i=0; i<32; ++i) SkinTick(renderer, camera);
        const auto source = RayQueryTestAccess::Read(renderer, output / (scale + "-source.png"));
        std::vector<size_t> mask;
        // Mixed cyan and orange with comparable contributions.
        for (size_t i = 0; i < source.rgb.size(); i += 3)
            if (source.rgb[i] > 125 && source.rgb[i+1] > 125 && source.rgb[i+2] > 125) mask.push_back(i);
        Require(mask.size() > 4096, "Missing partial SSR and RT overlap");
        rt.debug = ReflectionDebug::Combined;
        double reference = 0;
        for (const std::string mode : {"ggx", "live", "stabilized"}) {
            rt.technique = mode == "ggx" ? ReflectionTechnique::Ggx : ReflectionTechnique::StabilizedGgx;
            rt.screenStability = mode == "live" ? 0.f : ReflectionSettings{}.screenStability;
            for (int i=0; i<80; ++i) SkinTick(renderer, camera);
            auto last = RayQueryTestAccess::Read(renderer, output / (scale + "-" + mode + ".png"));
            double sum = 0, delta = 0;
            for (int i=0; i<24; ++i) {
                SkinTick(renderer, camera);
                auto frame = RayQueryTestAccess::Read(renderer, {});
                for (auto pixel : mask) for (size_t k = pixel; k < pixel+3; ++k) {
                    sum += frame.rgb[k];
                    delta += std::abs(int(frame.rgb[k])-int(last.rgb[k]));
                }
                last = std::move(frame);
            }
            const double n = 24.0 * 3 * mask.size();
            if (mode == "ggx") reference = sum/n;
            Require(reference > 1 && std::abs(sum/n-reference) < reference*.05,
                "Partial SSR transition changed reflection brightness");
            csv << scale << ',' << mode << ',' << mask.size() << ',' << delta/n << ',' << sum/n << '\n';
        }
    }
    csv.flush();
    Require(csv.good(), "Failed to save transition results");
    r = saved;
}

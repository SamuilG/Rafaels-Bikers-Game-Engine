// Fixed rider, camera and direct lighting. Feedback zero still gathers the
// probe estimate at the RTGI hit. Only the last lane enables probe recursion.
static void CheckRestirGiCacheComparison(RenderSystem& renderer, const fs::path& output, const RiderReplay& ride) {
    constexpr int pose = 30, warmup = 96, samples = 24, images = 8;
    struct Lane { const char* name; bool cache; float feedback; };
    constexpr Lane lanes[]{{"off",false,0.f}, {"gather",true,0.f}, {"feedback",true,.5f}};
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    const auto& rt = state.capabilities.rtgi;
    const auto& cache = rt.cache;
    // Reuse the cache-specific pass and budget checks in CheckRtgiPath
    // and RtgiTimes for this part of the ReSTIR GI test only.
    struct CacheChecks {
        bool previous = cacheRtgi;
        ~CacheChecks() { cacheRtgi = previous; }
    } restore;
    cacheRtgi = true;
    fs::create_directories(output);
    std::ofstream frames(output/"restir-cache-frames.csv"), still(output/"restir-cache-images.csv");
    frames << "mode,pose,warmup,sample,frame,frame_ms,gi_ms,rtgi_ms,trace_ms,ddgi_ms,cache_bytes,"
              "valid,probes,updated,rays,sleeping,budget,rays_per_probe,strength,feedback,reservoir_bytes\n";
    still << "mode,view,pose,frames,preview_ev,mean_rgb8,adjacent_mae_rgb8,temporal_rms_rgb8\n";
    Require(frames.good() && still.good(), "Cannot open ReSTIR GI cache metrics");
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0, "Missing ReSTIR GI cache timestamp slots");
    struct Pending { FrameGraph graph; DdgiStatus probes; };
    std::vector<Pending> pending(lag);
    FrameGraphProfiling timing;
    for (const auto lane : lanes) {
        r = saved;
        ConfigureRtgiComparison(r,RtgiPath::Rtgi);
        r.rtgi.technique = RtgiTechnique::RestirGi;
        r.rtgi.ddgiCache = lane.cache;
        r.rtgi.cacheFeedback = lane.feedback;
        r.ssrEnabled = true;
        r.reflections.mode = ReflectionMode::Hybrid;
        const auto settings = ResolveRtgiCache(r);
        if (lane.cache) ++state.editor.ddgiResetSequence;
        renderer.ResetTemporalHistory();
        const auto submit = [&] {
            ride.Apply(pose);
            SkinTick(renderer,ride.frames.at(pose).camera);
            CheckRtgiPath(renderer,"restir-cache",RtgiPath::Rtgi);
            const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
            Require(renderer.HasPresentedFrame() && g.warnings.empty() && !state.capabilities.dlssActive &&
                g.profileContext.width == 1280 && g.profileContext.height == 720 &&
                renderer.RenderCameraState().camera2world == ride.frames[pose].camera &&
                r.environment == saved.environment && !r.eyeAdaptation.enabled && r.bloomExposure == saved.bloomExposure &&
                rt.reservoirBytes && rt.skinnedCount >= 2 && rt.width == 640 && rt.height == 360 &&
                rt.rayBudget == 640*360 && cache.active == lane.cache && state.capabilities.reflections.active,
                "Invalid ReSTIR GI cache comparison frame");
        };
        for (int i=0; i<warmup; ++i) submit();
        Require(!lane.cache || (cache.valid == cache.probeCount && cache.valid > cache.updated),
            "ReSTIR GI cache warmup did not cover the grid");
        // Retire the graph and probe counters from the same flight slot.
        // Read back images only after all measured frames have completed.
        for (int i=0; i<samples+lag; ++i) {
            submit();
            auto& slot = pending[i%lag];
            auto& g = slot.graph;
            if (i >= lag) {
                const RtgiTimes t(g,timing,renderer,RtgiPath::Rtgi);
                const auto& p = slot.probes;
                const auto rays = p.updated ? cache.retiredRayCount : 0u;
                Require(rays <= p.updated*settings.raysPerProbe, "ReSTIR GI cache exceeded its ray budget");
                frames << lane.name << ',' << pose << ',' << warmup << ',' << i-lag << ',' << g.frame << ','
                       << *g.gpu.milliseconds << ',' << t.rtgi+t.ddgi << ',' << t.rtgi << ',' << t.trace << ','
                       << t.ddgi << ',' << p.bytes << ',' << p.valid << ',' << p.probeCount << ',' << p.updated
                       << ',' << rays << ',' << p.sleeping << ',' << (lane.cache ? settings.probesPerFrame : 0)
                       << ',' << (lane.cache ? settings.raysPerProbe : 0) << ',' << (lane.cache ? settings.intensity : 0.f)
                       << ',' << settings.feedback << ',' << rt.reservoirBytes << '\n';
            }
            const auto& submitted = RayQueryTestAccess::SubmittedGraph(renderer);
            g.frame = submitted.frame;
            g.passes = submitted.passes;
            g.profileContext = submitted.profileContext;
            slot.probes = cache;
        }
        frames.flush();
        const auto prefix = std::string("restir-cache-")+lane.name+"-";
        for (bool indirect : {false,true}) {
            const char* view = indirect ? "indirect" : "lit";
            r.giLighting.debugView = indirect ? GiDebugView::Indirect : GiDebugView::Off;
            if (indirect) for (int i=0; i<4; ++i) submit();
            constexpr size_t channels = 1280*720*3;
            std::vector<uint16_t> sum(channels);
            std::vector<uint32_t> squares(channels);
            Capture previous;
            double adjacent = 0, total = 0, variance = 0;
            for (int i=0; i<images; ++i) {
                submit();
                auto image = RayQueryTestAccess::Read(renderer,i ? fs::path{} : output/(prefix+view+".png"));
                Require(image.rgb.size()==channels, "Unexpected ReSTIR GI cache image size");
                if (i) adjacent += MeanDelta(previous,image);
                for (size_t j=0; j<channels; ++j) {
                    const int v = image.rgb[j];
                    sum[j] += v;
                    squares[j] += v*v;
                }
                previous = std::move(image);
            }
            for (size_t j=0; j<channels; ++j) {
                total += sum[j];
                variance += squares[j] - double(sum[j])*sum[j]/images;
            }
            Require(total>0, "Black ReSTIR GI cache comparison image");
            still << lane.name << ',' << view << ',' << pose << ',' << images << ",0," << total/(channels*images)
                  << ',' << adjacent/(images-1) << ',' << std::sqrt(variance/(channels*(images-1))) << std::endl;
        }
        if (lane.cache) {
            // The isolated signal at night is close to RGB8 quantization.
            // Apply +4 EV only to this separate, post-filter diagnostic.
            r.rtgi.cacheOnly = true;
            r.rtgi.cachePreviewEv = 4;
            for (int i=0; i<6; ++i) submit();
            const auto image = RayQueryTestAccess::Read(renderer,output/(prefix+"only-ev4.png"));
            double total = 0;
            for (auto value : image.rgb) total += value;
            Require(!rt.emitterRayBudget && cache.valid > cache.updated &&
                total > .001*image.rgb.size(), "No isolated ReSTIR GI cache contribution");
            still << lane.name << ",cache-only," << pose << ",1,4," << total/image.rgb.size() << ",," << std::endl;
        }
    }
    Require(frames.good() && still.good(), "Could not save ReSTIR GI cache metrics");
    r = saved;
    std::cout << "PASS ReSTIR GI cache comparison, fixed pose 30, off/gather/feedback" << std::endl;
}

// Optional local fixture for comparing different builds. Bind the recorded
// matrices to this process's live palette and entities, in verified order.
static void RestirGiRideFixture(RenderSystem& renderer, RiderReplay& ride) {
#ifdef _WIN32
    const auto* value = _wgetenv(L"STEER_RESTIR_GI_RIDE");
#else
    const auto* value = std::getenv("STEER_RESTIR_GI_RIDE");
#endif
    if (!value || !*value) return;
    const fs::path path(value);
    Require(path.is_absolute(), "STEER_RESTIR_GI_RIDE requires an absolute filename");
    Require(ride.frames.size()==61 && ride.palette && !ride.palette->empty() && !ride.entities.empty(),
        "Incomplete live ReSTIR GI recording");
    std::string signature = "BackToLeeds/ReSTIR-GI/1/61/" + std::to_string(ride.palette->size()) +
        "/" + std::to_string(ride.entities.size()) + "\n";
    for (const auto e : ride.entities) {
        const auto name = e.name();
        if (name.size()) signature += name.c_str();
        signature += e.has<RiderBinding>() ? "/rider" : "/bike";
        if (const auto* part = e.try_get<MeshComponent>()) {
            const auto& mesh = RayQueryTestAccess::Mesh(renderer, part->meshIndex);
            signature += "/" + std::to_string(mesh.positions.size()) + "/" + std::to_string(mesh.indices.size());
        }
        signature += '\n';
    }

    const bool load = fs::exists(path);
    std::fstream file(path, std::ios::binary | (load ? std::ios::in : std::ios::out | std::ios::noreplace));
    Require(file.is_open(), "Cannot open ReSTIR GI ride fixture");
    if (load) {
        std::string header(signature.size(), '\0');
        file.read(header.data(), header.size());
        Require(file.good() && header==signature, "Incompatible ReSTIR GI ride fixture or entity order");
    } else file.write(signature.data(),signature.size());

    static_assert(sizeof(glm::mat4)==16*sizeof(float));
    auto transfer = [&](glm::mat4& matrix) {
        auto* bytes = reinterpret_cast<char*>(&matrix);
        if (load) file.read(bytes,sizeof(matrix));
        for (int col=0; col<4; ++col) for (int row=0; row<4; ++row)
            Require(std::isfinite(matrix[col][row]), "Invalid matrix in ReSTIR GI ride fixture");
        if (!load) file.write(bytes,sizeof(matrix));
        Require(file.good(), "Incomplete ReSTIR GI ride fixture");
    };
    for (auto& frame : ride.frames) {
        Require(frame.bones.size()==ride.palette->size() && frame.transforms.size()==ride.entities.size(),
            "Inconsistent ReSTIR GI pose layout");
        transfer(frame.camera);
        for (auto& bone : frame.bones) transfer(bone);
        for (auto& transform : frame.transforms) transfer(transform);
    }
    if (load) Require(file.peek()==std::char_traits<char>::eof(), "Trailing ReSTIR GI ride data");
    file.close();
    Require(!file.fail(), "Could not finish ReSTIR GI ride fixture");
    std::cout << (load ? "Loaded" : "Recorded") << " ReSTIR GI ride fixture (61 poses)" << std::endl;
}

#include "HybridGiReplay.inl"

// One recording feeds all timing and image lanes. The second half of a cycle
// visits the same camera, chassis and joint matrices in reverse order.
static void CheckRestirGiReplay(RenderSystem& renderer, const fs::path& output, RiderReplay ride) {
    RestirGiRideFixture(renderer,ride);
    using Technique = RtgiTechnique;
    using Lane = RestirGiReplayLane;
    constexpr Lane original[]{{"classic",Technique::Classic}, {"guided",Technique::VarianceGuided},
                              {"restir",Technique::RestirGi}};
    const auto* test = std::getenv("STEER_HYBRID_GI_TEST");
    const bool hybrid = test && std::string(test)=="1";
    const auto lanes = hybrid ? std::span<const Lane>(hybridGiLanes) : std::span<const Lane>(original);
    const int rounds = int(lanes.size()), warmup = hybrid ? 96 : 48;
    struct CacheChecks {
        bool previous = cacheRtgi;
        ~CacheChecks() { cacheRtgi = previous; }
    } restore;
    if (hybrid) cacheRtgi = true;
    constexpr int period = 120, fixedPose = 30, samples = 24, referenceFrames = 48;
    Require(ride.frames.size() == 61 && ride.frames.front().bones != ride.frames.back().bones &&
        ride.frames.front().camera != ride.frames.back().camera, "Missing motion in ReSTIR GI recording");
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    const auto& rt = state.capabilities.rtgi;
    auto select = [&](Lane lane, bool indirect, bool reference = false) {
        r = saved;
        ConfigureRtgiComparison(r,RtgiPath::Rtgi);
        r.ssrEnabled = true;
        r.reflections.mode = ReflectionMode::Hybrid;
        r.rtgi.technique = lane.technique;
        if (hybrid) {
            r.rtgi.ddgiCache = lane.cache;
            r.rtgi.hybridBounce = lane.percent > 0;
            r.rtgi.secondBounceBudget = lane.percent;
            if (lane.cache || lane.percent) ++state.editor.ddgiResetSequence;
        }
        r.giLighting.debugView = indirect ? GiDebugView::Indirect : GiDebugView::Off;
        if (reference) {
            r.rtgi.samples = 4;
            r.rtgi.historyWeight = 0.f;
            r.rtgi.adaptive = false;
        }
        renderer.ResetTemporalHistory();
    };
    const auto poseAt = [](int step) {
        const int t = step % period;
        return std::min(t,period-t);
    };
    auto submit = [&](int step) {
        const int pose = poseAt(step);
        ride.Apply(pose);
        SkinTick(renderer,ride.frames[pose].camera);
        CheckRtgiPath(renderer,"restir-gi",RtgiPath::Rtgi);
        const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
        Require(renderer.HasPresentedFrame() && g.warnings.empty() && !state.capabilities.dlssActive &&
            g.profileContext.width == 1280 && g.profileContext.height == 720 && rt.width == 640 && rt.height == 360 &&
            renderer.RenderCameraState().camera2world == ride.frames[pose].camera &&
            r.environment == saved.environment && !r.eyeAdaptation.enabled && r.bloomExposure == saved.bloomExposure &&
            rt.cache.active == (r.rtgi.ddgiCache || r.rtgi.Hybrid()) &&
            (!r.rtgi.Guided() || rt.skinnedCount >= 2), "Invalid ReSTIR GI replay frame");
        Require((rt.reservoirBytes != 0) == (r.rtgi.technique == Technique::RestirGi),
            "Missing ReSTIR GI buffers or reservoirs retained by another method");
    };

    fs::create_directories(output);
    std::ofstream frames(output/"restir-gi-frames.csv"), pairs(output/"restir-gi-pairs.csv"),
        still(output/"restir-gi-static.csv");
    frames << "mode,round,order,sample,pose,frame,frame_ms,gi_ms,trace_ms,temporal_ms,spatial_ms,composite_ms,"
              "reflections_ms,as_ms,tlas_ms,skinning_ms,primary_budget,emitter_budget,reservoir_bytes,exposure";
    if (hybrid) frames << ",rtgi_ms,ddgi_ms,second_filter_ms,cache_bytes,second_bytes,second_budget,second_rays,"
                           "second_valid,probes,updated,probe_rays";
    frames << '\n';
    pairs << "mode,view,pose,out_mean_rgb8,return_mean_rgb8,mae_rgb8\n";
    still << "mode,view,pose,frames,mean_rgb8,adjacent_mae_rgb8,temporal_rms_rgb8,proxy_frames,"
             "proxy_mean_rgb8,bias_rgb8,mean_image_mae_rgb8,frame_mae_rgb8\n";
    Require(frames.good() && pairs.good() && still.good(), "Cannot open ReSTIR GI comparison results");

    // Rotate each solver through each position. Retire the exact
    // submitted graph from each flight slot before reusing it. No image I/O.
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0,"ReSTIR GI replay requires GPU timestamps");
    std::vector<FrameGraph> pending(lag);
    std::vector<HybridGiSubmission> workSlots(hybrid ? lag : 0);
    FrameGraphProfiling timing;
    for (int round=0; round<rounds; ++round) for (int order=0; order<rounds; ++order) {
        const auto lane = lanes[(round+order)%rounds];
        select(lane,false);
        for (int i=period-warmup; i<period; ++i) submit(i);
        // A moving near grid may just have scrolled in unlit cells. Only
        // the fixed grid is expected to have completed its entire sweep.
        Require(!rt.cache.active || (rt.cache.valid > rt.cache.updated &&
            rt.cache.valid - rt.cache.nearValid == rt.cache.probeCount - rt.cache.nearCount),
            "Incomplete hybrid GI cache warmup");
        uint64_t secondRays = 0;
        const auto budget = rt.rayBudget, emitters = rt.emitterRayBudget;
        const auto bytes = rt.reservoirBytes;
        for (int i=0; i<period+lag; ++i) {
            submit(i);
            Require(r.rtgi.technique==lane.technique && budget==640*360 && rt.rayBudget==budget &&
                rt.emitterRayBudget==emitters && rt.reservoirBytes==bytes && state.capabilities.reflections.active,
                "RTGI method, work budget or reflection path changed during timing");
            auto& g = pending[i % lag];
            if (i>=lag) {
                const RtgiTimes t(g,timing,renderer,RtgiPath::Rtgi);
                const ReflectionTimings refl(g);
                frames << lane.name << ',' << round << ',' << order << ',' << i-lag << ',' << poseAt(i-lag)
                       << ',' << g.frame << ',' << *g.gpu.milliseconds << ',' << t.rtgi+t.ddgi << ',' << t.trace
                       << ',' << t.temporal << ',' << t.spatial << ',' << t.composite << ',' << refl.Total()
                       << ',' << refl.builds << ',' << refl.tlas << ',' << refl.skinning << ',' << budget
                       << ',' << emitters << ',' << bytes << ',' << r.bloomExposure;
                if (hybrid) secondRays += workSlots[i%lag].Retire(frames,lane,rt,g,t);
                frames << '\n';
            }
            if (hybrid) workSlots[i%lag].Record(rt);
            const auto& current = RayQueryTestAccess::SubmittedGraph(renderer);
            g.frame = current.frame;
            g.passes = current.passes;
            g.profileContext = current.profileContext;
        }
        frames.flush();
        Require(frames.good(),"Could not write ReSTIR GI timing data");
        Require(!lane.percent || secondRays>0, "Hybrid GI issued no second-bounce rays");
    }

    constexpr size_t channels = 1280*720*3;
    const auto mean = [](const Capture& image) {
        double total = 0;
        for (auto v : image.rgb) total += v;
        return total/image.rgb.size();
    };
    for (bool indirect : {false,true}) {
        const char* view = indirect ? "indirect" : "lit";
        // Display-referred proxy, not path-traced ground truth. Independent
        // 4 spp guided frames retain rider geometry but reuse no GI history
        // or reservoirs. Average before comparing to avoid quantizing again.
        select(original[1],indirect,true);
        for (int i=0; i<64; ++i) submit(fixedPose);
        std::vector<uint16_t> reference(channels);
        double referenceMean = 0;
        for (int i=0; i<referenceFrames; ++i) {
            submit(fixedPose);
            Require(rt.rayBudget==4*640*360 && !r.rtgi.adaptive && r.rtgi.historyWeight==0.f,
                "Changed 4 spp reference settings");
            const auto image = RayQueryTestAccess::Read(renderer,{});
            for (size_t j=0; j<channels; ++j) reference[j] += image.rgb[j];
            referenceMean += mean(image)/referenceFrames;
        }
        Require(referenceMean>0,"Empty ReSTIR GI comparison reference");
        for (const auto lane : lanes) {
            const auto prefix = std::string(lane.name)+"-"+view+"-";
            select(lane,indirect);
            for (int i=period-warmup; i<period; ++i) submit(i);
            std::array<Capture,15> outbound;
            for (int i=0; i<period; ++i) {
                submit(i);
                if (i%4!=2) continue;
                const int pose = poseAt(i);
                const bool out = i<period/2;
                const auto path = pose==fixedPose ? output/(prefix+(out ? "out.png" : "return.png")) : fs::path{};
                auto image = RayQueryTestAccess::Read(renderer,path);
                auto& first = outbound[pose/4];
                if (out) first = std::move(image);
                else pairs << lane.name << ',' << view << ',' << pose << ',' << mean(first) << ','
                           << mean(image) << ',' << MeanDelta(first,image) << '\n';
            }
            select(lane,indirect);
            for (int i=0; i<(hybrid ? 96 : 64); ++i) submit(fixedPose);
            std::vector<uint16_t> sum(channels);
            std::vector<uint32_t> sum2(channels);
            Capture previous;
            double adjacent = 0, frameMae = 0, average = 0;
            for (int i=0; i<samples; ++i) {
                submit(fixedPose);
                auto image = RayQueryTestAccess::Read(renderer,i==0 ? output/(prefix+"static.png") : fs::path{});
                for (size_t j=0; j<channels; ++j) {
                    const int v = image.rgb[j];
                    sum[j] += v;
                    sum2[j] += v*v;
                    frameMae += std::abs(v*referenceFrames-reference[j]);
                }
                average += mean(image)/samples;
                if (i) adjacent += MeanDelta(previous,image);
                previous = std::move(image);
            }
            double variance = 0, meanMae = 0;
            for (size_t j=0; j<channels; ++j) {
                const double value = double(sum[j])/samples;
                variance += sum2[j] - sum[j]*value;
                meanMae += std::abs(value-double(reference[j])/referenceFrames);
            }
            Require(average>0 && adjacent>0, "Black or frozen ReSTIR GI replay");
            still << lane.name << ',' << view << ',' << fixedPose << ',' << samples << ',' << average << ','
                  << adjacent/(samples-1) << ',' << std::sqrt(variance/(channels*(samples-1))) << ','
                  << referenceFrames << ',' << referenceMean << ',' << average-referenceMean << ','
                  << meanMae/channels << ',' << frameMae/(channels*samples*referenceFrames) << std::endl;
        }
    }
    pairs.flush();
    Require(still.good() && pairs.good(),"Could not write ReSTIR GI image metrics");
    if (hybrid) {
        CaptureHybridGiDiagnostics(renderer,output,fixedPose,select,submit);
        r = saved;
        std::cout << "PASS hybrid RTGI replay, 480 timings and 15 matched pairs per method per view" << std::endl;
        return;
    }
    // Independently verify that the selected pipeline actually reconnects
    // both types of paths. The selection and the storage size alone cannot.
    select(lanes[2],true);
    r.rtgi.debug = RtgiDebug::Sampling;
    for (int i=0; i<48; ++i) submit(fixedPose);
    std::ofstream work(output/"restir-gi-work.csv");
    work << "frame,fresh,temporal,spatial,rejected,skipped\n";
    unsigned temporalHits = 0, spatialHits = 0;
    for (int i=0; i<4; ++i) {
        submit(fixedPose);
        const auto image = RayQueryTestAccess::Read(renderer,i ? fs::path{} : output/"restir-paths.png");
        unsigned fresh = 0, temporal = 0, spatial = 0, rejected = 0, skipped = 0;
        for (unsigned y=0; y<rt.height; ++y) for (unsigned x=0; x<rt.width; ++x) {
            const auto* rgb = &image.rgb[3*(2*y*1280+2*x)];
            if (rgb[0]>200) {
                if (rgb[1]>200) ++temporal;
                else if (rgb[2]>200) ++spatial;
                else ++rejected;
            } else if (rgb[1]>200) ++fresh;
            else if (rgb[2]>200) ++skipped;
        }
        work << i << ',' << fresh << ',' << temporal << ',' << spatial << ',' << rejected << ',' << skipped << std::endl;
        temporalHits += temporal;
        spatialHits += spatial;
    }
    Require(work.good() && temporalHits && spatialHits,"Missing temporal or spatial ReSTIR GI paths");
    r = saved;
    std::cout << "PASS ReSTIR GI replay, 360 timings and 15 matched pairs per method per view" << std::endl;
    CheckRestirGiCacheComparison(renderer,output,ride);
}

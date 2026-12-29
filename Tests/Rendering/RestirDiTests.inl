// Compare independent DDGI receiver paths on the same scene state.
// Probe placement, GI gains, direct lights and display exposure stay fixed.
void ConfigureRestirDi(RenderSettings& r, bool enabled) {
    ConfigureRtgiComparison(r, RtgiPath::Ddgi);
    r.giLighting.multiBounce = true;
    r.ddgi.restirDi = enabled;
}

void CheckRestirDi(RenderSystem& renderer, const fs::path& root, const std::string& id, bool fallback = false) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    const auto& info = state.capabilities.ddgi;
    const auto output = root / id;
    fs::create_directories(output);
    const bool night = id == "leeds-night";
    const auto tick = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        renderer.Update(0.f);
        const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
        Require(renderer.HasPresentedFrame() && g.warnings.empty() && g.profileContext.width == 1280 &&
            g.profileContext.height == 720 && !state.capabilities.dlssActive, "Invalid ReSTIR DI frame");
    };
    if (fallback) {
        ConfigureRestirDi(r,true);
        r.ssgi.enabled = true;
        for (int i=0;i<12;++i) tick();
        const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
        Require(!state.capabilities.rayQueryEnabled && !info.active && !info.restirBytes &&
            !HasPass(g,"DDGI emitters") && HasPass(g,"SSGI upsample / HDR composition"), "DI fallback failed");
        r = saved;
        std::cout << "PASS ReSTIR DI SSGI fallback" << std::endl;
        return;
    }
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag>0, "No timestamp slots");
    struct Sample { FrameGraph graph; DdgiStatus probes; };
    std::vector<Sample> pending(lag);
    FrameGraphProfiling timing;
    std::ofstream frames(output/"frames.csv"), images(output/"images.csv");
    frames << "mode,round,sample,frame,frame_ms,gi_ms,emitters_ms,reflections_ms,tlas_ms,emitters,restir_bytes,"
              "updated,history,active,candidates,max_history,neighbors,radius,gain,sky_gain,probes,rays,exposure\n";
    images << "mode,view,mean_rgb8,mae_rgb8,drift_rgb8\n";
    const auto capture = [&](const std::string& file) {
        return RayQueryTestAccess::Read(renderer,output/(file+".png"));
    };
    const auto series = [&](std::string name, const char* view) {
        const auto first = capture(name+"-"+view);
        auto last = first;
        double mean=0.,delta=0.;
        for (int i=0;i<12;++i) {
            if (i) {
                tick();
                auto next = capture(name+"-"+view+"-"+std::to_string(i));
                delta += MeanDelta(last,next);
                last=std::move(next);
            }
            for(auto c:last.rgb) mean+=c;
        }
        images << name << ',' << view << ',' << mean/(12.*last.rgb.size()) << ',' << delta/11.
            << ',' << MeanDelta(first,last) << '\n';
    };
    const auto check = [&](bool enabled) {
        const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
        Require(info.active && HasPass(g,"DDGI composite") && !HasPass(g,"SSGI upsample / HDR composition") &&
            !info.restirFallback && info.restirActive == (enabled && info.emitterCount!=0) &&
            bool(info.restirBytes)==info.restirActive && HasPass(g,"DDGI emitters")==bool(info.emitterCount) &&
            info.updated<=256 && info.restirBytes<=(64ull<<20), "Unexpected ReSTIR DI dispatch or allocation");
        if (night || id=="level2") Require(info.emitterCount>10000,"Missing Leeds light index");
        Require(!r.eyeAdaptation.enabled && saved.bloomExposure==r.bloomExposure &&
            r.environment == saved.environment, "Changed lighting or exposure");
    };
    ConfigureRestirDi(r,false);
    for (int i=0;i<16;++i) tick();
    const auto camera = renderer.GetGameCameraState();
    constexpr int count=40;
    for (int round=0;round<2;++round) for(int lane=0;lane<2;++lane) {
        const bool enabled = (round+lane)%2 != 0;
        const std::string name = enabled ? "restir" : "legacy";
        ConfigureRestirDi(r,enabled);
        ++state.editor.ddgiResetSequence;
        const auto d = ResolveGiLighting(r).ddgi;
        for(int i=0;i<72;++i) {
            tick();
            if (!i) Require(!info.restirHistoryValid,"Stale DI history after reset");
        }
        check(enabled);
        Require(!info.restirActive || info.restirHistoryValid,"No temporal reuse");
        for(int i=0;i<count+lag;++i) {
            tick();
            check(enabled);
            const auto& current = renderer.GetGameCameraState();
            Require(current.camera2world==camera.camera2world && current.cameraFov==camera.cameraFov,
                "ReSTIR DI camera moved");
            auto& row = pending[i%lag];
            if(i>=lag) {
                auto& g=row.graph;
                const auto& p=row.probes;
                const RtgiTimes t(g,timing,renderer,RtgiPath::Ddgi);
                const ReflectionTimings refl(g);
                frames << name << ',' << round << ',' << i-lag << ',' << g.frame << ',' << *g.gpu.milliseconds
                    << ',' << t.ddgi << ',' << t.emitters << ',' << refl.Total() << ',' << refl.tlas
                    << ',' << p.emitterCount << ',' << p.restirBytes << ',' << p.updated << ',' << p.restirHistoryValid
                    << ',' << p.restirActive << ',' << d.restirCandidates << ',' << d.restirHistory << ',' << d.restirNeighbors
                    << ',' << d.restirRadius << ',' << d.intensity << ',' << d.skyIntensity << ',' << d.probesPerFrame
                    << ',' << d.raysPerProbe << ',' << r.bloomExposure << '\n';
            }
            if(i<count) {
                const auto& g=RayQueryTestAccess::SubmittedGraph(renderer);
                row.graph.frame=g.frame;
                row.graph.passes=g.passes;
                row.graph.profileContext=g.profileContext;
                row.probes=info;
            }
        }
        frames.flush();
        std::cout << id << " " << name << " round " << round << " lights=" << info.emitterCount
            << " history=" << info.restirHistoryValid << " bytes=" << info.restirBytes << std::endl;
        if (!round) {
            series(name,"lit");
            r.giLighting.debugView=GiDebugView::Indirect;
            for (int i=0;i<12;++i) tick();
            series(name,"gi");
            if (night) {
                for(int i=0;i<=24;++i) {
                    const float angle = .005f * float(12-std::abs(i-12));
                    const auto pose = glm::rotate(camera.camera2world,angle,glm::vec3(0,1,0));
                    Require(state.camera.SetFreeTransform(pose),"Cannot pan night camera");
                    tick();
                    capture(name+"-pan-"+std::to_string(i));
                }
                Require(state.camera.SetFreeTransform(camera.camera2world),"Cannot restore night camera");
                tick();
            }
        }
    }
    if (night) {
        ConfigureRestirDi(r,true);
        r.ddgi.restirHistory=0;
        r.ddgi.restirNeighbors=0;
        for (int i=0;i<5;++i) tick();
        Require(info.restirActive && !info.restirHistoryValid, "History switch ignored");
        capture("fresh-only");
        ConfigureRestirDi(r,true);
        tick();
        Require(!info.restirHistoryValid, "Stale reservoirs after settings switch");
        tick();
        Require(info.restirHistoryValid, "No reuse after restoring settings");
        r.giLighting.intensity=0;
        tick();
        Require(!info.restirActive && !info.restirBytes &&
            !HasPass(RayQueryTestAccess::SubmittedGraph(renderer),"DDGI emitters"), "Disabled DI still running");
        ConfigureRestirDi(r,false);
        tick();
        check(false);
    }
    Require(frames.good() && images.good(), "Writing DI metrics failed");
    r=saved;
    std::cout << "PASS paired ReSTIR DI " << id << std::endl;
}

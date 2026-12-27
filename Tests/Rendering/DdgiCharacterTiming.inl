// A/B replay. The rider, rigid transforms, view and frame numbers are
// identical across lanes. Switch outside sample windows and exclude all
// readbacks and first-use pipelines from steady-state timing.
struct CharacterMode {
    const char* name;
    bool shared, shadows, primary, cutouts;
    bool rebuild{};

    void Set(RenderSettings& r) const {
        r.reflections.skinned = r.contactShadows.skinned = shared;
        r.ddgi.skinnedOcclusion = shadows;
        r.ddgi.skinnedBounce = primary;
        r.rayAlphaTest = cutouts;
        r.reflections.refitTlas = !rebuild;
    }
};

constexpr CharacterMode characterModes[]{
    {"rigid",false,false,false,false}, {"shadow",false,true,false,false},
    {"surface",false,true,true,false}, {"resident",true,false,false,false},
    {"reuse-shadow",true,true,false,false}, {"reuse-surface",true,true,true,false},
    {"alpha",true,true,true,true},
    // Long uninterrupted play also compares a complete TLAS rebuild.
    {"build-shadow",false,true,false,false,true}, {"build-surface",false,true,true,false,true}
};

struct CharacterReplaySettings {
    int height{};
    bool continuous{};
};

void CheckCharacterBudget(const RenderCapabilities& caps, CharacterMode mode) {
    const auto& gi = caps.ddgi;
    const auto& rays = caps.rayQuery;
    Require(gi.active && gi.message.empty() && rays.active && rays.cutoutMessage.empty() && rays.skinMessage.empty(),
        "Unexpected DDGI or RT fallback");
    Require(gi.updated==256 && !gi.sleeping && gi.rayCount<=16384 && gi.placementRays<=256*52 &&
        gi.prioritized<=64 && gi.skinnedUpdated<=gi.localUpdated && gi.localUpdated<=256 &&
        gi.localPending<=gi.probeCount && !gi.skinnedFallback, "Pose scheduling exceeded its bounds");
    Require(mode.shadows ? gi.skinnedDraws>=2 : !gi.skinnedDraws, "Unexpected DDGI skin coverage");
    Require(mode.shared || mode.shadows ?
        (rays.skinnedInstances>=2 && rays.skinnedTriangles>=35000 && rays.skinnedTriangles<=64000 && rays.skinnedBytes) :
        (!rays.skinnedInstances && !rays.skinnedBytes), "Wrong geometry budget or slot retirement");
    Require(mode.cutouts || (!rays.cutoutInstances && !rays.cutoutBytes), "Unused cutout allocations");
}

void TimeCharacters(RenderSystem& renderer, const fs::path& output, const std::string& id, auto&& advance,
                    CharacterReplaySettings replay = {}) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    auto& gi = r.ddgi;
    struct Submitted {
        FrameGraph graph;
        DdgiStatus probes;
        RayQueryStatistics rayStats;
    };
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag > 0, "GPU timestamps unavailable");
    std::vector<Submitted> pending(lag);
    FrameGraphProfiling timing;
    const auto& rays = state.capabilities.rayQuery;
    const auto& s = state.capabilities.ddgi;
    gi.adaptiveUpdates = gi.indirectOnly = gi.skyOcclusion = gi.skyOnly = false;
    gi.showProbes = gi.showLocalUpdates = false;
    gi.schedule = DdgiSchedule::LocalPriority;
    gi.probesPerFrame = 256;
    gi.raysPerProbe = 64;
    gi.localBudget = .25f;
    gi.skinnedRadius = DdgiSettings{}.skinnedRadius;
    gi.skinnedResponse = DdgiSettings{}.skinnedResponse;
    gi.fastResponse = true;
    r.reflections.skinnedBudget = 64000;
    r.contactShadows.mode = DirectionalShadowMode::Hybrid;
    r.contactShadows.showMask = false;
    r.ssrEnabled = true;
    r.reflections.mode = ReflectionMode::Hybrid;
    r.reflections.technique = ReflectionTechnique::Ggx;
    r.reflections.hybridSteps = 64;
    r.eyeAdaptation.enabled = false;
    const auto [fixedHeight,continuous] = replay;
    const int n = int(std::size(characterModes)) - (continuous ? 0 : 2);
    for (bool hd : {false,true}) {
        if (fixedHeight && (fixedHeight==1080)!=hd) continue;
        const int samples = continuous ? (hd?240:480) : (id=="level2"?30:60);
        const int segments = continuous ? 1 : 120 / samples;
        const int rounds = continuous ? 2 : (hd?2:4);
        const std::string prefix = id + (hd?"-1080p":"-720p");
        const VkExtent2D size = hd ? VkExtent2D{1920,1080} : VkExtent2D{1280,720};
        if (!fixedHeight) glfwSetWindowSize(renderer.GetGLFWWindow(),int(size.width),int(size.height));
        // VMA block and allocation footprints, outside the sampled frames.
        // These do not imply physical residency under OS memory pressure.
        std::ofstream heaps(output/(prefix+"-memory.csv"));
        heaps << "mode,round,part,heap,device_local,size,reserved,allocated\n";
        std::ofstream csv(output/(prefix+".csv"));
        csv << "mode,round,sample,frame,frame_ms,ddgi_ms,placement_ms,trace_ms,integrate_ms,emitters_ms,"
               "composite_ms,as_ms,skin_ms,blas_ms,tlas_ms,contact_ms,reflections_ms,rt_trace_ms,schedule_us,"
               "updated,primary,placement,priority,local,pose,pending,wait,checks,full,scrolled,bytes,dynamic_bytes,"
               "alpha_bytes,masked,alpha_maps,triangles,instance_upload_bytes,instances\n";
        // First-use skin allocations and shader compilation are not a frame tax.
        for (auto mode : std::span(characterModes).first(n)) {
            mode.Set(r);
            for (int i=0;i<(id=="level2"?90:36);++i) advance(i);
            CheckCharacterBudget(state.capabilities, mode);
        }
        std::cout << "Timing " << prefix << " cutouts=" << rays.cutoutInstances << " maps=" << rays.cutoutMaps
            << " emitters=" << s.emitterCount << " contacts=" << state.capabilities.contactShadows.active
            << " AS bytes=" << rays.bytes << " BLAS=" << rays.blasCount << " instances=" << rays.instanceCount << std::endl;
        const auto measured = [&](CharacterMode mode, int round, int part) {
            mode.Set(r);
            const auto play = [&](int i) { advance((240+part*samples+i)%120); };
            ++state.editor.ddgiResetSequence;
            for (int i=continuous?-240:-48;i<0;++i) play(i);
            const auto write = [&](const Submitted& row,int i) {
                const auto& graph = row.graph;
                const auto& s = row.probes;
                const auto& rays = row.rayStats;
                const auto ms = [&](const char* name) {
                    for (const auto& p : graph.passes) if (p.name==name) return p.gpu.milliseconds.value_or(0.);
                    return 0.;
                };
                const auto placement = ms("DDGI placement"), trace = ms("DDGI trace");
                const auto integrate = ms("DDGI integrate"), emitters = ms("DDGI emitters");
                const auto composite = ms("DDGI composite");
                const auto total = placement+trace+integrate+emitters+composite;
                const ReflectionTimings rt(graph);
                Require(placement>0 && trace>0 && integrate>0 && composite>0, "Incomplete probe timing");
                Require(rays.tlasUploadBytes<=rays.instanceCount*sizeof(VkAccelerationStructureInstanceKHR),
                    "TLAS inputs uploaded more than once");
                const int playback = continuous ? round*(samples/120)+i/120 : round;
                csv << mode.name << ',' << playback << ',' << (part*samples+i)%120 << ',' << graph.frame << ','
                    << *graph.gpu.milliseconds << ',' << total << ',' << placement << ',' << trace << ','
                    << integrate << ',' << emitters << ',' << composite << ',' << rt.builds << ',' << rt.skinning
                    << ',' << rt.skinBlas << ',' << rt.tlas << ',' << ms(kContactTrace) << ',' << rt.Total()
                    << ',' << rt.trace << ',' << s.scheduleUs << ',' << s.updated << ',' << s.rayCount << ','
                    << s.placementRays << ',' << s.prioritized << ',' << s.localUpdated << ',' << s.skinnedUpdated
                    << ',' << s.localPending << ',' << s.oldestPending << ',' << s.placementChecks << ','
                    << s.fullPlacement << ',' << s.scrolled << ',' << s.bytes << ',' << rays.skinnedBytes << ','
                    << rays.cutoutBytes << ',' << rays.cutoutInstances << ',' << rays.cutoutMaps << ','
                    << rays.skinnedTriangles << ',' << rays.tlasUploadBytes << ',' << rays.instanceCount << '\n';
            };
            // The editor replaces the last completed graph with a pending
            // one on layout changes. Measure the actual retired submission
            // instead, including expensive frames where the pass list changed.
            std::uint32_t tagged = 0;
            for (int tick=0;tick<samples+lag;++tick) {
                play(tick);
                CheckCharacterBudget(state.capabilities,mode);
                auto& row = pending[tick%lag];
                if (tick>=lag) {
                    timing.Complete(row.graph,RayQueryTestAccess::CompletedTiming(renderer));
                    Require(row.graph.timingState==FrameGraph::TimingState::Ready &&
                        row.graph.gpu.milliseconds.has_value() && row.graph.warnings.empty() && s.statsReady,
                        "Missing or mismatched GPU timestamps in replay");
                    // DDGI ray counters also arrive with the slot fence.
                    row.probes.rayCount = s.rayCount;
                    row.probes.placementRays = s.placementRays;
                    write(row,tick-lag);
                    tagged += row.probes.skinnedUpdated;
                }
                if (tick<samples) {
                    const auto& frame = RayQueryTestAccess::SubmittedGraph(renderer);
                    row.graph.frame = frame.frame;
                    row.graph.passes = frame.passes;
                    row.graph.warnings = frame.warnings;
                    row.graph.profileContext = frame.profileContext;
                    row.probes = s;
                    row.rayStats = rays;
                }
            }
            RayQueryTestAccess::WriteHeaps(renderer,heaps,mode.name,round,part);
            heaps.flush();
            csv.flush();
            Require(csv.good() && (mode.shadows ? tagged!=0 : tagged==0), "Missing or stale pose work");
        };
        for (int round=0;round<rounds;++round) {
            for (int part=0;part<segments;++part) {
                const int index = round*segments+part;
                // Reverse every other block and rotate the first lane on
                // each pair, distributing warm-device effects across modes.
                for (int j=0;j<n;++j) {
                    const int lane = ((index&1 ? n-1-j : j) + index/2)%n;
                    measured(characterModes[lane],round,part);
                }
            }
            std::cout << "Completed " << prefix << " loop " << round+1 << std::endl;
        }
        RayQueryTestAccess::EnableCapture(renderer);
        characterModes[6].Set(r);
        for (int i=0;i<18;++i) advance(i);
        RayQueryTestAccess::Read(renderer,output/(prefix+".png"),size);
    }
    if (fixedHeight) return;
    glfwSetWindowSize(renderer.GetGLFWWindow(),1280,720);
    for (int i=0;i<24;++i) advance(i);
}

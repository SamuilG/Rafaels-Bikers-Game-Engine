// Compare independent DDGI receiver paths on the same scene state.
// Probe placement, GI gains, direct lights and display exposure stay fixed.
void ConfigureRestirDi(RenderSettings& r, bool enabled) {
    ConfigureRtgiComparison(r, RtgiPath::Ddgi);
    r.independentEmitters = r.unifiedDi = r.adaptiveUnifiedDi = r.enhancedEmitterDi = r.stableEmitterDi = r.emitterOnly = false;
    r.giLighting.multiBounce = true;
    r.ddgi.restirDi = enabled;
    r.ddgi.restirV2 = enabled;
}

#ifdef STEER_TEST_INDEPENDENT_EMITTERS
// Keep the existing Bikers gameplay warm-up, level loads and night camera.
// The same matrix runs on every level without editing the saved scene.
void CheckRestirDi(RenderSystem& renderer, const fs::path& root, const std::string& id, bool fallback = false) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    const auto& caps = state.capabilities;
    const auto& di = caps.emitters;
    const auto output = root / id;
    fs::create_directories(output);
    const auto tick = [&] {
        glfwPollEvents();
        renderer.BeginGameFrame();
        renderer.Update(0.f);
        const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
        Require(renderer.HasPresentedFrame() && g.warnings.empty() && g.profileContext.width == 1280 &&
            g.profileContext.height == 720 && !caps.dlssActive, "Invalid independent lighting frame");
    };
    using Path = RtgiPath;
    using Screen = ScreenSpaceGiMethod;
    enum Method { Legacy, V1, V2, Unified, Adaptive, Enhanced, Stable, Visibility, AdaptiveVisibility, SoftVisibility, PenumbraBudget, NoSpecular };
    struct Lane {
        const char* name;
        Path path;
        Method method = V2;
        bool independent = true, cache = false, classic = false;
        Screen screen = Screen::VisibilitySlices;
    };
#if defined(STEER_TEST_PENUMBRA_BUDGET)
    constexpr Method tested = PenumbraBudget;
    constexpr Lane lanes[]{
        {"soft",Path::Off,SoftVisibility}, {"budget",Path::Off,PenumbraBudget},
        {"headlight-soft",Path::Off,SoftVisibility}, {"headlight-budget",Path::Off,PenumbraBudget},
        {"rig-soft",Path::Off,SoftVisibility}, {"rig-budget",Path::Off,PenumbraBudget}
    };
#elif defined(STEER_TEST_ADAPTIVE_VISIBILITY)
    constexpr Method tested = SoftVisibility;
    constexpr Lane lanes[]{
        {"full",Path::Off,Visibility}, {"adaptive",Path::Off,AdaptiveVisibility}, {"soft",Path::Off,SoftVisibility},
        {"headlight-full",Path::Off,Visibility}, {"headlight-adaptive",Path::Off,AdaptiveVisibility}, {"headlight-soft",Path::Off,SoftVisibility},
        {"rig-full",Path::Off,Visibility}, {"rig-adaptive",Path::Off,AdaptiveVisibility}, {"rig-soft",Path::Off,SoftVisibility}
    };
#elif defined(STEER_TEST_LOCAL_VISIBILITY)
    constexpr Method tested = Visibility;
    constexpr Lane lanes[]{
        {"stable",Path::Off,Stable}, {"visibility",Path::Off,Visibility},
        {"headlight-stable",Path::Off,Stable}, {"headlight-visibility",Path::Off,Visibility},
        {"rig-stable",Path::Off,Stable}, {"rig-visibility",Path::Off,Visibility}
    };
#elif defined(STEER_TEST_STABLE_DI)
    constexpr Method tested = Stable;
    constexpr Lane lanes[]{
        {"enhanced",Path::Off,Enhanced}, {"stable",Path::Off,Stable},
        {"stable-no-specular",Path::Off,NoSpecular},
        {"ddgi-enhanced",Path::Ddgi,Enhanced}, {"ddgi-stable",Path::Ddgi,Stable},
        {"ssgi-enhanced",Path::Ssgi,Enhanced}, {"ssgi-stable",Path::Ssgi,Stable},
        {"guided-enhanced",Path::Rtgi,Enhanced}, {"guided-stable",Path::Rtgi,Stable},
        {"rig-enhanced",Path::Off,Enhanced}, {"rig-stable",Path::Off,Stable}
    };
#elif defined(STEER_TEST_ENHANCED_DI)
    constexpr Method tested = Enhanced;
    constexpr Lane lanes[]{
        {"adaptive",Path::Off,Adaptive}, {"enhanced",Path::Off,Enhanced},
        {"enhanced-no-specular",Path::Off,NoSpecular},
        {"ddgi-adaptive",Path::Ddgi,Adaptive}, {"ddgi-enhanced",Path::Ddgi,Enhanced},
        {"ssgi-adaptive",Path::Ssgi,Adaptive}, {"ssgi-enhanced",Path::Ssgi,Enhanced},
        {"guided-adaptive",Path::Rtgi,Adaptive}, {"guided-enhanced",Path::Rtgi,Enhanced},
        {"rig-adaptive",Path::Off,Adaptive}, {"rig-enhanced",Path::Off,Enhanced}
    };
#elif defined(STEER_TEST_ADAPTIVE_DI)
    constexpr Method tested = Adaptive;
    constexpr Lane lanes[]{
        {"unified",Path::Off,Unified}, {"adaptive",Path::Off,Adaptive},
        {"ddgi-unified",Path::Ddgi,Unified}, {"ddgi-adaptive",Path::Ddgi,Adaptive},
        {"ssgi-unified",Path::Ssgi,Unified}, {"ssgi-adaptive",Path::Ssgi,Adaptive},
        {"guided-unified",Path::Rtgi,Unified}, {"guided-adaptive",Path::Rtgi,Adaptive},
        {"rig-unified",Path::Off,Unified}, {"rig-adaptive",Path::Off,Adaptive}
    };
#elif defined(STEER_TEST_UNIFIED_DI)
    constexpr Method tested = Unified;
    constexpr Lane lanes[]{
        {"restir2",Path::Off}, {"unified",Path::Off,Unified},
        {"ddgi",Path::Ddgi}, {"ddgi-unified",Path::Ddgi,Unified},
        {"ssgi",Path::Ssgi}, {"ssgi-unified",Path::Ssgi,Unified},
        {"guided",Path::Rtgi}, {"guided-unified",Path::Rtgi,Unified},
        {"rig-restir2",Path::Off}, {"rig-unified",Path::Off,Unified}
    };
#else
    constexpr Method tested = V2;
    constexpr Lane lanes[]{
        {"off",Path::Off,V2,false}, {"legacy",Path::Off,Legacy}, {"restir",Path::Off,V1},
        {"restir2",Path::Off}, {"ddgi-original",Path::Ddgi,V2,false}, {"ddgi",Path::Ddgi},
        {"ssgi",Path::Ssgi}, {"rays",Path::Ssgi,V2,true,false,false,Screen::RayMarch},
        {"cascades",Path::Ssgi,V2,true,false,false,Screen::RadianceCascades},
        {"classic",Path::Rtgi,V2,true,false,true}, {"guided",Path::Rtgi}, {"cache",Path::Rtgi,V2,true,true}
    };
#endif
    constexpr bool paired = tested >= Unified;
    constexpr bool localComparison = tested >= Visibility;
    constexpr bool compareBudget = tested == PenumbraBudget;
    constexpr bool compareLocalModes = tested == SoftVisibility || compareBudget;
    constexpr auto localMode = [](Method method) {
        return method == PenumbraBudget ? 3 : method == SoftVisibility ? 2 : method == AdaptiveVisibility ? 1 : 0;
    };
    const auto configure = [&](const Lane& lane) {
        ConfigureRtgiComparison(r,lane.path);
        r.giEnabled = lane.path != Path::Off;
        r.giLighting.multiBounce = true;
        r.independentEmitters = lane.independent;
        r.unifiedDi = lane.method >= Unified;
        r.adaptiveUnifiedDi = lane.method >= Adaptive;
        r.enhancedEmitterDi = lane.method >= Enhanced;
        r.stableEmitterDi = tested >= Stable && lane.method >= Stable;
        r.localSpecularVisibility = localComparison && lane.method >= Visibility;
        r.localVisibilityMode = localMode(lane.method);
        r.localVisibilityReuse = .85f;
        r.localLightRadius = .08f;
        if (compareBudget) {
            r.localPenumbraAngle = .6f;
            r.localPenumbraRefine = true;
        }
        r.localVisibilityDistance = 32.f;
        r.localVisibilityBudget = 2;
        r.localVisibilityOnly = false;
        r.emitterSpecularImportance = .8f;
        r.emitterSpecularHistory = 32;
        r.emitterSpecularResponse = .8f;
        r.emitterRange = 1.35f;
        r.emitterDirection = .65f;
        r.emitterSpecular = lane.method == NoSpecular ? 0.f : .7f;
        r.emitterRoughness = .18f;
        r.emitterCalibration = .5f;
        r.diImportance = .85f;
        r.diStability = .8f;
        r.diVisibilityBudget = 2;
        r.localLightShare = .5f;
        r.emitterIntensity = 1.f;
        r.emitterOnly = false;
        r.ssgi.method = lane.screen;
        r.ddgi.restirDi = lane.method != Legacy;
        r.ddgi.restirV2 = lane.method >= V2;
        r.rtgi.technique = lane.classic ? RtgiTechnique::Classic : RtgiTechnique::VarianceGuided;
        r.rtgi.sampleEmitters = true;
        r.rtgi.ddgiCache = lane.cache;
    };
    if (fallback) {
        configure({"fallback",Path::Ddgi,tested});
        r.ssgi.enabled = true;
        for (int i=0;i<10;++i) tick();
        CheckRtgiPath(renderer,id,Path::Ssgi,true);
        Require(!di.active && !di.unifiedActive && !di.restirBytes && !HasPass(RayQueryTestAccess::SubmittedGraph(renderer),"Static emitters"),
            "Independent DI active without ray queries");
        configure({"fallback-off",Path::Off,tested});
        for (int i=0;i<4;++i) tick();
        CheckRtgiPath(renderer,id,Path::Off,true);
        Require(!di.active && !di.unifiedActive && !di.restirBytes, "Emitter resources retained without ray queries");
        r=saved;
        std::cout << "PASS independent emitter fallback" << std::endl;
        return;
    }

    const bool night = id == "leeds-night";
    const bool leeds = night || id == "level2";
    const bool cityComparison = tested >= Enhanced && leeds;
    // BackToLeeds may be saved at midnight. Pin the sky before recording
    // the comparison baseline and restore the authored settings on exit.
    if (cityComparison) {
        auto& sky = r.environment.atmosphere;
        sky.enabled = sky.useTimeOfDay = true;
        sky.animateTime = false;
        sky.timeHours = night ? 0.f : 12.f;
        std::cout << id << " fixed sky hour=" << sky.timeHours << std::endl;
    }
    auto expectedEnvironment = r.environment;
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    Require(lag>0,"Missing timestamp slots");
    std::vector<FrameGraph> pending(lag);
    FrameGraphProfiling timing;
    std::ofstream frames(output/"frames.csv"), images(output/"images.csv");
    frames << "mode,sample,frame,frame_ms,gi_ms,emitters_ms,composite_ms,direct_ms,emitters,restir_bytes,"
              "candidates,min_candidates,max_history,neighbors,radius,adaptive,correction,recovery,gain,sky_gain,di_gain,"
              "local_share,points,spots,unified,deferred_ms,surface_ms,adaptive_di,importance,stability,visibility_budget";
    images << "mode,mean_rgb8,mae_rgb8,drift_rgb8,paired_mae_rgb8,pan_mae_rgb8,settled_mae_rgb8";
    if (tested >= Enhanced) {
        frames << ",enhanced_di,emitter_range,emitter_direction,emitter_specular,emitter_roughness,emitter_calibration";
        images << ",road_mae_rgb8,road_gain_rgb8,road_brighter_fraction";
    }
    if (tested >= Stable) {
        frames << ",stable_di,specular_importance,specular_history,specular_response";
        images << ",road_mean_rgb8,road_static_mae_rgb8,road_static_p99_rgb8,road_pan_mae_rgb8,road_settled_mae_rgb8,"
                  "road_ggx_p99_rgb8,road_baseline_gain_rgb8,road_baseline_ggx_p99_rgb8";
    }
    if (localComparison)
        frames << ",local_visibility,local_distance,local_budget,local_only,headlight,headlight_distance,local_slots,geometry_ms,combined_ms";
    if (compareLocalModes) frames << ",local_mode,local_reuse,local_light_radius";
    if (compareBudget) frames << ",local_penumbra_angle,local_penumbra_refine";
    frames << '\n';
    images << '\n';
    const auto read = [&](const std::string& name) {
        return RayQueryTestAccess::Read(renderer,output/(name+".png"));
    };
    configure(lanes[0]);
    for (int i=0;i<16;++i) tick();
    const auto camera = renderer.GetGameCameraState();
    // The daylight run starts on the rider's follow camera. Switching modes
    // preserves its live transform and lens while allowing the same yaw sweep.
    const auto savedCamera = state.camera;
    if (cityComparison && !night)
        Require(state.camera.RequestFree() && state.camera.SetFreeTransform(camera.camera2world),
            "Cannot freeze Leeds ride camera");
    uint32_t indexed = 0, points = 0, spots = 0;
    // Count eligible scene lights independently of the renderer's DI status.
    const auto sceneLights = RayQueryTestAccess::Scene(renderer).GetLightingData();
    for (const auto& light : sceneLights.lights) {
        if (light.color.a <= 0.f || std::max({light.color.r,light.color.g,light.color.b}) <= 0.f) continue;
        points += light.position.w == float(LightType::Point);
        spots += light.position.w == float(LightType::Spot);
    }
    // The Sponza scenes have no local lights. In Leeds, the game lamps
    // can be outside the night camera. Keep the original runs untouched,
    // then test the same camera-relative pair in every loaded scene.
    auto& scene = RayQueryTestAccess::Scene(renderer);
    flecs::entity testPoint, testSpot;
    bool headlight = false;
    float headlightDistance = -1.f;
    if (localComparison && leeds) {
        const auto bikeLamp = scene.find_entity("Bike_0::headlight").id();
        for (size_t i=0; i<sceneLights.lights.size(); ++i) {
            if (!bikeLamp || sceneLights.lightEntityIds[i]!=bikeLamp) continue;
            const auto& light = sceneLights.lights[i];
            headlight = light.position.w==float(LightType::Spot) && light.color.a>0 && light.params.z>0 &&
                std::max({light.color.r,light.color.g,light.color.b})>0 && (sceneLights.localShadowMask & (1u<<i));
            headlightDistance = glm::distance(glm::vec3(light.position),glm::vec3(camera.camera2world[3]));
            std::cout << id << " bike headlight=" << headlight << " distance=" << headlightDistance
                      << " range=" << light.direction.w << " intensity=" << light.color.a << std::endl;
        }
        Require(headlight,"Leeds bike headlight missing, disabled or excluded from local shadows");
    }
    // Use the same foreground rectangle for both legs at each bearing.
    // The sidewalk occupies more of the frame in the daytime ride camera.
    struct RoadSamples {
        int right;
        int bins[3*255+1]{};
        int count{}, brighter{};
        double light{}, absolute{}, gain{};

        void add(const Capture& a, const Capture& b) {
            for (int y=576; y<680; ++y) for (int x=320; x<right; ++x) {
                int difference=0, change=0;
                for (int c=0; c<3; ++c) {
                    const int i=3*(y*1280+x)+c;
                    const int value=int(a.rgb[i])-int(b.rgb[i]);
                    light+=a.rgb[i];
                    change+=std::abs(value);
                    difference+=value;
                }
                ++bins[change];
                ++count;
                absolute+=change;
                gain+=difference;
                if (difference>=3) ++brighter;
            }
        }
        double mae() const { return absolute/(3.*count); }
        double delta() const { return gain/(3.*count); }
        double p99() const {
            int rank=(count*99+99)/100;
            for (int i=0; i<=3*255; ++i)
                if ((rank-=bins[i])<=0) return i/3.;
            return 0.;
        }
    };
    const int roadRight = night ? 853 : 720;
    const bool trackRoad = tested >= Stable && leeds;
    Capture baseline, original, naturalByMode[4];
    for (const auto& lane : lanes) {
        const bool muted = lane.method == NoSpecular;
        if (muted && !cityComparison) continue;
        const std::string name = lane.name;
        const bool rideAtNight = name.starts_with("headlight-");
        if (rideAtNight && id != "level2") continue;
        // Photograph and time the real bike at midnight before adding test
        // lights. The tower camera is too far away to exercise this source.
        if (localComparison && id == "level2") {
            expectedEnvironment.atmosphere.timeHours = rideAtNight ? 0.f : 12.f;
            r.environment.atmosphere.timeHours = expectedEnvironment.atmosphere.timeHours;
        }
        configure(lane);
        ++state.editor.ddgiResetSequence;
        const bool integrated = !lane.independent && lane.path == Path::Ddgi;
        const bool rig = name.starts_with("rig-");
        // The first mode in each light set supplies its reference image.
        // For the penumbra budget comparison this is the 12.8 soft disk.
        const bool reference = compareLocalModes ? lane.method == lanes[0].method : lane.method < tested;
        auto& natural = naturalByMode[localMode(lane.method)];
        if (rig && reference) {
            // Place the 12.6 lights off-axis and aim the spot down and across
            // the foreground. Keep both world transforms fixed during the pan.
            const bool shadows = localComparison;
            testPoint = scene.create_light_entity("Phase122TestPoint", LightType::Point, {1,.62f,.31f}, shadows ? 4.f : .75f,
                glm::translate(camera.camera2world, shadows ? glm::vec3(-1.8f,.2f,-3.6f) : glm::vec3(-.7f,.35f,-.2f)), 24.f);
            testSpot = scene.create_light_entity("Phase122TestSpot", LightType::Spot, {.32f,.65f,1}, shadows ? 9.f : 1.4f,
                glm::translate(camera.camera2world, shadows ? glm::vec3(1.8f,.4f,-2.f) : glm::vec3(.7f,.35f,-.2f)), 30.f,
                shadows ? glm::vec3(-.5f,-.7f,-1.f) : glm::vec3(.08f,-.25f,-1.f), 13, 25);
            for (auto e : {testPoint,testSpot}) {
                auto& light = e.get_mut<LightComponent>();
                light.specularMultiplier = shadows ? 1.f : 0.f;
                light.castsShadows = true;
                e.modified<LightComponent>();
            }
            if (shadows) {
                const auto lights = scene.GetLightingData();
                for (auto e : {testPoint,testSpot})
                    Require((lights.localShadowMask & lights.LightMask(e.id()))!=0,"Missing shadow-casting test light");
            }
            ++points;
            ++spots;
        }
        const bool locals = points + spots > 0;
        const auto& status = integrated ? caps.ddgi : di;
        const auto& d = r.ddgi;
        const int warm = lane.path==Path::Ddgi || lane.cache ? 72 : 24;
        for (int i=0;i<warm;++i) tick();
        if (lane.method == Legacy || (paired && &lane == &lanes[0])) {
            indexed = di.emitterCount;
            if (night || id=="level2") Require(indexed>10000, "Missing Leeds emissive geometry");
            if (id=="pbr-studio" || id=="level1") Require(indexed>0, "Missing static lights");
        }
        const bool takeover = lane.method >= Unified && locals;
        const bool active = lane.independent && (indexed || takeover);
        const bool reuse = (active || (integrated && indexed)) && lane.method != Legacy;
        const auto check = [&] {
            CheckRtgiPath(renderer,id,lane.path);
            const auto& g=RayQueryTestAccess::SubmittedGraph(renderer);
            if (localComparison && (rig || (leeds && !night))) {
                Require((di.localVisibilityMask!=0)==(lane.method>=Visibility),
                    "Local visibility silently fell back or survived a switch back to 12.5");
            }
            Require(di.unifiedActive == takeover && (!takeover || (di.pointCount==points && di.spotCount==spots)),
                "Unexpected point or spot ownership");
            Require(di.active == active && di.emitterCount == (lane.independent ? indexed : 0u) &&
                HasPass(g,"Static emitters") == active && HasPass(g,"Static emitter composite") == active,
                "Unexpected independent receiver path or changing emitter count");
            Require(HasPass(g,"DDGI emitters") == (integrated && indexed) && caps.rtgi.cache.active == lane.cache &&
                (!active || (!caps.ddgi.emitterCount && !caps.rtgi.emitterCount && !caps.rtgi.emitterRayBudget)),
                "Duplicated direct lighting, guided rays or unexpected probe cache");
            Require(!status.restirFallback && status.restirActive == reuse && status.restirHistoryValid == reuse &&
                bool(status.restirBytes)==reuse && status.restirBytes<=(64ull<<20), "Unexpected reservoir state");
            Require(!r.eyeAdaptation.enabled && saved.bloomExposure==r.bloomExposure && r.environment==expectedEnvironment,
                "Changed scene lighting or exposure");
        };
        check();
        // Complete the graph from the corresponding flight slot. No image readback
        // occurs inside the timing window, including the drain at either end.
        // Longer city windows reduce sensitivity to presentation jitter and
        // occasional queue preemption on crowded frames.
        const bool pan = paired && (night || cityComparison) && lane.path == Path::Off;
        const auto moveCamera = [&](int i) {
            const float yaw=.005f*float(12-std::abs(12-i%24));
            Require(state.camera.SetFreeTransform(glm::rotate(camera.camera2world,yaw,glm::vec3(0,1,0))),"DI pan failed");
        };
        // At least 100 samples keep the adaptive comparison's P99 distinct from the maximum rank.
        const int count = tested >= Adaptive ? 120 : leeds ? 80 : 20;
        const int timed = count + (pan ? (tested >= Adaptive ? 120 : 48) : 0);
        for (int i=0;i<timed+lag;++i) {
            if (pan && i>=count) moveCamera(i-count+1);
            tick();
            check();
            const auto current=renderer.GetGameCameraState();
            Require(((pan && i>=count) || current.camera2world==camera.camera2world) && current.cameraFov==camera.cameraFov,"DI camera moved");
            auto& g=pending[i%lag];
            if (i>=lag) {
                timing.Complete(g, RayQueryTestAccess::CompletedTiming(renderer));
                Require(g.timingState==FrameGraph::TimingState::Ready && g.gpu.milliseconds.value_or(0)>0,
                    "Missing independent emitter GPU timings");
                double lighting=0, resolve=0, composite=0, deferred=0, geometry=0;
                for (const auto& pass:g.passes) {
                    const auto t=pass.gpu.milliseconds.value_or(0);
                    if (pass.name=="Static emitters" || pass.name=="DDGI emitters") resolve+=t;
                    else if (pass.name=="Static emitter composite" || pass.name=="Static emitter bounce source") composite+=t;
                    else if (pass.category=="Deferred lighting") deferred+=t;
                    else if (pass.category=="Deferred geometry") geometry+=t;
                    else if (pass.category=="DDGI" || pass.category=="RTGI" || pass.category=="Screen-space GI") lighting+=t;
                }
                const bool moving = i-lag >= count;
                frames << name << (moving ? "-pan" : "") << ',' << i-lag-(moving ? count : 0) << ',' << g.frame << ',' << *g.gpu.milliseconds << ','
                    << lighting << ',' << resolve << ',' << composite << ',' << resolve+composite << ','
                    << status.emitterCount << ',' << status.restirBytes << ',' << d.restirCandidates << ','
                    << d.restirMinCandidates << ',' << d.restirHistory << ',' << d.restirNeighbors << ','
                    << d.restirRadius << ',' << d.restirAdaptive << ',' << d.restirCorrection << ',' << d.restirRecovery
                    << ',' << r.giLighting.intensity << ',' << r.giLighting.skyIntensity << ',' << r.emitterIntensity
                    << ',' << r.localLightShare << ',' << points << ',' << spots << ',' << di.unifiedActive
                    << ',' << deferred << ',' << deferred+resolve+composite << ',' << r.adaptiveUnifiedDi << ',' << r.diImportance
                    << ',' << r.diStability << ',' << r.diVisibilityBudget;
                if (tested >= Enhanced)
                    frames << ',' << r.enhancedEmitterDi << ',' << r.emitterRange << ',' << r.emitterDirection
                           << ',' << r.emitterSpecular << ',' << r.emitterRoughness << ',' << r.emitterCalibration;
                if (tested >= Stable)
                    frames << ',' << r.stableEmitterDi << ',' << r.emitterSpecularImportance << ','
                           << r.emitterSpecularHistory << ',' << r.emitterSpecularResponse;
                if (localComparison)
                    frames << ',' << r.localSpecularVisibility << ',' << r.localVisibilityDistance << ','
                           << r.localVisibilityBudget << ',' << r.localVisibilityOnly << ',' << headlight << ',' << headlightDistance
                           << ',' << di.localVisibilityMask << ',' << geometry << ',' << geometry+deferred+resolve+composite;
                if (compareLocalModes)
                    frames << ',' << r.localVisibilityMode << ',' << r.localVisibilityReuse << ',' << r.localLightRadius;
                if (compareBudget)
                    frames << ',' << r.localPenumbraAngle << ',' << r.localPenumbraRefine;
                frames << '\n';
            }
            const auto& submitted=RayQueryTestAccess::SubmittedGraph(renderer);
            g.frame=submitted.frame;
            g.passes=submitted.passes;
            g.profileContext=submitted.profileContext;
        }
        frames.flush();
        if (pan) {
            Require(state.camera.SetFreeTransform(camera.camera2world),"Cannot restore Leeds camera");
            for (int i=0;i<24;++i) tick();
        }
        const auto first=read(name);
        auto last=first;
        const int samples = night || cityComparison ? 10 : 3;
        RoadSamples stationary{roadRight}, sweep{roadRight}, settled{roadRight};
        double delta=0, mean=0;
        for (int i=0;i<samples;++i) {
            if (i) {
                tick();
                auto next=read(name+"-"+std::to_string(i));
                delta+=MeanDelta(last,next);
                if (trackRoad) stationary.add(next,last);
                last=std::move(next);
            }
            for (const auto c:last.rgb) mean+=c;
        }
        images << name << ',' << mean/(samples*double(last.rgb.size())) << ',' << delta/(samples-1)
               << ',' << MeanDelta(first,last) << ',';
        std::cout << id << " " << name << " lights=" << status.emitterCount << " bytes=" << status.restirBytes;
        if (paired) {
            if ((!reference || compareLocalModes) && !muted && lane.path==Path::Off && !rig && !rideAtNight) natural=first;
            if ((!reference || compareLocalModes) && rig) {
                const double signal = MeanDelta(natural,first);
                Require(signal > .01, "Extra local lights did not reach the test camera");
                std::cout << " rig_delta=" << signal;
            }
            if (reference) baseline=first;
            else images << MeanDelta(muted ? natural : baseline,first);
            std::cout << " points=" << points << " spots=" << spots << " unified=" << di.unifiedActive;
        } else {
            if (name=="off") baseline=first;
            if (integrated) original=first;
            if (name=="ddgi") std::cout << " original_mae=" << MeanDelta(original,first);
            if (name=="restir2") std::cout << " vs_off_mae=" << MeanDelta(baseline,first);
        }
        // Compare the same bearing on the outbound and return leg. All
        // solvers use the normal lit output and the same starting camera.
        if (pan) {
            std::vector<Capture> outbound;
            double repeat=0;
            for (int i=0;i<=24;++i) {
                moveCamera(i);
                tick();
                auto pose=read(name+"-pan-"+std::to_string(i));
                if (i<12) outbound.push_back(std::move(pose));
                else if (i>12) {
                    repeat+=MeanDelta(outbound[24-i],pose);
                    if (trackRoad) sweep.add(outbound[24-i],pose);
                }
            }
            Require(state.camera.SetFreeTransform(camera.camera2world),"Cannot restore Leeds camera");
            for (int i=0;i<16;++i) tick();
            const auto returned = read(name+"-settled");
            images << ',' << repeat/12. << ',' << MeanDelta(last,returned);
            if (trackRoad) settled.add(last,returned);
        } else images << ",,";
        RoadSamples highlights{roadRight};
        if (muted || (localComparison && !reference && trackRoad)) {
            highlights.add(muted ? natural : first,muted ? first : baseline);
            const double fraction=double(highlights.brighter)/highlights.count;
            images << ',' << highlights.mae() << ',' << highlights.delta() << ',' << fraction;
            std::cout << " road_gain_rgb8=" << highlights.delta() << " road_brighter_fraction=" << fraction;
        } else if (tested >= Enhanced) images << ",,,";
        if (trackRoad) {
            images << ',' << stationary.light/(3.*stationary.count) << ',' << stationary.mae() << ',' << stationary.p99();
            if (pan) images << ',' << sweep.mae() << ',' << settled.mae();
            else images << ",,";
            if (muted) {
                // Compare both normal captures against the same muted reference.
                RoadSamples prior{roadRight};
                prior.add(baseline,first);
                images << ',' << highlights.p99() << ',' << prior.delta() << ',' << prior.p99();
                Require(highlights.delta()>0 && highlights.brighter>0 && highlights.p99()>0,
                    "No visible stable GGX signal on the wet road");
            } else images << ",,,";
        } else if (tested >= Stable) images << ",,,,,,,,";
        images << '\n';
        std::cout << std::endl;
        if (localComparison && lane.method >= Visibility && (locals || indexed)) {
            r.localVisibilityOnly = true;
            for (int i=0;i<5;++i) tick();
            const auto mask = read(name+"-occlusion");
            if (!locals) {
                Require(!di.localVisibilityMask &&
                    std::count_if(mask.rgb.begin(), mask.rgb.end(), [](auto c){return c > 8;}) < 128,
                    "Static emitters leaked into the empty local visibility diagnostic");
            }
            if (rideAtNight) {
                // Soft penumbrae can contribute to both channels.
                int covered = 0, clear = 0;
                for (std::size_t j=0; j+2<mask.rgb.size(); j+=3) {
                    covered += mask.rgb[j] > 80 && mask.rgb[j+2] < 32;
                    clear += mask.rgb[j+1] > 80 && mask.rgb[j+2] < 32;
                }
                std::cout << "Midnight headlight covered=" << covered << " clear=" << clear << std::endl;
                Require(covered > 10 && clear > 128, "Empty bike headlight or missing blockers");
            }
            r.localVisibilityOnly = false;
        }
    }
    if (paired) {
        testPoint.destruct();
        testSpot.destruct();
        --points;
        --spots;
    }
    if (localComparison) {
        Require(frames.good() && images.good(),"Local visibility metrics failed");
        if (leeds && !night) state.camera = savedCamera;
        r=saved;
        std::cout << "PASS local visibility " << id << std::endl;
        return;
    }
    const bool locals = points + spots > 0;
    // Isolate DI and return to the same camera after a slow pan. A static
    // zero-intensity image also retains any compositor or game UI baseline.
    configure({"isolated",Path::Off});
    r.emitterOnly=true;
    r.emitterIntensity=0.f;
    for (int i=0;i<5;++i) tick();
    Require(!di.active && !di.restirBytes && di.emitterCount==indexed &&
        !HasPass(RayQueryTestAccess::SubmittedGraph(renderer),"Static emitters"), "Zero DI still tracing or lost its index");
    const auto dark=read("isolated-zero");
    r.emitterIntensity=1.f;
    for (int i=0;i<20;++i) tick();
    const auto isolated=read("isolated");
    const double signal=MeanDelta(dark,isolated);
    if (night) Require(signal>0., "No isolated DI signal at night");
    if (paired) {
        configure({"unified-isolated",Path::Off,tested});
        r.emitterOnly=true;
        for (int i=0;i<20;++i) tick();
        Require(di.unifiedActive==locals && di.emitterCount==indexed, "DI preview lost light set");
        read(tested==Stable ? "stable-isolated" : tested==Enhanced ? "enhanced-isolated" :
            tested==Adaptive ? "adaptive-isolated" : "unified-isolated");
        if (locals) {
            r.emitterIntensity=0.f;
            for (int i=0;i<20;++i) tick();
            Require(di.unifiedActive && di.restirActive, "Muting static emitters also muted local lights");
            read("locals-only");
        }
    } else if (night) {
        for (int i=0;i<=24;++i) {
            const float yaw=.005f*float(12-std::abs(12-i));
            Require(state.camera.SetFreeTransform(glm::rotate(camera.camera2world,yaw,glm::vec3(0,1,0))),"DI pan failed");
            tick();
            read("isolated-pan-"+std::to_string(i));
        }
        Require(state.camera.SetFreeTransform(camera.camera2world),"Cannot restore night camera");
        for (int i=0;i<16;++i) tick();
        read("isolated-settled");
    }
    configure({"restore",Path::Ddgi,V2,false});
    for (int i=0;i<4;++i) tick();
    Require(!di.active && !di.unifiedActive && !di.restirBytes && caps.ddgi.active && caps.ddgi.emitterCount==indexed &&
        !HasPass(RayQueryTestAccess::SubmittedGraph(renderer),"Static emitters"), "Failed to restore DDGI");
    Require(frames.good() && images.good(),"Independent emitter metrics failed");
    if (cityComparison && !night) state.camera = savedCamera;
    r=saved;
    std::cout << "PASS independent emitters " << id << " isolated_mae=" << signal << std::endl;
}
#else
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
              "updated,history,active,candidates,max_history,neighbors,radius,gain,sky_gain,probes,rays,exposure,min_candidates,adaptive,correction,recovery\n";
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
    // A reversed second round controls for drift. The fixed-budget V2
    // isolates the cost and error of reducing the number of proposals.
    constexpr const char* paths[] = {"legacy","restir","restir2-fixed","restir2"};
    for (int round=0;round<2;++round) for(int lane=0;lane<4;++lane) {
        const int path = round ? 3-lane : lane;
        const bool enabled = path != 0;
        const std::string name = paths[path];
        ConfigureRestirDi(r,enabled);
        r.ddgi.restirV2 = path >= 2;
        if (path == 2) r.ddgi.restirAdaptive = false;
        ++state.editor.ddgiResetSequence;
        const auto d = ResolveGiLighting(r).ddgi;
        for(int i=0;i<72;++i) {
            tick();
            if (!i) Require(!info.restirHistoryValid,"Stale DI history after reset");
        }
        check(enabled);
        Require(!info.restirActive || (info.restirHistoryValid &&
            info.restirBytes == 320ull*180*16*(path>=2 ? 7 : 6)), "Unexpected DI version or history buffer");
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
                    << ',' << d.raysPerProbe << ',' << r.bloomExposure << ',' << d.restirMinCandidates
                    << ',' << d.restirAdaptive << ',' << d.restirCorrection << ',' << d.restirRecovery << '\n';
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
                for (int i=1;i<=16;++i) {
                    tick();
                    if ((i & (i-1)) == 0) capture(name+"-settle-"+std::to_string(i));
                }
                // Time a separate, fully lit pan without screenshot readbacks.
                // Recovery spends more visibility rays than stationary reuse.
                r.giLighting.debugView = GiDebugView::Off;
                std::ofstream pan(output/(name+"-motion.csv"));
                pan << "sample,frame,frame_ms,gi_ms,emitters_ms\n";
                FrameGraphProfiling moving;
                for (int i=0;i<72+lag;++i) {
                    const float yaw = .005f * float(12-std::abs((i+1)%24-12));
                    Require(state.camera.SetFreeTransform(glm::rotate(camera.camera2world,yaw,glm::vec3(0,1,0))),
                        "Cannot replay night camera");
                    tick();
                    check(enabled);
                    auto& g = pending[i%lag].graph;
                    if (i >= 24+lag) {
                        const RtgiTimes gpu(g,moving,renderer,RtgiPath::Ddgi);
                        pan << i-24-lag << ',' << g.frame << ',' << *g.gpu.milliseconds << ','
                            << gpu.ddgi << ',' << gpu.emitters << '\n';
                    }
                    const auto& submitted = RayQueryTestAccess::SubmittedGraph(renderer);
                    g.frame = submitted.frame;
                    g.passes = submitted.passes;
                    g.profileContext = submitted.profileContext;
                }
                Require(pan.good() && state.camera.SetFreeTransform(camera.camera2world),"Night motion timing failed");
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
        auto reset = [&](const char* failure) {
            tick();
            Require(info.restirActive && !info.restirHistoryValid, failure);
            tick();
            Require(info.restirHistoryValid, "DI did not restart");
        };
        r.ddgi.restirCorrection = 0.f;
        reset("Old history after energy control");
        r.ddgi.restirRecovery = 0.f;
        reset("Old history after motion control");
        r.ddgi.restirCandidates = 2;
        r.ddgi.restirMinCandidates = 32;
        reset("Bad floor above candidate cap");
        r.ddgi.restirV2 = false;
        reset("Old history switching back to V1");
        ConfigureRestirDi(r,true);
        reset("Old history switching to V2");
        r.giLighting.intensity=0;
        tick();
        Require(!info.restirActive && !info.restirBytes &&
            !HasPass(RayQueryTestAccess::SubmittedGraph(renderer),"DDGI emitters"), "Disabled DI still running");
        ConfigureRestirDi(r,false);
        tick();
        check(false);
    }
    // Toggle the policy on the same loaded level, without a manual history
    // reset. Probe placement and the saved method must survive the toggle.
    if (!night) {
        ConfigureRestirDi(r,false);
        tick();
        const auto automatic = info.emitterCount;
        const auto large = info.largeScene;
        const auto probeCount = info.probeCount;
        auto policy = [&](DdgiEmitterPolicy value) {
            r.ddgi.emitterPolicy = value;
            tick();
            const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
            Require(info.active && info.largeScene == large && info.probeCount == probeCount &&
                HasPass(g,"DDGI composite") && HasPass(g,"DDGI emitters") == bool(info.emitterCount) &&
                !info.restirFallback, "Emitter switch changed DDGI placement or dispatch");
        };
        policy(DdgiEmitterPolicy::On);
        const auto indexed = info.emitterCount;
        Require(!info.restirActive && !info.restirBytes && automatic == (large ? indexed : 0u),
            "Legacy Auto/On emitter mismatch");
        if (id == "pbr-studio") Require(!large && indexed, "Cannot enable emitters on a small grid");
        if (id == "level2") Require(large && indexed > 10000, "Missing large-grid emitters");
        policy(DdgiEmitterPolicy::Off);
        Require(!info.emitterCount && !info.restirBytes, "Legacy still indexed disabled emitters");
        for (bool v2 : {false,true}) {
            r.ddgi.restirDi = true;
            r.ddgi.restirV2 = v2;
            policy(DdgiEmitterPolicy::On);
            Require(info.emitterCount == indexed && info.restirActive == bool(indexed) &&
                !info.restirHistoryValid, "ReSTIR failed to restart cleanly");
            tick();
            Require(info.restirHistoryValid == bool(indexed), "Invalid DI history after warm-up");
            policy(DdgiEmitterPolicy::Off);
            Require(!info.emitterCount && !info.restirActive && !info.restirBytes &&
                !info.restirHistoryValid && r.ddgi.restirDi && r.ddgi.restirV2 == v2,
                "Off kept DI resources active or erased the selected method");
        }
        policy(DdgiEmitterPolicy::Auto);
        Require(info.emitterCount == indexed && info.restirActive == bool(indexed),
            "Auto failed to restore ReSTIR sampling");
        ConfigureRestirDi(r,false);
        tick();
        Require(info.emitterCount == automatic && !info.restirBytes, "Legacy Auto was not restored");
        std::cout << "PASS emitter policy " << id << " large=" << large << " auto=" << automatic
                  << " on=" << indexed << " off=0" << std::endl;
    }
    Require(frames.good() && images.good(), "Writing DI metrics failed");
    r=saved;
    std::cout << "PASS four-way ReSTIR DI " << id << std::endl;
}

#endif

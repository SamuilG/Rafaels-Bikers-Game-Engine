// Single-bounce RTGI only. The eye and every diffuse hit are inside the
// closed chamber [-2,2]^3. An external lamp sits across the 4 cm partition
// in the next chamber. Its direction is behind the inward-facing partition
// normal, so that surface cannot redirect external light onto our receiver.
static void CheckRtgiLocalLights(RenderSystem& renderer, const fs::path& output, bool baseline) {
    fs::create_directories(output);
    auto& scene = RayQueryTestAccess::Scene(renderer);
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const glm::mat4 camera(1.f);
    ConfigureCharacterLighting(renderer);
    for (int i=0; i<8; ++i) SunTick(renderer,camera);
    AddCacheRooms(renderer,scene);
    ConfigureRtgiComparison(r,RtgiPath::Rtgi);
    r.rtgi.technique = RtgiTechnique::VarianceGuided;
    r.rtgi.ddgiCache = r.rtgi.sampleEmitters = false;
    r.giLighting.debugView = GiDebugView::Indirect;
    r.giLighting.skyIntensity = r.environment.intensity = 0.f;
    auto point = scene.create_light_entity("RTGI point",LightType::Point,{1,.4f,0},4.f,camera,10.f);
    auto spot = scene.create_light_entity("RTGI spot",LightType::Spot,{0,.4f,1},7.f,camera,10.f,
        {-1,0,0},30.f,55.f);
    enum Place { Off, Outside, Inside };
    bool casts = true;
    const auto set = [&](flecs::entity lamp, Place where, float power, float y) {
        const glm::vec3 pos(where == Inside ? .6f : 3.4f,y,.1f);
        const auto transform = glm::translate(camera,pos);
        lamp.set<LocalTransform>({transform}).set<WorldTransform>({transform});
        auto& light = lamp.get_mut<LightComponent>();
        light.intensity = where == Off ? 0.f : power;
        light.castsShadows = casts;
        lamp.modified<LightComponent>();
    };
    const auto tick = [&] {
        SunTick(renderer,camera);
        CheckRtgiPath(renderer,"local-lights",RtgiPath::Rtgi);
        const auto& rt = state.capabilities.rtgi;
        Require(!rt.cache.active && !rt.emitterRayBudget && rt.width==640 && rt.height==360,
            "Invalid RTGI local-light comparison path");
    };
    for (int i=0; i<8; ++i) tick();
    RayQueryTestAccess::EnableCapture(renderer);
    std::ofstream csv(output/"local-lights.csv");
    csv << "case,frames,luma_rgb8,mean_rgb8,r,g,b,frame_mae_rgb8,trace_ms,p95_trace_ms\n";
    const auto measure = [&](const std::string& name, Place a, Place b) {
        set(point,a,4.f,.25f);
        set(spot,b,7.f,-.25f);
        // Flush stale illumination before comparing steady-state occlusion.
        const float history = r.rtgi.historyWeight;
        r.rtgi.historyWeight = 0.f;
        for (int i=0; i<4; ++i) tick();
        r.rtgi.historyWeight = history;
        for (int i=0; i<48; ++i) tick();
        const auto [trace,p95] = MeasureLightingTrace(renderer,tick);
        const auto lights = scene.GetLightingData();
        for (auto lamp : {point,spot}) if (lamp.get<LightComponent>().intensity > 0.f)
            Require(((lights.localShadowMask & lights.LightMask(lamp.id())) != 0) == casts,
                "Unexpected authored local shadow switch");
        constexpr int frames = 12;
        Capture last;
        glm::dvec3 sum(0);
        double delta = 0.;
        for (int i=0; i<frames; ++i) {
            tick();
            auto image = RayQueryTestAccess::Read(renderer, i ? fs::path{} : output/(name+".png"));
            if (i) delta += MeanDelta(last,image);
            for (size_t p=0; p<image.rgb.size(); p+=3)
                sum += glm::dvec3(image.rgb[p],image.rgb[p+1],image.rgb[p+2]);
            last = std::move(image);
        }
        const auto rgb = sum/double(frames*1280*720);
        const double luma = glm::dot(rgb,glm::dvec3(.2126,.7152,.0722));
        csv << name << ',' << frames << ',' << luma << ',' << (rgb.r+rgb.g+rgb.b)/3.
            << ',' << rgb.r << ',' << rgb.g << ',' << rgb.b << ',' << delta/(frames-1)
            << ',' << trace << ',' << p95 << std::endl;
        std::cout << "RTGI " << name << " luma=" << luma << " MAE=" << delta/(frames-1) << std::endl;
        return rgb;
    };
    const auto dark = measure("dark",Off,Off);
    const auto wallPoint = measure("point-blocked",Outside,Off);
    const auto wallSpot = measure("spot-blocked",Off,Outside);
    const auto wallBoth = measure("both-blocked",Outside,Outside);
    // Each inside light also has geometry beyond the end of the visibility
    // segment. An infinite shadow ray would incorrectly black out both cases.
    const auto litPoint = measure("point-inside",Inside,Off);
    const auto litSpot = measure("spot-inside",Off,Inside);
    const auto mixed = measure("point-inside-spot-blocked",Inside,Outside);
    const auto both = measure("both-inside",Inside,Inside);
    casts = false;
    const auto bypass = measure("shadows-disabled",Outside,Outside);
    casts = true;
    // Exercise the over-budget case with an entirely blocked tail. No part
    // of an untested lamp should be added as if it had passed visibility.
    for (int i=0; i<4; ++i) {
        const auto name = "Outside "+std::to_string(i);
        auto extra = scene.create_light_entity(name.c_str(),LightType::Point,
            {.1f,1.f,.2f},3.f,camera,10.f);
        set(extra,Outside,3.f,float(i)*.35f-.5f);
    }
    const auto crowd = measure("six-blocked",Outside,Outside);
    const auto visible = measure("six-one-inside",Inside,Outside);
    r.rtgi.technique = RtgiTechnique::Classic;
    const auto classic = measure("classic-six-blocked",Outside,Outside);
    Require(csv.good(),"Could not save local-light measurements");
    Require(glm::length(dark)<2. && litPoint.r>10. && litSpot.b>10. && both.r>10. && both.b>10.,
        "RTGI local-light positive or dark control failed");
    if (!baseline) {
        Require(bypass.r>10. && bypass.b>10. && glm::length(crowd)<2. && glm::length(classic)<2. &&
            visible.r>.65*litPoint.r && visible.b<2., "RTGI shadow switch or multi-light visibility failed");
        Require(wallPoint.r < .05*litPoint.r && wallSpot.b < .05*litSpot.b &&
            wallBoth.r < .05*litPoint.r && wallBoth.b < .05*litSpot.b,
            "RTGI secondary hit received a light through the closed wall");
        Require(mixed.r > .7*litPoint.r && mixed.b < .05*litSpot.b,
            "RTGI mixed visibility lost the visible point or admitted the blocked spot");
    }
    std::cout << (baseline ? "Measured RTGI local-light baseline" : "PASS RTGI local-light shadows") << std::endl;
}

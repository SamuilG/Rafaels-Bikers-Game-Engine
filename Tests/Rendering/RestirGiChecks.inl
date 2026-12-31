// Fixed view inside the closed cache chart. Only indirect illumination from
// the movable lamp can reach this view; the adjacent room is 4 cm away.
static void CheckRestirGi(RenderSystem& renderer, const fs::path& output) {
    fs::create_directories(output);
    auto& scene = RayQueryTestAccess::Scene(renderer);
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto& rt = state.capabilities.rtgi;
    const glm::mat4 view(1.f);
    ConfigureCharacterLighting(renderer);
    for (int i=0; i<8; ++i) SunTick(renderer,view);
    AddCacheRooms(renderer,scene);
    auto lamp = scene.create_light_entity("ReSTIR GI point",LightType::Point,{1,1,1},4.f,view,10.f);
    const auto place = [&](float x, float power) {
        const auto pose = glm::translate(view,glm::vec3(x,.25f,.1f));
        lamp.set<LocalTransform>({pose}).set<WorldTransform>({pose});
        auto& light = lamp.get_mut<LightComponent>();
        light.castsShadows = true;
        light.intensity = power;
        lamp.modified<LightComponent>();
    };
    place(.6f,4.f);
    ConfigureRtgiComparison(r,RtgiPath::Rtgi);
    r.rtgi.technique = RtgiTechnique::VarianceGuided;
    r.rtgi.ddgiCache = r.rtgi.sampleEmitters = false;
    r.giLighting.debugView = GiDebugView::Indirect;
    r.giLighting.skyIntensity = r.environment.intensity = 0.f;
    const float history = r.rtgi.historyWeight;
    const auto tick = [&] {
        SunTick(renderer,view);
        CheckRtgiPath(renderer,"restir-gi",r.giEnabled ? RtgiPath::Rtgi : RtgiPath::Off);
    };
    const auto advance = [&](int frames) { for (int i=0; i<frames; ++i) tick(); };
    advance(8);
    RayQueryTestAccess::EnableCapture(renderer);
    std::ofstream csv(output/"restir-gi.csv");
    csv << "case,history_weight,reservoir_bytes,cache_bytes,frames,mean_rgb8,frame_mae_rgb8,trace_ms,p95_trace_ms\n";
    const auto sample = [&](const std::string& name, int warm, int frames, bool timing=false) {
        advance(warm);
        std::pair<double,double> trace{};
        if (timing) trace = MeasureLightingTrace(renderer,tick);
        double mean = 0, delta = 0;
        Capture last;
        for (int i=0; i<frames; ++i) {
            tick();
            Require(rt.cache.active == r.rtgi.ddgiCache && !rt.emitterRayBudget,
                "Unexpected GI cache or explicit emitter path");
            if (r.rtgi.historyWeight > 0.f)
                Require((rt.reservoirBytes > 0) == r.rtgi.Restir(), "Incorrect GI reservoir lifetime");
            auto image = RayQueryTestAccess::Read(renderer,i ? fs::path{} : output/(name+".png"));
            if (i) delta += MeanDelta(last,image);
            double sum = 0;
            for (const auto channel : image.rgb) sum += channel;
            mean += sum/image.rgb.size();
            last = std::move(image);
        }
        mean /= frames;
        csv << name << ',' << r.rtgi.historyWeight << ',' << rt.reservoirBytes << ',' << rt.cache.bytes
            << ',' << frames << ',' << mean << ',';
        if (frames > 1) csv << delta/(frames-1);
        csv << ',';
        if (timing) csv << trace.first;
        csv << ',';
        if (timing) csv << trace.second;
        csv << std::endl;
        return mean;
    };

    const double guided = sample("guided",40,8,true);
    r.rtgi.technique = RtgiTechnique::RestirGi;
    Require(r.rtgi.Guided() && r.rtgi.Restir(), "ReSTIR GI must retain guided filtering");
    const double lit = sample("restir",48,8,true);
    const auto bytes = rt.reservoirBytes;
    Require(bytes == uint64_t(rt.width)*rt.height*2*32, "Unexpected ReSTIR GI reservoir stride");
    Require(guided > 10. && lit > .7*guided && lit < 1.3*guided, "ReSTIR GI lost or amplified diffuse energy");

    // The largest temporal population is 4 new paths plus 3 old ones.
    // Exercise that packed count and the always-resample option together.
    const bool adaptive = r.rtgi.adaptive;
    r.rtgi.samples = RtgiSettings::kMaxSamples;
    r.rtgi.adaptive = false;
    const double full = sample("restir-4spp",24,4);
    Require(rt.reservoirBytes == bytes && full > .9*lit && full < 1.1*lit,
        "Packed ReSTIR GI history failed at maximum SPP");
    r.rtgi.samples = 1;
    r.rtgi.adaptive = adaptive;

    // No manual history reset. A zero history weight must suppress stale
    // light immediately, including paths stored before the light switch.
    r.rtgi.historyWeight = 0.f;
    place(.6f,0.f);
    const double off = sample("zero-history-off",0,1);
    place(.6f,4.f);
    const double on = sample("zero-history-on",0,4);
    place(3.4f,4.f);
    const double wall = sample("zero-history-wall",0,1);
    Require(off < 2. && on > 10. && wall < .05*on, "No-history GI retained a stale or occluded path");
    r.rtgi.historyWeight = history;
    const double blocked = sample("restir-wall",32,4);
    place(.6f,4.f);
    const double restored = sample("restir-relit",48,4);
    Require(blocked < .05*lit && restored > .7*lit, "ReSTIR GI failed wall occlusion or relighting");
    // Move the lamp without manually resetting either history.
    place(3.4f,4.f);
    const double tail = sample("restir-wall-after-light",4,4);
    Require(tail < 2., "ReSTIR GI retained light after moving it behind a wall");
    place(.6f,4.f);

    // Isolate the probe term to reject a silent fallback to single-bounce GI.
    r.rtgi.ddgiCache = r.rtgi.cacheOnly = true;
    ++state.editor.ddgiResetSequence;
    const double cold = sample("cache-cold",0,1);
    const double hot = sample("cache-warm",96,4);
    Require(rt.cache.valid && rt.cache.bytes && cold < 2. && hot > 5.,
        "ReSTIR GI cache failed its cold or warm control");
    r.rtgi.ddgiCache = r.rtgi.cacheOnly = false;
    r.rtgi.technique = RtgiTechnique::VarianceGuided;
    const double back = sample("guided-return",32,4);
    Require(!rt.cache.bytes && back > .7*guided, "Switching back retained the cache or lost guided GI");
    r.rtgi.technique = RtgiTechnique::Classic;
    Require(sample("classic",24,2) > 10., "Classic GI failed after reservoir release");
    r.rtgi.technique = RtgiTechnique::RestirGi;
    place(.6f,0.f);
    Require(sample("restir-restart",0,1) < 2., "Recreated GI reservoir retained a lit path");
    r.giEnabled = false;
    advance(RayQueryTestAccess::FlightCount(renderer)+1);
    Require(!rt.reservoirBytes && !rt.cache.bytes && !rt.secondBounceBytes && csv.good(),
        "GI cleanup or metrics write failed");
    std::cout << "PASS ReSTIR GI bytes=" << bytes << " guided=" << guided << " restir=" << lit
              << " wall=" << blocked << " cache=" << hot << std::endl;

    // Restart in the same closed room. Keep standalone DDGI and the old
    // RTGI cache switch off so only the hybrid path can request probes.
    using View = RtgiBounceView;
    struct Measurement { double mean; uint32_t peakRays; };
    const auto saved = r.rtgi;
    const int lag = RayQueryTestAccess::FlightCount(renderer);
    std::ofstream hybrid(output/"hybrid-gi-check.csv");
    hybrid << "case,view,spp,primary_history,second_history,budget_percent,ray_limit,peak_retired_rays,"
              "history_bytes,cache_bytes,mean_rgb8\n";
    r.giEnabled = true;
    r.rtgi.hybridBounce = true;
    r.rtgi.cacheStrength = 0.f;
    r.rtgi.adaptive = false;
    r.rtgi.secondBounceBudget = 0;
    place(.6f,4.f);
    const auto check = [&](const char* name, View mode, int warm) {
        r.rtgi.bounceView = mode;
        // Flush previous flight slots before attributing counts to this
        // budget. A zero cap may omit the counter readback altogether.
        advance(std::max(warm,lag));
        const uint64_t cells = uint64_t(rt.width)*rt.height;
        const uint64_t limit = cells*r.rtgi.secondBounceBudget/100;
        uint32_t peak = 0;
        for (int i=0; i<4; ++i) {
            tick();
            Require(rt.secondBounceRayBudget == limit && rt.secondBounceRays <= limit &&
                (!limit || rt.secondBounceCountValid), "Invalid hybrid secondary ray counter or budget");
            Require(rt.cache.active == (r.rtgi.cacheStrength > 0.f) &&
                rt.secondBounceBytes == cells*32 && rt.reservoirBytes == bytes,
                "Unexpected hybrid cache or path memory");
            peak = std::max(peak,rt.secondBounceRays);
        }
        const auto image = RayQueryTestAccess::Read(renderer,output/(std::string("hybrid-")+name+".png"));
        Require(!image.rgb.empty(), "Empty hybrid GI capture");
        double sum = 0;
        for (const auto channel : image.rgb) sum += channel;
        const double mean = sum/image.rgb.size();
        hybrid << name << ',' << unsigned(mode) << ',' << r.rtgi.samples << ',' << r.rtgi.historyWeight
               << ',' << r.rtgi.secondBounceHistory << ',' << r.rtgi.secondBounceBudget << ',' << limit
               << ',' << peak << ',' << rt.secondBounceBytes << ',' << rt.cache.bytes << ',' << mean << std::endl;
        return Measurement{mean,peak};
    };
    const auto first = check("first",View::First,12);
    const auto empty = check("zero",View::Second,4);
    Require(first.mean > .7*lit && empty.mean < 2. && !empty.peakRays,
        "Zero secondary budget leaked energy or suppressed the first bounce");

    // The secondary ceiling is per trace pixel, even with four primary rays.
    r.rtgi.samples = RtgiSettings::kMaxSamples;
    r.rtgi.secondBounceBudget = 25;
    const auto quarter = check("quarter",View::Budget,4);
    Require(quarter.peakRays && quarter.mean > 0., "Unused hybrid quarter budget or blank budget view");
    r.rtgi.samples = 1;
    r.rtgi.secondBounceBudget = 100;
    r.rtgi.secondBounceHistory = 0.f;
    const auto traced = check("traced",View::Traced,6);
    const auto shortHistory = check("no-history",View::History,6);
    r.rtgi.secondBounceHistory = saved.secondBounceHistory;
    r.rtgi.historyWeight = 0.f;
    const auto longHistory = check("history",View::History,20);
    r.rtgi.historyWeight = saved.historyWeight;
    Require(traced.peakRays > quarter.peakRays && traced.mean > 1. && longHistory.mean > shortHistory.mean,
        "Missing traced light, budget response or independent secondary history");
    const auto light = check("second",View::Second,12);
    place(.6f,0.f);
    const auto dark = check("off",View::Second,4);
    place(.6f,4.f);
    const auto relit = check("relit",View::Second,4);
    Require(light.mean > 1. && dark.mean < 2. && relit.mean > .5*light.mean,
        "Hybrid secondary lighting did not follow the lamp");

    r.rtgi.cacheStrength = saved.cacheStrength;
    r.rtgi.secondBounceBudget = 0;
    ++state.editor.ddgiResetSequence;
    const auto probes = check("cache",View::Cache,96);
    Require(rt.cache.valid && rt.cache.bytes && probes.mean > 1. && !probes.peakRays,
        "Hybrid cache did not contribute at zero secondary rays");
    r.rtgi.secondBounceBudget = 25;
    const auto confidence = check("confidence",View::Confidence,6);
    Require(confidence.mean > 1., "Warm cache has no confidence");
    // In a static, enclosed chart the continuation draws one of four
    // candidates. Changing the update budget must not scale its energy.
    r.rtgi.samples = RtgiSettings::kMaxSamples;
    const auto sparse = check("sparse-energy",View::Second,128);
    const auto rayTerm = check("sparse-traced",View::Traced,48);
    r.rtgi.secondBounceBudget = 100;
    const auto dense = check("dense-energy",View::Second,128);
    Require(sparse.peakRays && dense.peakRays > sparse.peakRays &&
        rayTerm.mean > 1. && dense.mean > 1. && std::abs(sparse.mean-dense.mean) < .1*dense.mean,
        "Hybrid budget changed stationary energy or dropped explicit transport");
    r.rtgi.samples = 1;
    r.rtgi.secondBounceBudget = 25;
    r.rtgi.secondBounceGain = 0.f;
    const auto muted = check("muted",View::Second,6);
    Require(!muted.peakRays && muted.mean < 2., "Muted secondary path traced rays or returned light");
    r.rtgi.secondBounceGain = saved.secondBounceGain;
    const auto mixed = check("combined",View::Combined,8);
    Require(mixed.mean > .7*lit && hybrid.good(), "Hybrid GI lost diffuse lighting or metrics");
    r.giEnabled = false;
    advance(lag+1);
    Require(!rt.reservoirBytes && !rt.cache.bytes && !rt.secondBounceBytes && !rt.secondBounceRayBudget,
        "Hybrid GI resources survived disabling GI");
    r.rtgi = saved;
    place(.6f,0.f);
    std::cout << "PASS hybrid GI quarter/full rays=" << quarter.peakRays << '/' << traced.peakRays
              << " second=" << light.mean << " dark=" << dark.mean << " cache=" << probes.mean << std::endl;
}

// Orthogonal to the direct emitter pass. Only reflection of real off-camera
// emissive triangles can illuminate this receiver in the emission diagnostic.
static void CheckRtgiTinyEmitters(RenderSystem& renderer, const fs::path& output, bool baseline) {
    auto& scene = RayQueryTestAccess::Scene(renderer);
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    ConfigureCharacterLighting(renderer);
    const glm::mat4 camera(1);
    for (int i=0; i<8; ++i) SunTick(renderer,camera);
    auto wall = PosePanel(renderer,scene,"tiny-receiver",false,false,true);
    PlacePanel(wall,{0,0,-1.5f},{8,6,1});
    // Six 10 cm squares, entirely behind the camera. Vary brightness without
    // varying chroma so a single channel measures the achromatic response.
    for (int i=0; i<6; ++i) {
        auto lamp = PosePanel(renderer,scene,"tiny-source-"+std::to_string(i),false,false,false);
        PlacePanel(lamp,{.7f*(i%3-1), i<3 ? -.32f : .32f, .25f},{.05f,.05f,1});
        TintPanel(lamp,glm::vec3(0),glm::vec3(i==1 ? 24.f : 6.f));
    }
    ConfigureRtgiComparison(r,RtgiPath::Rtgi);
    r.rtgi.technique = RtgiTechnique::VarianceGuided;
    r.rtgi.ddgiCache = r.rtgi.adaptive = r.rtgi.sunShadows = false;
    r.rtgi.historyWeight = 0.f;
    r.rtgi.radianceClamp = 24.f;
    r.giLighting.skyIntensity = r.environment.intensity = 0.f;
    r.toneMapping.acesEnabled = false;
    r.bloomExposure = .5f;
    const auto advance = [&](int n) {
        for (int i=0; i<n; ++i) {
            SunTick(renderer,camera);
            CheckRtgiPath(renderer,"tiny-emitters",RtgiPath::Rtgi);
        }
    };
    advance(16);
    RayQueryTestAccess::EnableCapture(renderer);
    // Invert only sRGB and exposure. Both temporal filters, tone mapping,
    // adaptive reuse, AO, bloom, IBL and reflections are disabled. Report
    // clipping explicitly instead of claiming an exact HDR measurement.
    std::array<double,256> linear{};
    for (int i=0; i<256; ++i) {
        const double x = i/255.;
        linear[i] = (x <= .04045 ? x/12.92 : std::pow((x+.055)/1.055,2.4))/r.bloomExposure;
    }
    std::ofstream csv(output/"tiny-emitters.csv");
    csv.precision(10);
    csv << "mode,spp,candidates,rate_quarters,frames,emitters,primary_budget,emitter_budget,"
           "primary_rays,emitter_rays,mean_linear,temporal_rms_linear,mean_rgb8,mae_rgb8,dark_fraction,clipped_fraction,"
           "trace_ms,p95_trace_ms\n";
    struct Lane { const char* name; int spp,candidates,rate; };
    double reference = 0, referenceNoise = 0;
    // cosine-2 and each full-rate guided lane have the same two-query ceiling.
    for (const Lane lane : {Lane{"cosine-1",1,0,0},Lane{"cosine-2",2,0,0},
             Lane{"guided-half",1,4,2},Lane{"guided-4",1,4,4},Lane{"guided-8",1,8,4}}) {
        const bool indexed = lane.candidates != 0;
        r.rtgi.samples = lane.spp;
        r.rtgi.sampleEmitters = indexed;
        r.rtgi.emitterCandidates = indexed ? lane.candidates : 4;
        r.rtgi.emitterRate = indexed ? lane.rate : 2;
        r.rtgi.debug = RtgiDebug::Sampling;
        renderer.ResetTemporalHistory();
        advance(12);
        const auto& rt = state.capabilities.rtgi;
        constexpr unsigned cells = 640*360;
        Require(rt.width==640 && rt.height==360 && !rt.emitterFallback &&
            rt.emitterCount==(indexed ? 6u : 0u) && rt.rayBudget==cells*lane.spp &&
            rt.emitterRayBudget==cells/4*lane.rate, "Tiny emitter table or ray budget mismatch");
        // A work view reports one flag per trace cell. Count four phases of
        // the actual dispatch separately from the nominal budget.
        double primary = 0, extra = 0;
        for (int i=0; i<4; ++i) {
            advance(1);
            const auto work = RayQueryTestAccess::Read(renderer,{});
            unsigned traced = 0, guided = 0;
            for (unsigned y=0; y<rt.height; ++y) for (unsigned x=0; x<rt.width; ++x) {
                const auto* rgb = &work.rgb[3*(2*y*1280+2*x)];
                if (rgb[1]>200) {
                    traced += lane.spp;
                    if (rgb[2]>200) ++guided;
                } else Require(rgb[2]<=200, "Tiny emitter test reused a disabled history");
            }
            Require(traced>0 && traced<=rt.rayBudget && guided<=rt.emitterRayBudget &&
                (guided>0)==indexed,"Missing or excess tiny emitter rays");
            primary += traced*.25;
            extra += guided*.25;
        }
        r.rtgi.debug = RtgiDebug::Emission;
        advance(12);
        const auto [trace,p95] = MeasureLightingTrace(renderer,[&] { advance(1); });
        constexpr int frames = 64, width = 640, height = 360, pixels = width*height;
        struct Stats { double sum{},sum2{}; int previous{}; };
        std::vector<Stats> data(pixels);
        double energy = 0, rgb8 = 0, delta = 0, dark = 0, clipped = 0;
        for (int frame=0; frame<frames; ++frame) {
            advance(1);
            const auto path = frame ? fs::path{} : output/(std::string(lane.name)+".png");
            const auto image = RayQueryTestAccess::Read(renderer,path);
            for (int y=0; y<height; ++y) for (int x=0; x<width; ++x) {
                const int value = image.rgb[3*((180+y)*1280+320+x)];
                auto& p = data[y*width+x];
                p.sum += linear[value];
                p.sum2 += linear[value]*linear[value];
                energy += linear[value];
                rgb8 += value;
                dark += value<=4;
                clipped += value==255;
                if (frame) delta += std::abs(value-p.previous);
                p.previous = value;
            }
        }
        double variance = 0;
        for (const auto& p : data) variance += std::max(0.,p.sum2-p.sum*p.sum/frames);
        constexpr double samples = pixels*frames;
        csv << lane.name << ',' << lane.spp << ',' << lane.candidates << ',' << lane.rate << ',' << frames
            << ',' << rt.emitterCount << ',' << rt.rayBudget << ',' << rt.emitterRayBudget << ',' << primary
            << ',' << extra << ',' << energy/samples << ',' << std::sqrt(variance/(samples-pixels))
            << ',' << rgb8/samples << ',' << delta/(samples-pixels) << ',' << dark/samples
            << ',' << clipped/samples << ',' << trace << ',' << p95 << std::endl;
        Require(csv.good() && energy>0 && delta>0 && clipped<samples*.01,
            "Tiny emitter signal absent, frozen, clipped or not saved");
        if (!indexed && lane.spp == 2) {
            reference = energy/samples;
            referenceNoise = std::sqrt(variance/(samples-pixels));
        }
        if (!baseline && indexed && lane.rate == 4) {
            // The 8-candidate lane covers all six fixtures. Reference the
            // equal-budget cosine lane to catch missing or duplicated energy.
            Require(std::abs(energy/samples-reference) < .08*reference &&
                std::sqrt(variance/(samples-pixels)) < referenceNoise*(lane.candidates==8 ? .5 : 1.),
                "Tiny emitter MIS lost energy or failed to reduce variance");
        }
    }
    std::cout << "PASS tiny emissive triangles, matched cosine and guided ray budgets" << std::endl;
}

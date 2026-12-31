// High-gain Sponza regression. Keep the authored volumetrics, bloom and
// reflections in the player view. Also measure GI without an external AA pass.
void CheckRtgiStability(RenderSystem& renderer, const fs::path& output) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    constexpr VkExtent2D size{688,408};
    const auto aa = r.superResolution;
    ConfigureComparison(renderer, size);
    r.superResolution = aa;
    r.giEnabled = true;
    r.ssgi.enabled = r.ddgi.enabled = false;
    r.eyeAdaptation.enabled = false;
    r.giLighting.mode = GiLightingMode::Unified;
    r.giLighting.intensity = r.giLighting.skyIntensity = 4.f;
    r.rtgi = {};
    r.rtgi.enabled = true;
    if (guidedRtgi) r.rtgi.technique = RtgiTechnique::VarianceGuided;
    auto pose = [](int view, float delta = 0.f) {
        const auto eye = view ? glm::vec3(-12.7f,3.9f,2.4f) : glm::vec3(-15.1f,3.8f,-.2f);
        auto direction = view ? glm::vec3(1,.41f,.76f) : glm::vec3(1,.13f,-.02f);
        direction.z += delta;
        return glm::inverse(glm::lookAt(eye, eye+direction, glm::vec3(0,1,0)));
    };
    for (int i=0; i<24; ++i) SunTick(renderer,pose(0));
    RayQueryTestAccess::EnableCapture(renderer);
    fs::create_directories(output);
    std::ofstream stats(output/"frames.csv"), stability(output/"stability.csv");
    stability << "lane,view,static_frames,mean_rgb8,static_delta_rgb8,pan_pairs,pan_delta_rgb8\n";
    stats << "lane,view,frame,frame_ms,rtgi_ms,temporal_ms,spatial_ms,trace_ms,dlss,rays\n";
    const auto& graph = renderer.GetFrameGraph();
    auto record = [&](const std::string& lane, int view, int count) {
        for (int i=0; i<64; ++i) SunTick(renderer,pose(view));
        const auto& c = state.capabilities;
        Require(c.rtgi.active && c.rtgi.rayBudget == uint64_t(size.width)*size.height/4,
            "Unexpected RTGI sample budget");
        for (int i=0; i<40; ++i) {
            SunTick(renderer,pose(view));
            if (graph.timingState != FrameGraph::TimingState::Ready) continue;
            double total=0, temporal=0, spatial=0, trace=0;
            for (const auto& pass : graph.passes) {
                if (pass.category != "RTGI") continue;
                auto t = pass.gpu.milliseconds.value_or(0);
                total += t;
                if (pass.name=="RTGI trace") trace+=t;
                else if (pass.name=="RTGI temporal resolve") temporal+=t;
                else if (pass.name=="RTGI spatial filter" || pass.name=="RTGI horizontal filter") spatial+=t;
            }
            stats << lane << ',' << view << ',' << graph.frame << ',' << graph.gpu.milliseconds.value_or(0) << ','
                  << total << ',' << temporal << ',' << spatial << ',' << trace << ',' << c.dlssActive
                  << ',' << c.rtgi.rayBudget << '\n';
        }
        const auto name = lane + "-" + std::to_string(view);
        const auto folder = output/name;
        fs::create_directories(folder);
        double change = 0, panChange = 0, mean = 0;
        Capture last;
        for (int i = 0; i < count; ++i) {
            SunTick(renderer, pose(view));
            auto frame = RayQueryTestAccess::Read(renderer, folder/(std::to_string(i)+".png"), size);
            for (auto channel : frame.rgb) mean += channel;
            if (i) change += MeanDelta(frame, last);
            last = std::move(frame);
        }
        mean /= count * double(last.rgb.size());
        Require(mean > 0 && mean < 255, "Empty or clipped RTGI capture");
        change /= count - 1;
        // Pan, then return to exactly the same poses. Matched frames avoid
        // measuring optical flow as lighting noise.
        constexpr int steps = 16;
        const bool pan = lane == "indirect" || lane == "lit";
        if (pan) {
            std::array<Capture, steps> outward;
            for (int i = 0; i < 2 * steps; ++i) {
                const int position = i < steps ? i : 2 * steps - 1 - i;
                SunTick(renderer, pose(view, .009f * float(position)));
                auto frame = RayQueryTestAccess::Read(renderer, folder/("pan-"+std::to_string(i)+".png"), size);
                if (i < steps) outward[position] = std::move(frame);
                else panChange += MeanDelta(frame, outward[position]);
            }
            panChange /= steps;
        }
        stability << lane << ',' << view << ',' << count << ',' << mean << ',' << change << ','
                  << (pan ? steps : 0) << ',' << panChange << '\n';
        std::cout << name << " DLAA=" << c.dlssActive << " MAE=" << change << " pan=" << panChange << std::endl;
    };
    for(int view=0;view<2;++view) record("lit",view,16);
    const auto fog = r.volumetricLighting.enabled;
    r.volumetricLighting.enabled=false;
    record("no-fog",0,8);
    r.volumetricLighting.enabled=fog;
    r.ssrEnabled=false;
    record("no-ssr",0,8);
    r.superResolution=SuperResolution::Off;
    r.volumetricLighting.enabled=false;
    r.bloomEnabled=false;
    r.ssaoEnabled=false;
    for(int i=0; i<12; ++i) SunTick(renderer,pose(0));
    RayQueryTestAccess::EnableCapture(renderer);
    r.giLighting.debugView=GiDebugView::Indirect;
    for(int view=0;view<2;++view) record("indirect",view,24);
    r.giLighting.debugView=GiDebugView::Visibility;
    record("visibility",0,16);
    r.giLighting.debugView=GiDebugView::Indirect;
    r.giLighting.skyIntensity=0;
    record("bounce",0,16);
    Require(stats.good() && stability.good(), "Writing RTGI stability data failed");
    // At this angle a one-pixel step along the second-floor gallery wall
    // exceeds the old depth limit. Count holes only on lit reference pixels.
    r.giLighting.skyIntensity = 4.f;
    r.rtgi.technique = RtgiTechnique::RestirGi;
    r.rtgi.samples = 4;
    r.rtgi.ddgiCache = true;
    r.rtgi.cacheStrength = 1.f;
    const glm::vec3 eye(-12.f,16.f,-17.10f);
    const auto wall = glm::inverse(glm::lookAt(eye,eye+glm::vec3(1,0,-.0694f),glm::vec3(0,1,0)));
    const CameraSettings lens{.mode=CameraMode::Free, .automaticFov=false, .fov=75.f};
    Require(state.camera.ApplySettings(lens,wall,PlayerState{}), "Missing RTGI gallery camera");
    auto captureWall = [&](const char* label, bool half, bool geometry) {
        r.rtgi.halfResolution = half;
        r.rtgi.geometryUpsampling = geometry;
        ++state.editor.ddgiResetSequence;
        renderer.ResetTemporalHistory();
        for (int i=0; i<40; ++i) SunTick(renderer,wall);
        CheckRtgiPath(renderer, "gallery", RtgiPath::Rtgi, false, size);
        return RayQueryTestAccess::Read(renderer,output/label,size);
    };
    const auto legacy = captureWall("wall-legacy.png",true,false);
    const auto plane = captureWall("wall-geometry.png",true,true);
    const auto native = captureWall("wall-native.png",false,true);
    unsigned lit=0, oldHoles=0, holes=0;
    for (int y=-36; y<36; ++y) for (int x=-4; x<4; ++x) {
        const size_t i = 3 * ((size.height/2 + y) * size.width + size.width/2 + x);
        const auto luma = [i](const Capture& c) {
            return .2126f*c.rgb[i]+.7152f*c.rgb[i+1]+.0722f*c.rgb[i+2];
        };
        if (luma(native) < 6.f) continue;
        ++lit;
        oldHoles += luma(legacy) < 3.f;
        holes += luma(plane) < 3.f;
    }
    std::cout << "RTGI gallery lit=" << lit << " legacy holes=" << oldHoles << " plane holes=" << holes << std::endl;
    Require(lit >= 200 && holes*10 < lit && holes*2 <= oldHoles, "RTGI grazing wall reconstruction regressed");
}

// Fixed level 2 gameplay pose. Measure display-referred Rec.709 luma in RGB8 units.
void CheckRtgiNight(RenderSystem& renderer, const fs::path& output, const glm::mat4& camera) {
    constexpr int width = 800, height = 512, frames = 96;
    static_assert(width % 32 == 0 && height % 32 == 0);
    constexpr int blocks16 = width/16 * (height/16), blocks32 = blocks16/4;
    struct Moments {
        double mean{}, m2{};
        void Add(double value, int n) {
            const double delta = value - mean;
            mean += delta / n;
            m2 += delta * (value - mean);
        }
        double Sigma() const { return std::sqrt(m2 / frames); }
    };
    const auto percentile = [](const std::vector<double>& sorted, size_t p) {
        return sorted[(sorted.size()*p - 1)/100]; // nearest rank
    };
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto saved = r;
    // Do not inherit the follow camera's speed-dependent lens from the live game.
    const CameraSettings lens{.mode = CameraMode::Free, .automaticFov = false, .fov = 75.f};
    Require(state.camera.ApplySettings(lens, camera, PlayerState{}), "Cannot fix night test camera");
    ConfigureRtgiComparison(r, RtgiPath::Rtgi);
    auto& sky = r.environment.atmosphere;
    sky.enabled = sky.useTimeOfDay = true;
    sky.animateTime = false;
    sky.timeHours = 0.f;
    r.giLighting.intensity = r.giLighting.skyIntensity = 4.f;
    r.rtgi.halfResolution = r.rtgi.sunShadows = true;
    r.rtgi.samples = 1;
    r.superResolution = SuperResolution::DlssQuality;
    fs::create_directories(output);
    std::ofstream csv(output / "rtgi-night.csv");
    csv.precision(10);
    csv << "mode,view,frames,dlss,scene_width,scene_height,rtgi_width,rtgi_height,ray_budget,"
           "mean_rgb8,frame_sigma,block16_sigma_p95,block16_sigma_p99,block32_delta_peak,block32_delta_p99\n";
    Require(csv.good(), "Cannot open RTGI night results");
    const auto& caps = state.capabilities;
    for (bool guided : {false, true}) for (bool indirect : {false, true}) {
        const std::string mode = guided ? "VarianceGuided" : "Classic", view = indirect ? "indirect" : "lit";
        const auto name = mode + "-" + view;
        r.rtgi.technique = guided ? RtgiTechnique::VarianceGuided : RtgiTechnique::Classic;
        r.giLighting.debugView = indirect ? GiDebugView::Indirect : GiDebugView::Off;
        renderer.ResetTemporalHistory();
        for (int i = 0; i < frames; ++i) SkinTick(renderer, camera);
        const auto fixed = renderer.GetGameCameraState();
        const bool dlss = caps.dlssActive;
        const auto& textures = RayQueryTestAccess::SubmittedGraph(renderer).textures;
        const auto color = std::find_if(textures.begin(), textures.end(), [](const auto& t) {
            return t.name == "Scene color";
        });
        Require(color != textures.end(), "Missing RTGI night scene color");
        const VkExtent2D scene{color->desc.width, color->desc.height};
        Require(dlss ? scene.width < width && scene.height < height : scene.width == width && scene.height == height,
            "Unexpected RTGI night input resolution");
        Moments full;
        std::array<Moments, blocks16> blocks{};
        std::array<double, blocks32> previous{};
        std::vector<double> deltas, sigmas;
        deltas.reserve((frames-1)*blocks32);
        for (int n = 1; n <= frames; ++n) {
            SkinTick(renderer, camera);
            const auto& g = RayQueryTestAccess::SubmittedGraph(renderer);
            const auto& pose = renderer.GetGameCameraState();
            Require(pose.camera2world == fixed.camera2world && pose.cameraFov == lens.fov &&
                !r.eyeAdaptation.enabled && r.bloomExposure == saved.bloomExposure &&
                caps.skybox.dynamicSky && caps.skybox.solarTime == 0.f,
                "Camera, exposure or sky changed during the RTGI night test");
            Require(renderer.HasPresentedFrame() && g.warnings.empty() && caps.dlssActive == dlss &&
                HasPass(g, "DLSS Super Resolution") == dlss && r.rtgi.Guided() == guided,
                "Invalid RTGI night frame or changed rendering path");
            CheckRtgiPath(renderer, name, RtgiPath::Rtgi, false, scene);
            fs::path png;
            if (n == 1 || n == frames) png = output / (name + (n == 1 ? "-first.png" : "-last.png"));
            const auto image = RayQueryTestAccess::Read(renderer, png, {width, height});
            Require(image.rgb.size() == width*height*3, "Incomplete RTGI night capture");
            std::array<double, blocks16> tiles{};
            std::array<double, blocks32> current{};
            for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
                const auto* p = &image.rgb[3*(y*width+x)];
                tiles[(y/16)*(width/16)+x/16] += .2126*p[0] + .7152*p[1] + .0722*p[2];
            }
            double sum = 0;
            for (int i = 0; i < blocks16; ++i) {
                const double mean = tiles[i]/256;
                blocks[i].Add(mean, n);
                sum += mean;
                const int x = i % (width/16), y = i / (width/16);
                current[(y/2)*(width/32)+x/2] += mean/4;
            }
            Require(sum > 0, "Black RTGI night capture");
            full.Add(sum/blocks16, n);
            if (n > 1) for (int i = 0; i < blocks32; ++i) deltas.push_back(std::abs(current[i]-previous[i]));
            previous = current;
        }
        for (const auto& block : blocks) sigmas.push_back(block.Sigma());
        std::sort(sigmas.begin(), sigmas.end());
        std::sort(deltas.begin(), deltas.end());
        const auto& rt = caps.rtgi;
        const double sigma95 = percentile(sigmas, 95), delta99 = percentile(deltas, 99);
        csv << mode << ',' << view << ',' << frames << ',' << dlss << ',' << scene.width << ',' << scene.height
            << ',' << rt.width << ',' << rt.height << ',' << rt.rayBudget << ',' << full.mean << ',' << full.Sigma()
            << ',' << sigma95 << ',' << percentile(sigmas, 99) << ',' << deltas.back() << ',' << delta99 << std::endl;
        Require(csv.good(), "Writing RTGI night results failed");
        // Measure the isolated GI signal. Reflections and post effects have their own
        // noise in the lit view. A black or severely dimmed result cannot pass.
        if (indirect) {
            Require(full.mean > 2.0, "Unexpectedly dark RTGI night indirect light");
            Require(sigma95 < 2.25 && delta99 < 1.0, "RTGI night tile flicker regression");
        }
    }
    r = saved;
}

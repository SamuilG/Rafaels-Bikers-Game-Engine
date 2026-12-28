// Real Level 1 surfaces, frozen at a gameplay frame. Work in world space
// so a change in the follow camera's lens cannot move the comparison patches.
void CheckDdgiCorners(RenderSystem& renderer, const fs::path& output) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    auto& gi = r.ddgi;
    const auto& status = state.capabilities.ddgi;
    r.giEnabled = gi.enabled = true;
    gi.skyMode = DdgiSkyMode::Ddgi;
    gi.viewBias = 0.f;
    auto capture = [&](glm::vec3 eye, glm::vec3 target, const char* name, int frames) {
        const auto camera = glm::inverse(glm::lookAt(eye, target, glm::vec3(0, 1, 0)));
        for (int i = 0; i < frames; ++i) SkinTick(renderer, camera);
        Require(status.active && status.largeScene && status.nearCount && status.nearValid == status.nearCount,
            "Missing Level 1 DDGI near grid");
        return RayQueryTestAccess::Read(renderer, output / name);
    };
    auto mean = [](const Capture& image, int x, int y) {
        Require(x >= 0 && x < 1280 && y >= 0 && y < 720, "DDGI comparison point left the viewport");
        const auto* p = &image.rgb[3 * (1280 * y + x)];
        return (p[0] + p[1] + p[2]) / 3.0;
    };

    // The same flat wall used to get a row of dark lobes at the floor
    // joint, roughly one per near cell. Retain ordinary contact shading.
    const glm::vec3 eye(151, 4, 152), wall(158.044f, .84f, 152);
    auto wallDelta = [&](const Capture& image) {
        const auto& lens = renderer.GetGameCameraState();
        const auto view = glm::inverse(lens.camera2world);
        const float focal = 360.f / std::tan(glm::radians(lens.cameraFov * .5f));
        auto sample = [&](float y, float z) {
            const auto p = view * glm::vec4(wall.x, y, z, 1.f);
            return mean(image, int(640 - focal * p.x / p.z), int(360 + focal * p.y / p.z));
        };
        double delta = 0, signal = 0;
        for (int i = 0; i < 150; ++i) {
            const float z = 147.f + 10.f * i / 149;
            const auto upper = sample(2.30f, z);
            signal += upper;
            delta += std::abs(upper - sample(1.30f, z));
        }
        Require(signal / 150 > 25, "DDGI wall reference is black");
        return delta / 150;
    };
    const double lit = wallDelta(capture(eye, wall, "wall-lit.png", 166));
    r.ssrEnabled = r.ssaoEnabled = r.volumetricLighting.enabled = false;
    r.eyeAdaptation.enabled = r.bloomEnabled = r.environment.sun.lensFlareEnabled = false;
    gi.indirectOnly = true;
    const double indirect = wallDelta(capture(eye, wall, "wall-indirect.png", 4));
    Require(lit < 22 && indirect < 8, "DDGI darkened the wall above the floor joint");

    // Amplify sky alone so exposure, SSR and the legacy IBL fraction cannot
    // hide a view-dependent Fresnel term in the probe contribution.
    gi.indirectOnly = false;
    gi.skyOnly = true;
    gi.skyContribution = gi.skyIntensity = r.environment.diffuseIntensity = 1.f;
    auto skyPatch = [&](glm::vec3 origin, const char* name) {
        auto image = capture(origin, {wall.x, 3.5f, 143}, name, 96);
        double value = 0;
        for (int y = 357; y < 363; ++y)
            for (int x = 637; x < 643; ++x) value += mean(image, x, y);
        return value / 36;
    };
    const double front = skyPatch({150, 4, 143}, "sky-front.png");
    const double grazing = skyPatch({157.5f, 4, 152}, "sky-grazing.png");
    Require(front > 25 && std::abs(front - grazing) < 5, "DDGI sky changed with view direction");

    // Orbit the real, stationary gameplay target far enough to scroll the
    // old eye-centered volume. The initial jump back to the rider is valid.
    gi.skyOnly = false;
    state.camera.ResetFollow();
    for (int i = 0; i <= 32; ++i) {
        glfwPollEvents();
        renderer.BeginGameFrame();
        state.camera.SetOrbit(i * .08f, .15f, 6.f + i, true);
        Require(state.camera.RefreshFollowPreview(state.player.State()), "No DDGI follow camera");
        renderer.Update(0.f);
        Require(status.active && (i == 0 || !status.scrolled), "A stationary rider's orbit scrolled the grid");
    }
    std::cout << "PASS Level 1 DDGI wall delta lit=" << lit << " indirect=" << indirect
        << " sky delta=" << std::abs(front - grazing) << " orbit stable" << std::endl;
}

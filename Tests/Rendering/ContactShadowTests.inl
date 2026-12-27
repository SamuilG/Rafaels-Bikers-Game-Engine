// Phase 8 uses the same production renderer, readback and native gameplay
// driver as the reflection regressions. All edits are confined to memory.
constexpr auto kContactTrace = "RT contact shadows (sun)";

void SunTick(RenderSystem& renderer, const glm::mat4& camera, bool updateScene = true, bool expectFallback = false) {
    glfwPollEvents();
    renderer.BeginGameFrame();
    if (updateScene) RayQueryTestAccess::Scene(renderer).Update(0.f);
    auto& state = RayQueryTestAccess::State(renderer);
    state.camera.RequestFree();
    Require(state.camera.SetFreeTransform(camera), "Invalid contact test camera");
    renderer.Update(0.f);
    const auto& warning = state.capabilities.contactShadows.message;
    if (!expectFallback && !warning.empty()) throw std::runtime_error(warning);
    for (const auto& w : renderer.GetFrameGraph().warnings) std::cerr << w << std::endl;
    Require(renderer.GetFrameGraph().warnings.empty(), "Contact frame graph warning");
}

void CheckSunPass(RenderSystem& renderer, bool active) {
    const auto& graph = renderer.GetFrameGraph();
    const auto& state = RayQueryTestAccess::State(renderer);
    const auto& status = state.capabilities.contactShadows;
    Require(status.active == active && HasPass(graph,kContactTrace) == active &&
        HasPass(graph,"Contact shadow mask") == (active && state.render.contactShadows.showMask),
        "Unexpected contact shadow pass or mask");
    if (active)
        Require(state.capabilities.rayQuery.active && status.width && status.height &&
            HasPass(graph,"Deferred lighting (PBR / shadows / IBL)"), "Missing deferred lighting or TLAS");
}

struct SunPassTimes {
    double contact{}, lighting{};
    explicit SunPassTimes(const FrameGraph& graph) {
        for (const auto& pass : graph.passes) {
            if (pass.name == kContactTrace) contact += pass.gpu.milliseconds.value_or(0);
            if (pass.name == "Deferred lighting (PBR / shadows / IBL)") lighting += pass.gpu.milliseconds.value_or(0);
        }
    }
};

struct SunTiming {
    const FrameGraph& graph;
    const RenderCapabilities& caps;
    std::ofstream csv;
    SunTiming(RenderSystem& renderer, const fs::path& file)
        : graph(renderer.GetFrameGraph()), caps(RayQueryTestAccess::State(renderer).capabilities), csv(file) {
        csv << "mode,round,sample,frame,contact_ms,lighting_ms,build_ms,skin_ms,reflection_ms,inclusive_ms,frame_ms,"
               "dynamic_blas_ms,tlas_ms,dynamic_bytes,mask_bytes\n";
    }
    void Measure(const char* label, int round, int count, auto&& step) {
        for (int i=0; i<24; ++i) step();
        auto previous = graph.frame;
        std::vector<double> combined;
        for (int n=0; n<2*count && int(combined.size())<count; ++n) {
            step();
            if (previous == graph.frame || graph.timingState != FrameGraph::TimingState::Ready) continue;
            previous = graph.frame;
            const ReflectionTimings rt(graph);
            const auto [contact,lighting] = SunPassTimes(graph);
            const auto& status = caps.contactShadows;
            Require((contact > 0) == status.active && lighting > 0 && !rt.rigidBlas,
                "Unexpected GPU passes or rigid rebuild in contact timing");
            const auto total = contact + lighting + rt.builds + rt.skinning;
            csv << label << ',' << round << ',' << combined.size() << ',' << graph.frame << ',' << contact << ','
                << lighting << ',' << rt.builds << ',' << rt.skinning << ',' << rt.Total() << ',' << total << ','
                << graph.gpu.milliseconds.value_or(0) << ',' << rt.skinBlas << ',' << rt.tlas << ','
                << caps.rayQuery.skinnedBytes << ',' << status.width * status.height << '\n';
            combined.push_back(total);
        }
        csv.flush();
        Require(int(combined.size()) == count && csv.good(), "Incomplete contact GPU timestamps");
        std::sort(combined.begin(),combined.end());
        std::cout << label << " n=" << count << " round=" << round << " lighting+contacts+AS median="
            << (combined[(count-1)/2] + combined[count/2])*.5 << " p95=" << combined[(count*95-1)/100] << std::endl;
    }
};

// Check pixel scaling on the two most expensive scenes without changing
// their actual camera, actor motion or lighting. No screenshot in this loop.
void CheckSunScale(RenderSystem& renderer, const fs::path& output, const std::string& id, auto&& advance) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& c = state.render.contactShadows;
    auto* window = renderer.GetGLFWWindow();
    SunTiming samples(renderer,output/(id+"-1080p.csv"));
    glfwSetWindowSize(window,1920,1080);
    const char* names[]{"csm","half","full"};
    for (int mode=0;mode<3;++mode) {
        c = {};
        if (mode) c.mode = DirectionalShadowMode::Hybrid;
        c.halfResolution = mode != 2;
        size_t frame = 0;
        samples.Measure(names[mode],0,240,[&] { advance(frame++); });
        CheckSunPass(renderer,mode != 0);
        const auto& status = state.capabilities.contactShadows;
        if (mode) Require(status.width == (mode == 1 ? 960u : 1920u) &&
            status.height == (mode == 1 ? 540u : 1080u), "Incorrect 1080p contact resolution");
    }
    glfwSetWindowSize(window,1280,720);
    for (int i=0;i<16;++i) advance(i);
    std::cout << "PASS 1080p " << id << " and restore" << std::endl;
}

void CheckContactScene(RenderSystem& renderer, const fs::path& output, const std::string& id, glm::mat4 camera) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& render = state.render;
    auto& settings = render.contactShadows;
    settings = {};
    auto step = [&] { SunTick(renderer,camera); };
    auto warm = [&](int n) { for (int i=0; i<n; ++i) step(); };
    auto image = [&](const std::string& mode, int n=12) {
        warm(n);
        return RayQueryTestAccess::Read(renderer,output / (id+"-"+mode+".png"));
    };
    std::cout << "View " << id << " shadows=" << render.shadowMapResolution
        << " reflections=" << render.ssrEnabled << " DDGI=" << UsesDdgi(render) << std::endl;
    warm(80);
    RayQueryTestAccess::EnableCapture(renderer);
    if (id == "color-room") {
        settings.mode = DirectionalShadowMode::Hybrid;
        image("night",24);
        CheckSunPass(renderer,false);
        std::cout << "PASS Color Room midnight bypass" << std::endl;
        settings.mode = DirectionalShadowMode::Cascades;
        render.environment.atmosphere.timeHours = 12.f;
        warm(84);
    }
    SunTiming samples(renderer,output/(id+"-timings.csv"));
    auto csm = image("csm",36);
    CheckSunPass(renderer,false);
    for (bool half : {true,false}) {
        const std::string name = half ? "half" : "full";
        settings.mode = DirectionalShadowMode::Hybrid;
        settings.halfResolution = half;
        auto shaded = image(name,36);
        CheckSunPass(renderer,true);
        settings.showMask = true;
        auto mask = image(name+"-mask",5);
        CheckSunPass(renderer,true);
        auto repeat = image(name+"-repeat",4);
        size_t blocked = 0;
        for (size_t i=0; i<mask.rgb.size(); i+=3) blocked += mask.rgb[i] > 32;
        const auto& status = state.capabilities.contactShadows;
        std::cout << id << " " << name << " pixels=" << blocked << " delta=" << MeanDelta(csm,shaded)
            << " repeat=" << MeanDelta(mask,repeat) << " size=" << status.width << 'x' << status.height << std::endl;
        Require(status.width == (half ? 640u : 1280u) && status.height == (half ? 360u : 720u),
            "Invalid contact resolution");
        Require(blocked > 100 && MeanDelta(mask,repeat) < .05, "Empty or unstable stationary contact mask");
        settings.showMask = false;
    }
    const char* names[]{"csm","half","full"};
    for (int round=0;round<3;++round) for (int i=0;i<3;++i) {
        const int mode = (round+i)%3;
        settings = {};
        if (mode) settings.mode = DirectionalShadowMode::Hybrid;
        settings.halfResolution = mode != 2;
        samples.Measure(names[mode],round,160,step);
        CheckSunPass(renderer,mode != 0);
    }
    settings.mode = DirectionalShadowMode::Hybrid;
    settings.halfResolution = true;
    render.taaEnabled = true;
    image("taa",24);
    CheckSunPass(renderer,true);
    render.taaEnabled = false;
    if (id == "main") {
        for (auto mode : {SuperResolution::Dlaa, SuperResolution::DlssQuality}) {
            render.superResolution = mode;
            warm(14);
            if (!state.capabilities.dlssActive) continue;
            RayQueryTestAccess::EnableCapture(renderer);
            image(mode == SuperResolution::Dlaa ? "dlaa" : "dlss",16);
            CheckSunPass(renderer,true);
            std::cout << "PASS " << state.capabilities.dlssStatus << " with sun contact shadows" << std::endl;
        }
        render.superResolution = SuperResolution::Off;
        warm(16);
        CheckSunScale(renderer,output,id,[&](size_t) { step(); });
    }
    // Native camera and all scene effects were tested above. Isolate direct
    // lighting on a close-up of existing geometry for a repeatable comparison.
    RayQueryTestAccess::EnableCapture(renderer);
    render.giEnabled = render.bloomEnabled = render.volumetricLighting.enabled = render.eyeAdaptation.enabled = false;
    auto look = [&](glm::vec3 eye, glm::vec3 aim) {
        camera = glm::inverse(glm::lookAt(eye,aim,glm::vec3(0,1,0)));
    };
    if (id == "main") {
        look({4.57f,.76f,1.81f},{3.12f,.42f,2.34f});
        render.environment.diffuseIntensity = .42f;
        render.bloomExposure = 1.f;
    }
    if (id == "pbr-studio") look({-.91f,4.83f,-6.62f},{-2.5f,4.28f,-8.83f});
    if (id == "color-room") {
        look({3.73f,.98f,-7.62f},{4.76f,.50f,-8.57f});
        render.bloomExposure = 1.f;
        render.ssaoEnabled = false;
    }
    settings = {};
    warm(48);
    auto close = image("close-csm",24);
    settings.mode = DirectionalShadowMode::Hybrid;
    auto detail = image("close-half",24);
    settings.showMask = true;
    image("close-mask",4);
    settings.halfResolution = false;
    image("close-full-mask",4);
    settings.showMask = false;
    auto detailFull = image("close-full",24);
    std::cout << id << " close RGB8 delta " << MeanDelta(close,detail) << " full "
        << MeanDelta(close,detailFull) << std::endl;
    std::cout << "PASS " << id << " CSM and RT contacts" << std::endl;
}

void CheckContactChart(RenderSystem& renderer, SceneManager& scene, const fs::path& output) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& render = state.render;
    render = {};
    ConfigureComparison(renderer);
    render.environment.ignoreSceneOverride = true;
    render.environment.atmosphere.enabled = false;
    render.giEnabled = render.iblEnabled = render.volumetricLighting.enabled = false;
    render.bloomEnabled = render.eyeAdaptation.enabled = render.ssaoEnabled = render.ssrEnabled = false;
    render.bloomExposure = 1.f;
    auto& c = render.contactShadows;
    const auto& rays = state.capabilities.rayQuery;
    auto camera = glm::mat4(1);
    auto warm = [&](int n) { for (int i=0; i<n; ++i) SunTick(renderer,camera); };
    auto read = [&](std::string name, int n=1) {
        warm(n);
        return RayQueryTestAccess::Read(renderer, name.empty() ? fs::path{} : output / (name+".png"));
    };
    warm(6);
    auto [surface,card] = RayQueryTestAccess::AddTargets(renderer, scene, camera, "contact", false, false, true);
    auto pose = [&](flecs::entity entity, glm::vec3 position, glm::vec3 scale) {
        const auto m = glm::scale(glm::translate(glm::mat4(1),position),scale);
        entity.set<LocalTransform>({m}).set<WorldTransform>({m});
    };
    // The front-facing wall is 3 units away. Place a blocker 0.30 units
    // along its ray to a red sun, clear of the center patch in the G-buffer.
    pose(surface,{0,0,-3},{7,4,1});
    const float gap = 0.3f/std::sqrt(5.f);
    pose(card,{2*gap,0,-3+gap},{.13f,.20f,1});
    auto& receiver = surface.get_mut<MaterialComponent>().instance.emplace();
    receiver.baseColorFactor = glm::vec4(.7f,.7f,.7f,1);
    receiver.metallicFactor = 0;
    receiver.roughnessFactor = 1;
    receiver.emissiveFactor = glm::vec3(0,0,.25f);
    receiver.properties.emissiveStrength = 1;
    surface.modified<MaterialComponent>();
    auto sun = scene.create_light_entity("MainSun",LightType::Directional,{1,0,0},3.f,glm::mat4(1),10,{-2,0,-1});
    auto primary = sun.get<LightComponent>();
    // Deliberately expose the CSM bias gap to measure the contact correction.
    primary.shadow.receiverBias = .005f;
    sun.set<LightComponent>(primary);
    scene.create_light_entity("GreenFill",LightType::Point,{0,1,0},2.f,glm::mat4(1),10);
    warm(16);
    RayQueryTestAccess::EnableCapture(renderer);
    auto baseline = read("wall-csm",8);
    CheckSunPass(renderer,false);
    Require(!rays.active,"CSM requested a TLAS with reflections and GI off");
    // Warm the shared ray pipelines, then temporarily resolve the optional
    // contact shader from an empty test directory. No installed file moves.
    state.editor.rayQueryView = RayQueryView::Instances;
    warm(6);
    state.editor.rayQueryView = RayQueryView::Off;
    c.mode = DirectionalShadowMode::Hybrid;
    c.skinned = false;
    const auto home = labut2::engine_asset_path({});
    const auto empty = output/"missing-shaders";
    fs::create_directories(empty/"Shaders/spirv");
    const auto vertex = fs::path("Shaders/spirv/fullscreen.vert.spv");
    fs::copy_file(home/vertex,empty/vertex,fs::copy_options::overwrite_existing);
    labut2::set_engine_asset_directory(empty);
    try {
        SunTick(renderer,camera,true,true);
    } catch (...) {
        labut2::set_engine_asset_directory(home);
        throw;
    }
    labut2::set_engine_asset_directory(home);
    std::cout << "Missing shader test " << state.capabilities.contactShadows.message << std::endl;
    Require(state.capabilities.contactShadows.message.starts_with("Using CSM.") &&
        state.capabilities.contactShadows.message.find("contact_shadow.frag.spv") != std::string::npos,
        "Optional pipeline failure did not report fallback");
    for (int i=0;i<6;++i) SunTick(renderer,camera,true,true);
    CheckSunPass(renderer,false);
    Require(!rays.active && !rays.bytes, "Failed optional pipeline kept allocating a TLAS");
    c = {};
    warm(4);
    std::cout << "PASS missing shader CSM fallback and resource release" << std::endl;
    c.mode = DirectionalShadowMode::Hybrid;
    c.strength = 1;
    c.rayLength = .55f;
    auto contacts = read("wall-contacts",10);
    CheckSunPass(renderer,true);
    std::cout << "RGB8 wall CSM=" << baseline.center.r << ',' << baseline.center.g << ',' << baseline.center.b
        << " contact=" << contacts.center.r << ',' << contacts.center.g << ',' << contacts.center.b << std::endl;
    Require(rays.skinnedInstances == 1 && baseline.center.r > contacts.center.r + 80 &&
        std::abs(baseline.center.g-contacts.center.g) < 2 && std::abs(baseline.center.b-contacts.center.b) < 2 &&
        contacts.center.g > 40 && contacts.center.b > 40, "Contacts missed the blocker or changed other lighting");
    auto value = [&](const char* name) { return read(name,2).center.r; };
    c.showMask = true;
    auto mask = read("wall-mask",3);
    CheckSunPass(renderer,true);
    size_t leaks = 0;
    for (int y=0;y<720;++y) for (int x=0;x<1280;++x)
        if (std::abs(y-360)>100 || std::abs(x-640)>90) leaks += mask.rgb[3*(1280*y+x)] > 12;
    std::cout << "Isolated mask center=" << mask.center.r << " stray pixels=" << leaks << std::endl;
    Require(mask.center.r > 240 && leaks < 32,"Planar self shadow or missing short ray");
    c.rayLength = .16f;
    const auto shortRay = value("wall-short");
    c.rayLength = .37f;
    const auto middleRay = value("wall-end-fade");
    c.rayLength = .55f;
    c.maxDistance = 2.9f;
    const auto outside = value("wall-far");
    c.maxDistance = 3.42f;
    const auto fade = value("wall-fade");
    c.maxDistance = 4.5f;
    const auto inside = value("wall-near");
    std::cout << "Ray length fade " << shortRay << " -> " << middleRay << " -> " << inside
        << " camera fade " << outside << " -> " << fade << " -> " << inside << std::endl;
    Require(shortRay < 3 && middleRay > 35 && middleRay < 225 && outside < 3 && fade > 35 && fade < 225 && inside > 240,
        "Missing ray end or camera fade");
    c.halfResolution = false;
    Require(value("wall-full-mask") > 240 && state.capabilities.contactShadows.width == 1280, "Full resolution failed");
    auto bone = [&](float x) {
        card.get_mut<SkinComponent>().boneMatrices[0] = glm::translate(glm::mat4(1),glm::vec3(x,0,0));
        card.modified<SkinComponent>();
    };
    warm(6);
    const auto updates = rays.blasUpdates;
    bone(4);
    Require(read("wall-uncovered").center.r < 3 && rays.blasUpdates > updates, "Stale animated blocker");
    bone(0);
    Require(read("wall-recovered").center.r > 240, "Contact delayed after re-entry");
    c.skinned = false;
    Require(read("wall-rigid",6).center.r < 3 && !rays.skinnedInstances && !rays.skinnedBytes,
        "Inactive animation left a shadow or retained geometry");
    render.ssrEnabled = render.reflections.skinned = true;
    Require(read("wall-reflection-only-skin",6).center.r < 3 && rays.skinnedInstances == 1,
        "Reflection-only animation leaked into the contact mask");
    c.skinned = true;
    render.reflections.skinned = false;
    Require(read("wall-contact-only-skin",6).center.r > 240 && state.capabilities.reflections.active,
        "Contact-only animation depends on the reflection caster switch");
    std::cout << "PASS direct-light isolation, local fades, planar rejection and independent masks" << std::endl;
    render.ssrEnabled = false;
    card.remove<SkinComponent>();
    warm(7);
    Require(value("wall-solid") > 240 && !rays.skinnedInstances, "Missing ordinary blocker");
    auto& mat = card.get_mut<MaterialComponent>().instance.emplace();
    mat.properties.transmissionFactor = 1.f;
    card.modified<MaterialComponent>();
    Require(value("wall-glass") < 3, "Glass cast an opaque contact shadow");
    card.get_mut<MaterialComponent>().instance->properties.transmissionFactor = 0.f;
    card.modified<MaterialComponent>();
    Require(value("wall-solid-again") > 240, "Solid material did not recover its contact mask");
    card.set<LayerComponent>({RenderLayer::Emissive});
    Require(value("wall-emissive-layer") < 3, "Non-caster entered shadow mask");
    card.set<LayerComponent>({RenderLayer::Default});
    Require(value("wall-solid-layer") > 240, "Caster layer failed to recover");
    // Put the card entirely behind the camera. The screen contains only
    // the receiver, so a missing TLAS caster cannot be hidden by screen data.
    pose(surface,{0,0,-.40f},{7,4,1});
    pose(card,{1.f,0,.10f},{.13f,.20f,1});
    c.rayLength = 2.f;
    for (bool half : {true,false}) {
        c.halfResolution = half;
        const std::string label = half ? "half" : "full";
        std::vector<double> centers;
        double firstArea = 0;
        for (int i=0;i<=24;++i) {
            camera[3].x = float(i-12) * .011f;
            auto frame = read(i == 12 ? "wall-behind-"+label : std::string{}, i ? 1 : 5);
            double area = 0, sum = 0;
            for (size_t j=0;j<frame.rgb.size();j+=3) {
                const double value = frame.rgb[j] / 255.;
                area += value;
                sum += value * ((j/3)%1280);
            }
            if (!i) firstArea = area;
            Require(area > 10000 && std::abs(area/firstArea-1) < .025, "Unstable offscreen blocker coverage");
            centers.push_back(sum/area);
        }
        const double speed = (centers.back()-centers.front())/24.;
        double error = 0;
        for (size_t i=0;i<centers.size();++i)
            error = std::max(error,std::abs(centers[i]-(centers.front()+speed*i)));
        std::cout << label << " offscreen motion speed=" << speed << " px/frame max error=" << error << std::endl;
        Require(speed < -2. && error < (half ? 2.1 : 1.1), "Contact lagged a moving camera");
    }
    camera[3].x = 0;
    pose(surface,{0,0,-3},{7,4,1});
    pose(card,{2*gap,0,-3+gap},{.13f,.20f,1});
    c.rayLength = .55f;
    c.halfResolution = true;
    for (auto size : {VkExtent2D{923,517},VkExtent2D{1280,720}}) {
        glfwSetWindowSize(renderer.GetGLFWWindow(),int(size.width),int(size.height));
        warm(16);
        RayQueryTestAccess::EnableCapture(renderer);
        warm(2);
        auto result = RayQueryTestAccess::Read(renderer,output/("wall-"+std::to_string(size.width)+".png"),size);
        const auto& status = state.capabilities.contactShadows;
        // The blocker spans fewer than 32 pixels at 923x517. Sample the center texel.
        Require(result.rgb[3*((size.height/2)*size.width+size.width/2)] > 240 &&
            status.width == (size.width+1)/2 && status.height == (size.height+1)/2,
            "Odd-sized shadow mask or resized descriptor failed");
    }
    c.showMask = false;
    render.giEnabled = render.ssgi.enabled = true;
    warm(12);
    CheckSunPass(renderer,true);
    Require(read("wall-ssgi").center.r < baseline.center.r-30, "SSGI source did not integrate the mask");
    render.giEnabled = false;
    render.path = RenderPath::Forward;
    warm(8);
    CheckSunPass(renderer,false);
    Require(!rays.active, "Forward required a TLAS for contacts");
    render.path = RenderPath::Deferred;
    warm(8);
    CheckSunPass(renderer,true);
    auto checkOff = [&] {
        warm(6);
        CheckSunPass(renderer,false);
        Require(!rays.active && !rays.skinnedBytes && !rays.bytes,"Inactive sun retained ray work");
    };
    c.strength = 0.f;
    checkOff();
    c.strength = 1.f;
    auto noSun = primary;
    noSun.castsShadows = false;
    sun.set<LightComponent>(noSun);
    checkOff();
    noSun = primary;
    noSun.shadow.strength = 0;
    sun.set<LightComponent>(noSun);
    checkOff();
    sun.set<LightComponent>(primary);
    warm(8);
    CheckSunPass(renderer,true);
    c.mode = DirectionalShadowMode::Cascades;
    checkOff();
    // Alpha-tested surfaces keep their CSM cutout, never a solid ray silhouette.
    auto cutout = RayQueryTestAccess::AddTargets(renderer,scene,glm::translate(camera,glm::vec3(30,0,0)),
        "contact-cutout",true).card;
    const auto previous = card.get<MaterialComponent>();
    card.set<MaterialComponent>(cutout.get<MaterialComponent>());
    c.mode = DirectionalShadowMode::Hybrid;
    c.showMask = true;
    Require(read("wall-cutout",8).center.r < 3, "Cutout cast an opaque rectangle");
    card.set<MaterialComponent>(previous);
    Require(value("wall-restored") > 240, "Opaque caster did not recover after cutout");
    std::cout << "PASS material masks, resize, SSGI, Forward, disabled sun and CSM restoration" << std::endl;
}

void CheckBikersContacts(RenderSystem& renderer, const fs::path& output, const RiderReplay& replay) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& render = state.render;
    auto& c = render.contactShadows;
    const auto& stats = state.capabilities.rayQuery;
    Require(replay.frames.size() >= 60 && replay.frames.front().bones != replay.frames.back().bones,
        "Missing riding animation in contact replay");
    const size_t mid = replay.frames.size()/2;
    replay.Apply(mid);
    auto camera = replay.frames[mid].camera;
    render.eyeAdaptation.enabled = false;
    render.reflections.skinned = false;
    auto image = [&](const std::string& name, int n=14) {
        for (int i=0;i<n;++i) SunTick(renderer,camera,false);
        CheckSunPass(renderer,c.mode == DirectionalShadowMode::Hybrid);
        return RayQueryTestAccess::Read(renderer,output / ("bikers-"+name+".png"));
    };
    auto compare = [&](const std::string& view) {
        c = {};
        auto base = image(view+"-csm",28);
        Require(!stats.skinnedBytes, "CSM alone retained animated geometry");
        c.mode = DirectionalShadowMode::Hybrid;
        auto half = image(view+"-half",28);
        Require(stats.skinnedInstances >= 2, "Contact-only animation skipped the rider");
        std::cout << "Bike " << view << " RGB8 delta " << MeanDelta(base,half) << std::endl;
        c.showMask = true;
        auto mask = image(view+"-mask");
        auto repeat = image(view+"-repeat",4);
        Require(MeanDelta(mask,repeat) < .05, "Stationary bike contact mask flickered");
        c.skinned = false;
        auto rigid = image(view+"-rigid-mask");
        Require(!stats.skinnedBytes, "Inactive skin retained geometry");
        c.skinned = true;
        c.halfResolution = false;
        image(view+"-full-mask");
        c.showMask = false;
        image(view+"-full");
        size_t blocked = 0, animated = 0;
        for (size_t i=0; i<mask.rgb.size(); i+=3) {
            blocked += mask.rgb[i] > 32;
            animated += int(mask.rgb[i])-int(rigid.rgb[i]) > 32;
        }
        std::cout << view << " mask pixels=" << blocked << " rider pixels=" << animated << std::endl;
        Require(blocked > 100, "Empty bike contact mask");
        return animated;
    };
    compare("native");
    const auto [lo,hi] = replay.Bounds(renderer);
    const glm::vec3 axis = hi.x-lo.x < hi.z-lo.z ? glm::vec3(1,0,0) : glm::vec3(0,0,1);
    const auto aim = glm::vec3((lo.x+hi.x)*.5f,lo.y+.10f,(lo.z+hi.z)*.5f);
    std::cout << "Rider bounds " << lo.x << "," << lo.y << "," << lo.z << " to "
        << hi.x << "," << hi.y << "," << hi.z << std::endl;
    camera = glm::inverse(glm::lookAt(aim + axis*2.6f + glm::vec3(0,.6f,0),aim,glm::vec3(0,1,0)));
    compare("close");
    // Force a longer test reach to include hands, limbs and the torso over the ground.
    c.showMask = true;
    c.rayLength = 2.f;
    auto rider = image("rider-mask");
    const auto triangles = stats.skinnedTriangles;
    render.reflections.skinned = true;
    auto shared = image("shared-mask");
    Require(stats.skinnedTriangles == triangles && MeanDelta(rider,shared) < .05,
        "Reflections duplicated or changed contact geometry");
    c.skinned = false;
    auto rigid = image("rigid-mask");
    size_t animated = 0;
    for (size_t i=0;i<rider.rgb.size();i+=3) animated += int(rider.rgb[i])-int(rigid.rgb[i]) > 32;
    std::cout << "Rider contact contribution (2 m) " << animated << " pixels" << std::endl;
    Require(animated > 100 && stats.skinnedTriangles == triangles, "No independent animated shadow contribution");
    render.reflections.skinned = false;
    // Identical camera, transforms and bones, interleaved mode order. No readback inside the timed sections.
    auto advance = [&](size_t index) {
        const auto period = 2*replay.frames.size()-2;
        size_t j = index % period;
        if (j >= replay.frames.size()) j = period-j;
        replay.Apply(j);
        SunTick(renderer,replay.frames[j].camera,false);
    };
    SunTiming samples(renderer,output/"replay.csv");
    // Last pair compares equal animated geometry and equal reflection work.
    const char* names[]{"csm","half","full","rigid","skin-csm","shared"};
    for (int round=0;round<3;++round) for (int i=0;i<6;++i) {
        const int mode = (round*2+i)%6;
        render.reflections.skinned = mode >= 4;
        c = {};
        if (mode != 0 && mode != 4) c.mode = DirectionalShadowMode::Hybrid;
        c.halfResolution = mode != 2;
        c.skinned = mode != 3;
        size_t step = 0;
        samples.Measure(names[mode],round,300,[&] { advance(step++); });
        CheckSunPass(renderer,mode != 0 && mode != 4);
        Require((mode == 1 || mode == 2 || mode >= 4) ? stats.skinnedInstances >= 2 : !stats.skinnedBytes,
            "Rider replay used the wrong caster switch");
    }
    render.reflections.skinned = false;
    CheckSunScale(renderer,output,"bikers",advance);
    std::cout << "PASS live rider, shared masks and interleaved contact replay" << std::endl;
}

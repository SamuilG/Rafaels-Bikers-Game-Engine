// Deliberately asymmetric boxes keep the probe lattice from lining up exactly
// with either 4 cm partition. All six faces of each chamber point inward.
static void AddCacheRooms(RenderSystem& renderer, SceneManager& scene) {
    EngineModel model;
    auto& material = model.materials.emplace_back();
    material.fromGltf = true;
    material.baseColorFactor = glm::vec4(.85f,.85f,.85f,1);
    material.metallicFactor = 0;
    material.roughnessFactor = 1;
    auto& mesh = model.meshes.emplace_back();
    mesh.materialIndex = 0;
    const auto room = [&](glm::vec3 lo, glm::vec3 hi) {
        const auto center = (lo + hi) * .5f, half = (hi - lo) * .5f;
        for (int d=0; d<3; ++d) for (float sign : {-1.f,1.f}) {
            glm::vec3 n(0), u(0);
            n[d] = -sign;
            u[(d+1)%3] = 1;
            const auto v = glm::cross(n,u);
            const auto first = static_cast<uint32_t>(mesh.positions.size());
            for (glm::vec2 p : {glm::vec2(-1,-1),glm::vec2(1,-1),glm::vec2(1,1),glm::vec2(-1,1)}) {
                mesh.positions.push_back(center + half * (u*p.x + v*p.y - n));
                mesh.normals.push_back(n);
                mesh.texcoords.push_back(p*.5f+.5f);
            }
            mesh.indices.insert(mesh.indices.end(), {first,first+1,first+2,first,first+2,first+3});
        }
    };
    room({-2,-2,-2},{2,2,2});
    room({2.04f,-2,-2},{5.6f,2,2});
    room({-2,2.04f,-2},{2,5.2f,2});
    mesh.localAabbMin = {-2,-2,-2};
    mesh.localAabbMax = {5.6f,5.2f,2};
    const auto asset = RayQueryTestAccess::UploadPanel(renderer,"cache-rooms",std::move(model));
    scene.load_static_model(asset->model,asset->firstMesh,asset->firstMaterial,RenderLayer::Default);
    auto entity = scene.create_dynamic_entity(nullptr,asset->firstMesh,asset->firstMaterial,glm::mat4(1.f));
    entity.remove<DynamicObject>().add<StaticObject>().set<ModelAssetReference>({asset});
}

static void CheckCacheResponse(RenderSystem& renderer, const fs::path& output) {
    auto& scene = RayQueryTestAccess::Scene(renderer);
    ConfigureCharacterLighting(renderer); // No reflections, AO, IBL, bloom or exposure adaptation.
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto& status = state.capabilities.rtgi.cache;
    glm::mat4 camera(1);
    for (int i=0; i<8; ++i) SunTick(renderer,camera);
    AddCacheRooms(renderer,scene);
    const glm::vec3 source(.8f,.8f,0);
    auto lamp = scene.create_light_entity("Cache lamp", LightType::Point, {1,1,1}, 6.f,
        glm::translate(glm::mat4(1),source), 7.f);
    const auto on = lamp.get<LightComponent>();
    auto off = on;
    off.intensity = 0.f;
    lamp.set<LightComponent>(off);
    ConfigureRtgiComparison(r,RtgiPath::Rtgi);
    r.rtgi.cacheOnly = true;
    r.giLighting.skyIntensity = r.environment.intensity = 0.f;
    ++state.editor.ddgiResetSequence;
    auto advance = [&](int frames) {
        for (int i=0; i<frames; ++i) {
            SunTick(renderer,camera);
            CheckRtgiPath(renderer,"cache-rooms",RtgiPath::Rtgi);
        }
    };
    advance(96);
    RayQueryTestAccess::EnableCapture(renderer);
    std::ofstream csv(output/"cache-response.csv");
    csv << "chamber,transition,frame,mean_rgb8,center_rgb8,updated,valid,probes,responding,prioritized,sleeping\n";
    const auto measure = [&](const std::string& chamber, const std::string& step, int frame, bool save) {
        const auto file = save ? output/("cache-"+chamber+"-"+step+".png") : fs::path{};
        const auto capture = RayQueryTestAccess::Read(renderer,file);
        double sum = 0;
        for (auto channel : capture.rgb) sum += channel;
        const double mean = sum/capture.rgb.size();
        csv << chamber << ',' << step << ',' << frame << ',' << mean << ','
            << (capture.center.r+capture.center.g+capture.center.b)/3. << ',' << status.updated << ','
            << status.valid << ',' << status.probeCount << ',' << status.responding << ','
            << status.prioritized << ',' << status.sleeping << std::endl;
        return mean;
    };
    advance(1);
    const auto black = measure("source","dark",0,true);
    auto pulse = [&](bool enabled) {
        lamp.set<LightComponent>(enabled ? on : off);
        int previous = 0;
        double level = 0;
        for (int frame : {1,2,4,8,12,16,24,32,48,64,96,128}) {
            advance(frame-previous);
            previous = frame;
            level = measure("source",enabled ? "on" : "off",frame,frame==128);
        }
        return level;
    };
    const double bright = pulse(true), dark = pulse(false);
    // The shaded chambers are closed. Any response to an external source is
    // leakage. Move the lamp inside each one for a positive control so missing
    // geometry, black readbacks or uninitialized probes cannot silently pass.
    auto test = [&](const char* name, glm::vec3 eye) {
        camera = glm::translate(glm::mat4(1),eye);
        auto move = [&](glm::vec3 p) {
            const auto pose = glm::translate(glm::mat4(1),p);
            lamp.set<LocalTransform>({pose}).set<WorldTransform>({pose}).set<LightComponent>(on);
            ++state.editor.ddgiResetSequence;
            advance(128);
        };
        move(source);
        const double leak = measure(name,"blocked",128,true);
        move(eye);
        const double control = measure(name,"inside",128,true);
        std::cout << "RTGI cache " << name << " blocked / lit RGB8 " << leak << " / " << control << std::endl;
        return control > 10. && leak < .1*control;
    };
    const bool wall = test("wall",{3.82f,0,0});
    const bool floor = test("floor",{0,3.62f,0});
    Require(csv.good(),"Could not write cache response measurements");
    Require(black < 1. && bright > 10. && dark < bright*.2, "Cache did not follow point-light pulse");
    Require(wall && floor, "Excessive light across a closed cache partition");
    std::cout << "PASS cache closed chambers and light pulse " << black << " -> " << bright << " -> " << dark << std::endl;
}

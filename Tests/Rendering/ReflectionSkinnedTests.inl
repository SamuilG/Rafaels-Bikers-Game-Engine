// Phase 7.4. Exercise the production frame graph with real assets. All test
// edits, including mirrors and pose changes, live only in the test process.
void SkinTick(RenderSystem& renderer, const glm::mat4& camera) {
    glfwPollEvents();
    renderer.BeginGameFrame();
    auto& state = RayQueryTestAccess::State(renderer);
    state.camera.RequestFree();
    Require(state.camera.SetFreeTransform(camera), "Invalid skin test camera");
    renderer.Update(0.f);
    const auto& caps = state.capabilities;
    if (!caps.rayQuery.skinMessage.empty()) throw std::runtime_error(caps.rayQuery.skinMessage);
    if (state.editor.rayQueryView == RayQueryView::Off && state.render.ssrEnabled &&
        state.render.path == RenderPath::Deferred && state.render.reflections.mode != ReflectionMode::Ssr &&
        !caps.reflections.active)
        throw std::runtime_error("Inactive test reflection: " + caps.rayQuery.message + " " + caps.reflections.message);
    for (const auto& warning : renderer.GetFrameGraph().warnings) std::cerr << warning << std::endl;
    Require(renderer.GetFrameGraph().warnings.empty(), "Skin frame graph warning");
}

void Reflector(flecs::entity mirror, float roughness) {
    auto& surface = mirror.get_mut<MaterialComponent>().instance.emplace();
    surface.baseColorFactor = glm::vec4(.93f,.93f,.93f,1.f);
    surface.metallicFactor = 1.f;
    surface.roughnessFactor = roughness;
    mirror.modified<MaterialComponent>();
}

void CheckSkinnedScene(RenderSystem& renderer, const fs::path& output, const std::string& id, glm::mat4 camera) {
    auto& scene = RayQueryTestAccess::Scene(renderer);
    auto& state = RayQueryTestAccess::State(renderer);
    auto& render = state.render;
    auto& rt = render.reflections;
    auto& stats = state.capabilities.rayQuery;
    const auto& graph = renderer.GetFrameGraph();
    auto tick = [&] { scene.Update(0.f); SkinTick(renderer, camera); };
    auto warm = [&](int n) { for(int i=0; i<n; ++i) tick(); };
    auto capture = [&](const std::string& name, int frames = 1) {
        warm(frames);
        return RayQueryTestAccess::Read(renderer, output / (id + "-" + name + ".png"));
    };
    rt = {};
    warm(96);
    RayQueryTestAccess::EnableCapture(renderer);
    // Unmodified scene geometry first. No added AS or compute cost when the
    // option is checked on levels containing only static meshes.
    const auto rigid = capture("rigid", 36);
    Measure(graph, output, id + "-rigid", tick, 96);
    rt.skinned = true;
    const auto enabled = capture("enabled", 36);
    Measure(graph, output, id + "-enabled", tick, 96);
    std::cout << id << " native RGB8 delta " << MeanDelta(rigid, enabled)
              << " dynamic draws " << stats.skinnedInstances << std::endl;
    Require(!stats.skinnedInstances && !stats.skinnedBytes && !HasPass(graph, "Ray Query skinning") &&
        !HasPass(graph,"Ray Query build skinned BLAS") && MeanDelta(rigid,enabled) < 2.0,
        "Static scene changed when enabling skinning without animated meshes");

    // Use an isolated offscreen, single-joint emitter for a repeatable
    // disocclusion, with all original room geometry still in the ray scene.
    render.eyeAdaptation.enabled = render.bloomEnabled = render.volumetricLighting.enabled = false;
    render.ssgi.enabled = false;
    render.environment.specularIntensity = 0;
    render.bloomExposure = 1.f;
    render.ddgi.enabled = id == "color-room";
    render.giEnabled = true;
    camera = glm::translate(glm::mat4(1.f), glm::vec3(93,103,97));
    auto [mirror, card] = RayQueryTestAccess::AddTargets(renderer, scene, camera, id, false, false, true);
    Reflector(mirror, .02f);
    auto& m = card.get_mut<MaterialComponent>().instance.emplace();
    m.baseColorFactor = glm::vec4(0,0,0,1);
    m.emissiveFactor = glm::vec3(1,0,0);
    m.properties.emissiveStrength = 4;
    card.modified<MaterialComponent>();
    auto setBone = [&](float x) {
        card.get_mut<SkinComponent>().boneMatrices[0] = glm::translate(glm::mat4(1), glm::vec3(x,0,0));
        card.modified<SkinComponent>();
    };
    rt.skinned = false;
    auto off = capture("card-off", 15);
    rt.skinned = true;
    auto on = capture("card-hybrid", 15);
    std::cout << id << " red off/on=" << off.center.r << "/" << on.center.r
              << " draws=" << stats.skinnedInstances << " DDGI=" << state.capabilities.ddgi.active << std::endl;
    Require(stats.skinnedInstances == 1 && stats.skinnedTriangles == 2 && on.center.r > off.center.r + 60,
        "Hybrid missed the animated offscreen card");
    Require(id != "color-room" || state.capabilities.ddgi.active, "Missing DDGI pass with dynamic BLAS");
    const auto source = RayQueryTestAccess::Rigid(renderer);
    Require(source.batches.size()+1 == stats.instanceCount &&
        std::none_of(source.batches.begin(), source.batches.end(), [](auto* b){return b->isSkinned;}),
        "Skinned geometry entered the DDGI table");
    const auto revision = stats.rigidRevision;
    const auto blas = stats.blasBuilds, updates = stats.blasUpdates;
    const auto top = stats.tlasUpdates;
    warm(6);
    Require(blas == stats.blasBuilds && stats.blasUpdates == updates && stats.tlasUpdates == top &&
        !HasPass(graph, "Ray Query skinning"), "A frozen skeleton kept updating");
    setBone(3.f);
    auto gone = capture("card-uncovered");
    std::cout << id << " red after uncover=" << gone.center.r << " revision=" << revision << "/" << stats.rigidRevision << std::endl;
    Require(gone.center.r < off.center.r + 8 && stats.blasUpdates > updates && stats.blasBuilds == blas &&
        stats.rigidRevision == revision, "Stale reflection or rigid invalidation after bone-only motion");
    setBone(0);
    rt.mode = ReflectionMode::RayTraced;
    for (auto technique : {ReflectionTechnique::Legacy, ReflectionTechnique::Stable,
                           ReflectionTechnique::StabilizedGgx, ReflectionTechnique::Ggx}) {
        rt.technique = technique;
        auto result = capture("card-rt-" + std::to_string(int(technique)), 10);
        Require(result.center.r > off.center.r + 60, "RT technique missed the skinned emitter");
    }
    rt.debug = ReflectionDebug::Skinned;
    const auto still = capture("hits-still", 8);
    // Root motion must be visible even with identical bones. It should
    // only move the TLAS instance, without updating the same BLAS again.
    const auto root = card.get<WorldTransform>().matrix;
    const auto shifted = glm::translate(root, glm::vec3(.1f,0,0));
    const auto rootBuilds = stats.blasBuilds, rootUpdates = stats.blasUpdates, rootRefits = stats.tlasUpdates;
    card.set<LocalTransform>({shifted}).set<WorldTransform>({shifted});
    const auto rootMotion = capture("hits-root");
    Require(rootMotion.center.r > 160 && rootMotion.center.g < 80 && stats.tlasUpdates > rootRefits &&
        stats.blasBuilds == rootBuilds && stats.blasUpdates == rootUpdates,
        "Root-only motion lost its displacement or rebuilt the BLAS");
    card.set<LocalTransform>({root}).set<WorldTransform>({root});
    warm(8);
    setBone(.1f);
    const auto moving = capture("hits-moving");
    Require(still.center.g > 160 && still.center.r < 50 && moving.center.r > 160 && moving.center.g < 80,
        "Per-hit skin motion classification failed");
    rt.debug = ReflectionDebug::History;
    const auto settled = capture("history-still", 18);
    setBone(0.f);
    const auto changed = capture("history-motion");
    const auto side = 3 * (1280 * 360 + 385);
    std::cout << "Motion history center " << settled.center.r << " -> " << changed.center.r
        << ", stationary neighbor " << int(settled.rgb[side]) << " -> " << int(changed.rgb[side]) << std::endl;
    Require(settled.center.r > 185 && changed.center.r < 110 && changed.rgb[side] > 185,
        "A moving hit reused stale history or reset the whole mirror");
    rt.technique = ReflectionTechnique::StabilizedGgx;
    setBone(.1f);
    const auto stable = capture("stabilized-history-still", rt.HistoryLimit()+4);
    setBone(0.f);
    const auto reset = capture("stabilized-history-motion");
    Require(stable.center.r > 185 && reset.center.r < 110 && reset.rgb[side] > 185,
        "Stabilized GGX carried a moving limb or reset the whole mirror");
    rt.technique = ReflectionTechnique::Ggx;
    rt.debug = ReflectionDebug::Off;
    rt.halfResolution = false;
    Require(capture("card-full", 6).center.r > off.center.r + 60, "Full resolution ray missed card");
    rt.refitTlas = false;
    warm(6);
    const auto topBuilds = stats.tlasBuilds;
    setBone(.2f);
    warm(2);
    Require(stats.tlasBuilds > topBuilds && stats.rigidRevision == revision,
        "TLAS rebuild mode skipped a pose change or invalidated DDGI");
    // The same source mesh in two poses must own two BLAS and independently
    // shaded hit records. Exchange poses without touching the root transforms.
    setBone(3.f);
    auto other = scene.create_dynamic_entity(nullptr, card.get<MeshComponent>().meshIndex,
        card.get<MaterialComponent>().materialIndex, card.get<WorldTransform>().matrix);
    auto blue = card.get<MaterialComponent>();
    blue.instance->emissiveFactor = glm::vec3(0,0,1);
    other.set<MaterialComponent>(blue).set<SkinComponent>({-1, {glm::mat4(1)}, {}});
    auto second = capture("second-instance", 10);
    Require(stats.skinnedInstances == 2 && second.center.b > 160 && second.center.r < 50,
        "Shared mesh aliasing or wrong material on second actor");
    setBone(0.f);
    other.get_mut<SkinComponent>().boneMatrices[0] = glm::translate(glm::mat4(1.f), glm::vec3(3,0,0));
    other.modified<SkinComponent>();
    auto first = capture("first-instance");
    Require(stats.skinnedInstances == 2 && first.center.r > 160 && first.center.b < 50,
        "The first actor used the other actor's pose");
    // A stationary actor beside the animated one should keep its history.
    auto moveOther = [&](float x) {
        other.get_mut<SkinComponent>().boneMatrices[0] = glm::translate(glm::mat4(1.f), glm::vec3(x,0,0));
        other.modified<SkinComponent>();
    };
    moveOther(-1.35f);
    rt.debug = ReflectionDebug::History;
    const auto pairStill = capture("pair-still", 18);
    moveOther(-1.25f);
    const auto pairMoving = capture("pair-motion");
    size_t localReset = 0;
    for (size_t i = 0; i < pairStill.rgb.size(); i += 3)
        localReset += pairStill.rgb[i] > 185 && pairMoving.rgb[i] < 110;
    Require(pairMoving.center.r > 185 && localReset > 500,
        "Motion on one skinned actor contaminated its stationary neighbor");
    rt.debug = ReflectionDebug::Off;
    other.destruct();
    warm(6);
    Require(stats.skinnedInstances == 1, "Removing one instance broke the survivor");
    state.editor.rayQueryView = RayQueryView::Instances;
    warm(6);
    Require(stats.skinnedInstances == 1 && HasPass(graph, "Ray Query trace") && !state.capabilities.reflections.active,
        "Ray diagnostics lost animated geometry or left reflections active");
    state.editor.rayQueryView = RayQueryView::Off;
    if (id == "main") {
        // The animated instance already exists for shadows. The reflection
        // material table must follow its own switch even without a TLAS change.
        render.contactShadows.mode = DirectionalShadowMode::Hybrid;
        rt.skinned = false;
        const auto shadowOnly = capture("contact-only",12);
        Require(state.capabilities.contactShadows.active && stats.skinnedInstances == 1 &&
            shadowOnly.center.r < off.center.r + 8, "Shadow-only pose leaked into reflections");
        rt.skinned = true;
        const auto shared = capture("contact-shared",12);
        Require(stats.skinnedInstances == 1 && shared.center.r > off.center.r + 60,
            "Shared animation was duplicated or lacked a reflection material");
        render.contactShadows = {};
        warm(6);
        std::cout << "PASS independent contact and reflection animation on one TLAS" << std::endl;
        // Stress the independent draw cap even when the triangle budget fits.
        std::vector<flecs::entity> extras;
        for (int i=0; i<64; ++i) {
            auto e = scene.create_dynamic_entity(nullptr, card.get<MeshComponent>().meshIndex,
                card.get<MaterialComponent>().materialIndex, glm::translate(root, glm::vec3(4.f + i,0,0)));
            e.set<SkinComponent>({-1, {glm::mat4(1)}, {}});
            extras.push_back(e);
        }
        warm(6);
        Require(stats.skinnedInstances == 64 && stats.skinnedTriangles == 128 && stats.skippedSkins == 1,
            "Animated draw count exceeded the compact key capacity");
        for (auto e : extras) e.destruct();
        warm(6);
        Require(stats.skinnedInstances == 1 && !stats.skippedSkins, "Removing extra actors left stale draws");
    }
    std::cout << "PASS " << id << " root motion, per-actor history and ray diagnostics" << std::endl;
    // A level may already request animated contact shadows (Color Room).
    // SSR drops its own rays but must not evict another TLAS consumer.
    if (id == "color-room") {
        render.contactShadows.mode = DirectionalShadowMode::Hybrid;
        render.contactShadows.skinned = true;
        rt.mode = ReflectionMode::Ssr;
        warm(6);
        Require(state.capabilities.contactShadows.active && stats.skinnedInstances == 1 &&
            stats.skinnedBytes && !HasPass(graph, "RT reflections trace") && HasPass(graph, "SSR"),
            "Switching to SSR disrupted shared contact-shadow geometry");
        std::cout << "PASS SSR retained the independent contact-shadow BLAS" << std::endl;
    }
    render.contactShadows = {};
    render.ddgi.skinnedOcclusion = false;
    render.rtgi.skinnedOcclusion = false;
    rt.mode = ReflectionMode::Ssr;
    warm(6);
    Require(!stats.skinnedBytes && !stats.skinnedInstances && !HasPass(graph,"Ray Query skinning") &&
        !HasPass(graph,"RT reflections trace") && HasPass(graph,"SSR"), "SSR did not release skin resources");
    rt.mode = ReflectionMode::Hybrid;
    rt.halfResolution = true;
    rt.refitTlas = true;
    warm(8);
    Require(stats.skinnedInstances == 1, "Failed to restore dynamic reflection geometry");
    render.ssrEnabled = false;
    warm(6);
    Require(!stats.skinnedBytes && !HasPass(graph, "SSR") && !HasPass(graph, "RT reflections trace"),
        "Master switch left dynamic work active");
    render.ssrEnabled = true;
    render.path = RenderPath::Forward;
    warm(6);
    Require(!stats.skinnedBytes && !HasPass(graph,"Ray Query skinning") && !HasPass(graph,"RT reflections trace")
        && HasPass(graph,"SSR"), "Forward did not fall back to SSR");
    render.path = RenderPath::Deferred;
    warm(6);
    Require(stats.skinnedInstances == 1 && HasPass(graph,"RT reflections trace"), "Deferred hot switch lost poses");
    std::cout << "PASS " << id << " native and dynamic reflection regression" << std::endl;
}

struct RiderReplay {
    struct Frame {
        glm::mat4 camera;
        std::vector<glm::mat4> bones;
        std::vector<glm::mat4> transforms;
    };
    std::vector<flecs::entity> entities, rider;
    std::vector<Frame> frames;
    std::vector<glm::mat4>* palette{};

    void Record(RenderSystem& renderer) {
        auto& scene = RayQueryTestAccess::Scene(renderer);
        auto& state = RayQueryTestAccess::State(renderer);
        const auto& stats = state.capabilities.rayQuery;
        Require(stats.skinnedInstances >= 2 && stats.skinnedTriangles >= 35000 &&
            stats.skinnedBytes && stats.blasUpdates && stats.skinMessage.empty(), "Live rider not in the TLAS");
        if (frames.empty()) {
            const auto bike = scene.find_entity("Bike_0");
            for (const auto entity : scene_hierarchy::Subtree(bike))
                if (entity.has<WorldTransform>()) entities.push_back(entity);
            const auto chassis = bike.get<CompoundParent>().bodyID;
            for (const auto* draw : RayQueryTestAccess::Rigid(renderer).batches) {
                if (draw->compoundBodyID != chassis || !draw->entityId) continue;
                auto entity = scene.get_world().entity(draw->entityId);
                if (std::find(entities.begin(),entities.end(),entity) == entities.end())
                    entities.push_back(entity);
            }
            scene.get_world().each([&](flecs::entity entity, const RiderBinding& link, const SkinComponent& skin) {
                if (link.bikeEntityId != bike.id()) return;
                Require(skin.instance && skin.skinIndex >= 0, "Missing rider animation");
                auto* matrices = &skin.instance->palettes.at(skin.skinIndex);
                Require(!palette || palette == matrices, "Rider primitives no longer share a palette");
                palette = matrices;
                rider.push_back(entity);
                entities.push_back(entity);
            });
            Require(!rider.empty() && palette && !palette->empty(), "Missing rider bindings");
            std::cout << "Recording rider with " << palette->size() << " joints, " << stats.skinnedTriangles <<
                " triangles, " << entities.size() << " transforms" << std::endl;
        }
        auto& frame = frames.emplace_back();
        frame.camera = renderer.GetGameCameraState().camera2world;
        frame.bones = *palette;
        for (auto entity : entities) frame.transforms.push_back(entity.get<WorldTransform>().matrix);
    }

    void Apply(size_t index) const {
        const auto& sample = frames.at(index);
        *palette = sample.bones;
        for (size_t i = 0; i < entities.size(); ++i) entities[i].set<WorldTransform>({sample.transforms[i]});
    }

    std::pair<glm::vec3,glm::vec3> Bounds(RenderSystem& renderer) const {
        glm::vec3 lo(1.e8f), hi(-1.e8f);
        for (auto entity : rider) {
            const auto& mesh = RayQueryTestAccess::Mesh(renderer, entity.get<MeshComponent>().meshIndex);
            const auto root = entity.get<WorldTransform>().matrix;
            for (size_t i=0; i<mesh.positions.size(); ++i) {
                glm::vec4 p(0);
                for (int j=0;j<4;++j)
                    p += mesh.jointWeights[i][j] * ((*palette).at(mesh.jointIndices[i][j]) * glm::vec4(mesh.positions[i],1));
                const glm::vec3 point(root * p);
                lo = glm::min(lo,point);
                hi = glm::max(hi,point);
            }
        }
        return {lo,hi};
    }

    // Replay one recorded ride in alternating mode order. Do not simulate
    // physics, read back the viewport or save screenshots during the timing run.
    void Benchmark(RenderSystem& renderer, const fs::path& output) const {
        auto& state = RayQueryTestAccess::State(renderer);
        auto& rt = state.render.reflections;
        const auto& graph = renderer.GetFrameGraph();
        const auto& stats = state.capabilities.rayQuery;
        std::ofstream csv(output / "replay.csv");
        csv << "round,mode,sample,frame,skin_ms,static_blas_ms,dynamic_blas_ms,tlas_ms,ssr_ms,trace_ms,filter_ms,"
               "resolve_ms,gi_correction_ms,total_ms,inclusive_ms,frame_ms,dynamic_bytes,draws,triangles\n";
        size_t step = 0;
        auto replay = [&] {
            // Ping-pong avoids a jump from the finish back to the start.
            size_t i = step++ % (2*frames.size()-2);
            if (i >= frames.size()) i = 2*frames.size()-2-i;
            Apply(i);
            SkinTick(renderer, frames[i].camera);
        };
        for (int round = 0; round < 3; ++round) for (int j = 0; j < 3; ++j) {
            const int mode = (j + round) % 3;
            const auto* label = mode == 0 ? "off" : mode == 1 ? "build" : "refit";
            rt.skinned = mode != 0;
            rt.refitTlas = mode == 2;
            step = 0;
            for (int i=0; i<24; ++i) replay();
            Require(mode ? stats.skinnedInstances >= 2 : stats.skinnedBytes == 0, "Replay skin selection failed");
            const auto blas = stats.blasBuilds, top = stats.tlasBuilds, refits = stats.tlasUpdates;
            int samples = 0;
            auto previous = graph.frame;
            for (int tick = 0; tick < 400 && samples < 300; ++tick) {
                replay();
                if (graph.frame == previous || graph.timingState != FrameGraph::TimingState::Ready) continue;
                previous = graph.frame;
                const ReflectionTimings t(graph);
                Require(t.ssr > 0 && t.trace > 0 && t.filter > 0 && t.resolve > 0 && !t.rigidBlas,
                    "Unexpected pass or static BLAS rebuild during replay");
                csv << round << ',' << label << ',' << samples << ',' << graph.frame << ',' << t.skinning << ','
                    << t.rigidBlas << ',' << t.skinBlas << ',' << t.tlas << ',';
                t.Write(csv);
                csv << ',' << t.Total()+t.builds+t.skinning << ',' << graph.gpu.milliseconds.value_or(0)
                    << ',' << stats.skinnedBytes << ',' << stats.skinnedInstances << ',' << stats.skinnedTriangles << '\n';
                ++samples;
            }
            csv.flush();
            Require(samples == 300 && stats.blasBuilds == blas && (mode == 2 ?
                stats.tlasUpdates > refits && stats.tlasBuilds == top : stats.tlasBuilds > top && stats.tlasUpdates == refits),
                "Replay did not exercise requested update path");
            std::cout << "PASS replay " << round << " " << label << " samples=" << samples << std::endl;
        }
    }

    void Compare(RenderSystem& renderer, const fs::path& output) {
        auto& state = RayQueryTestAccess::State(renderer);
        auto& render = state.render;
        auto& rt = render.reflections;
        auto& stats = state.capabilities.rayQuery;
        const auto& graph = renderer.GetFrameGraph();
        auto& scene = RayQueryTestAccess::Scene(renderer);
        Require(frames.size() >= 60 && frames.front().bones != frames.back().bones, "No recorded skeletal motion");
        const auto& pose = frames[frames.size()/2];
        Apply(frames.size()/2);
        glm::mat4 camera = pose.camera;
        auto warm = [&](int count) { for (int i=0;i<count;++i) SkinTick(renderer,camera); };
        auto image = [&](const std::string& name, int count=1) {
            warm(count);
            return RayQueryTestAccess::Read(renderer, output / ("bikers-" + name + ".png"));
        };
        render.eyeAdaptation.enabled = false;
        rt.skinned = false;
        auto base = image("native-off", 20);
        rt.skinned = true;
        auto enabled = image("native-on", 20);
        std::cout << "Native bike RGB8 delta " << MeanDelta(base,enabled) << std::endl;
        rt.skinnedBudget = 20000;
        warm(6);
        Require(stats.skippedSkins >= 2 && !stats.skinnedInstances && !stats.skinnedBytes,
            "Partial rider admitted below budget");
        rt.skinnedBudget = 64000;
        warm(12);
        Require(stats.skinnedInstances >= 2 && !HasPass(graph,"Ray Query skinning") &&
            !HasPass(graph,"Ray Query build skinned BLAS"), "Static rider did not settle");
        // Same authored level, original gameplay camera, actual recorded poses.
        Benchmark(renderer, output);
        rt.skinned = rt.refitTlas = true;
        Apply(frames.size()/2);

        // Compute a side-view mirror outside the skinned rider's actual bounds.
        // Camera lies between the rider and mirror, facing away from the rider.
        const auto [lo,hi] = Bounds(renderer);
        const auto center = (lo + hi) * .5f;
        const glm::vec3 axis = hi.x-lo.x < hi.z-lo.z ? glm::vec3(1,0,0) : glm::vec3(0,0,1);
        const auto eye = center + axis * (glm::dot(hi-center,axis) + .25f);
        Require(glm::dot(eye-hi,axis) > .2f, "Rider is directly visible in mirror test");
        camera = glm::inverse(glm::lookAt(eye, eye + axis, glm::vec3(0,1,0)));
        std::cout << "Offscreen rider bounds " << lo.x << "," << lo.y << "," << lo.z << " to "
            << hi.x << "," << hi.y << "," << hi.z << std::endl;
        auto mirror = RayQueryTestAccess::AddTargets(renderer, scene, camera, "rider", false, true).mirror;
        auto plane = glm::scale(glm::translate(camera, glm::vec3(0,0,-1.55f)), glm::vec3(2.3f,1.35f,1));
        mirror.set<WorldTransform>({plane}).set<LocalTransform>({plane});
        Reflector(mirror,.025f);
        rt.mode = ReflectionMode::Ssr;
        image("mirror-ssr", 10);
        Require(!stats.skinnedBytes, "SSR retained skin buffers");
        rt.mode = ReflectionMode::Hybrid;
        rt.skinned = false;
        auto noRider = image("mirror-rigid", 16);
        rt.skinned = true;
        auto hybrid = image("mirror-hybrid", 16);
        rt.mode = ReflectionMode::RayTraced;
        auto traced = image("mirror-rt", 16);
        rt.debug = ReflectionDebug::Skinned;
        auto mask = image("mirror-hits", 10);
        size_t pixels = 0;
        double hybridDelta = 0, rayDelta = 0;
        for (size_t i=0; i<mask.rgb.size(); i+=3) if (mask.rgb[i+1]>150 && mask.rgb[i]<45) {
            ++pixels;
            for (int c=0; c<3; ++c) {
                hybridDelta += std::abs(int(hybrid.rgb[i+c])-int(noRider.rgb[i+c]));
                rayDelta += std::abs(int(traced.rgb[i+c])-int(noRider.rgb[i+c]));
            }
        }
        std::cout << "Mirror rider pixels=" << pixels << " hybrid/rt RGB8 delta="
            << hybridDelta/(3.*std::max<size_t>(1,pixels)) << "/" << rayDelta/(3.*std::max<size_t>(1,pixels)) << std::endl;
        Require(pixels > 1500 && hybridDelta > 6*pixels && rayDelta > 6*pixels,
            "Rider did not replace the background in the offscreen reflection");
        const auto home = camera;
        // Camera-only motion should reproject a stationary pose. It must not
        // generate deformation vectors or keep rebuilding the skeleton.
        for (int i=1; i<=16; ++i) {
            camera = glm::translate(home, glm::vec3(.025f*i,0,0));
            warm(1);
        }
        const auto panned = image("mirror-pan");
        size_t stable = 0, fast = 0;
        for (size_t i=0; i<panned.rgb.size(); i+=3) {
            stable += panned.rgb[i+1] > 150 && panned.rgb[i] < 45;
            fast += panned.rgb[i] > 150;
        }
        Require(stable > pixels/2 && fast == 0 && !HasPass(graph,"Ray Query skinning"),
            "Camera movement introduced false skin motion");
        camera = home;
        Apply(frames.size()/2+4);
        const auto motion = image("mirror-movement");
        size_t changed = 0;
        for (size_t i=0; i<motion.rgb.size(); i+=3) changed += motion.rgb[i] > 150;
        Require(changed > 50, "Rider motion was not classified");
        std::cout << "Stationary hits during pan=" << stable << " false motion=" << fast
            << " animated hits=" << changed << std::endl;
        Apply(frames.size()/2);
        rt.debug = ReflectionDebug::Off;
        Reflector(mirror,.22f);
        rt.mode = ReflectionMode::Hybrid;
        image("mirror-glossy", 30);
        rt.mode = ReflectionMode::RayTraced;
        rt.halfResolution = false;
        image("mirror-glossy-full", 24);
        std::cout << "PASS live rider, budget, captured replay, offscreen mirror and glossy reflection" << std::endl;
    }
};

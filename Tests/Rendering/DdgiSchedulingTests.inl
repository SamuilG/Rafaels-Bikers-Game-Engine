// Phase 9.0. The tests share the real deferred renderer, readback, frame-graph
// instrumentation and Bikers controller used by the RT reflection regressions.
void CheckLocalQueue() {
    using Queue = engine::ddgi::LocalQueue;
    // A rotated, anisotropic 17 x 9 x 11 near volume with wrap on all axes.
    const engine::ddgi::LayerMapping grid{{-8,-2,-6}, {1, .5f, 1.2f}, {17,9,11}, {5,6,7}, {.6f,.8f}, false};
    constexpr std::uint32_t count = 17*9*11;
    auto slot = [](int x, int y, int z) { return (x+5)%17 + 17*((y+6)%9 + 9*((z+7)%11)); };
    auto target = [&](int x) {
        const auto c = grid.origin + glm::vec3(x,4,5) * grid.spacing;
        return RenderBounds{{.6f*c.x-.8f*c.z,c.y,.8f*c.x+.6f*c.z},glm::vec3(.02f)};
    };
    std::vector<std::uint8_t> samples(count,1), seen(count);
    std::vector<std::uint32_t> visit(count);
    Queue queue;
    queue.Reset(count);
    std::uint32_t cursor = 0, valid = count, remaining = 65536;
    auto tick = [&](std::uint32_t budget, float share, bool city = false) {
        DdgiStatus status{};
        std::fill(seen.begin(),seen.end(),0);
        std::uint32_t size = 0;
        const auto walked = queue.Schedule(samples,valid,cursor,budget,share,count,
            [](auto i) { return i * 13u % count; }, [&](auto i, auto task) {
                const auto id = (task & 65535u) - count;
                Require(id < count && !seen[id] && i == size++, "Invalid or repeated local work entry");
                seen[id] = 1;
                ++visit[id];
                if (task & Queue::kLocal) seen[id] |= 2;
                if (task & Queue::kCheck) seen[id] |= 4;
            },status,city);
        Require(walked && size == budget && status.prioritized < budget, "Local tasks starved regular work");
        return status;
    };
    Require(queue.Mark(grid,target(2),1.f,remaining) && queue.Mark(grid,target(14),1.f,remaining) &&
        queue.Mark(grid,target(14),1.f,remaining), "Rotated marking failed");
    auto one = tick(256,.25f);
    Require(one.localUpdated == 54 && one.prioritized == 54 && !one.localPending &&
        seen[slot(2,4,5)] == 7 && seen[slot(14,4,5)] == 7 && !(seen[slot(8,4,5)] & 2),
        "Duplicate task, missing endpoint or marking the path of a teleport");
    tick(count, .25f);
    Require(std::all_of(seen.begin(),seen.end(),[](auto s){ return s == 1 || s == 5; }),
        "Unexpected leftover lighting work");
    std::fill(visit.begin(),visit.end(),0);
    for (int i = 0; i < 440; ++i) {
        remaining = 65536;
        Require(queue.Mark(grid,target(8),1.f,remaining), "Persistent motion could not be queued");
        auto frame = tick(16,.75f);
        Require(frame.prioritized == 12 && frame.oldestPending <= 3, "Local FIFO exceeded its wait bound");
    }
    Require(*std::min_element(visit.begin(),visit.end()) > 0, "Background cursor stalled");
    // Retire every physical slot, then ensure the pending tasks cannot leak
    // into a replacement world cell with the same ID.
    samples.assign(count,0);
    queue.Scroll(samples);
    valid = cursor = 0;
    Require(!tick(count,.25f).localUpdated && valid == count &&
        std::all_of(seen.begin(),seen.end(),[](auto s){ return s == 1; }), "Scrolled task survived recycling");
    auto city = grid;
    city.large = true;
    remaining = 65536;
    Require(queue.Mark(city,target(8),1.f,remaining) && tick(256,.25f,true).prioritized == 27,
        "City motion did not get first-frame priority");
    Require(queue.Mark(city,target(8),1.f,remaining), "Failed to enqueue a second city change");
    auto again = tick(256,.25f,true);
    Require(!again.prioritized && again.localUpdated + again.localPending == 27 &&
        again.localPending && tick(256,.25f,true).prioritized == again.localPending,
        "City repeat either retraced immediately or lost the final movement");
    remaining = 1;
    Require(!queue.Mark(grid,target(4),1.f,remaining) && !queue.Mark(grid,{},1.f,remaining),
        "Excessive or invalid box did not request full revalidation");
    queue.Reset(32768);
    samples.assign(32768,1);
    valid = 32768; cursor = 32767;
    queue.Schedule(samples,valid,cursor,1,.25f,32768,[](auto i){return i;},
        [](auto, auto task) { Require((task & 65535u) == 65535u,"Last legal physical ID truncated"); },one);
    std::cout << "PASS rotation, split bounds, FIFO, re-use, max ID and cyclic progress" << std::endl;
}

// The emissive quad remains behind the eye. Measure irradiance at a matte
// receiver, with no raster direct light, reflection, exposure drift or bloom.
void CheckLocalChart(RenderSystem& renderer, SceneManager& scene, const fs::path& output) {
    CheckLocalQueue();
    auto& state = RayQueryTestAccess::State(renderer);
    auto& render = state.render;
    render = {};
    ConfigureComparison(renderer);
    render.environment.ignoreSceneOverride = true;
    render.environment.atmosphere.enabled = false;
    render.iblEnabled = render.volumetricLighting.enabled = render.ssaoEnabled = false;
    render.bloomEnabled = render.eyeAdaptation.enabled = render.ssrEnabled = false;
    render.bloomExposure = 1.f;
    auto camera = glm::mat4(1.f);
    auto warm = [&](int n) { for (int i = 0; i < n; ++i) SunTick(renderer,camera); };
    warm(8);
    auto [wall,card] = RayQueryTestAccess::AddTargets(renderer,scene,camera,"schedule");
    const auto pose = [&](flecs::entity entity, glm::vec3 p, glm::vec3 scale) {
        const auto m = glm::scale(glm::translate(glm::mat4(1.f),p),scale);
        entity.set<LocalTransform>({m}).set<WorldTransform>({m});
    };
    pose(wall,{0,0,-1.5f},{6,4,1});
    auto& matte = wall.get_mut<MaterialComponent>().instance.emplace();
    matte.baseColorFactor = glm::vec4(.8f,.8f,.8f,1);
    matte.roughnessFactor = 1;
    matte.metallicFactor = 0;
    wall.modified<MaterialComponent>();
    auto& red = card.get_mut<MaterialComponent>().instance.emplace();
    red.emissiveFactor = glm::vec3(1,.035f,.01f);
    red.properties.emissiveStrength = 2.f;
    red.metallicFactor = 0;
    card.modified<MaterialComponent>();
    auto move = [&](bool close) { pose(card,{close ? 0.f : 40.f,0,.1f},{1.05f,1.05f,1}); };
    move(false);
    render.giEnabled = true;
    auto& gi = render.ddgi;
    gi.enabled = gi.indirectOnly = true;
    gi.autoBounds = gi.multiBounce = gi.relocation = gi.classification = gi.adaptiveUpdates = false;
    gi.center = {0,0,-.5f};
    gi.size = {16,8,12};
    warm(8);
    RayQueryTestAccess::EnableCapture(renderer);
    const auto& stats = state.capabilities.ddgi;
    std::ofstream data(output / "response.csv");
    data << "mode,transition,frame,center_red,priority,local,waiting,placement_checks\n";
    double rise[2]{}, fall[2]{};
    for (int mode = 0; mode < 2; ++mode) {
        gi.schedule = static_cast<DdgiSchedule>(mode);
        ++state.editor.ddgiResetSequence;
        warm(48);
        Require(stats.active && stats.valid == 1536, "Missing test volume");
        std::string tag = mode ? "local" : "cyclic";
        for (bool entering : {true,false}) {
            move(entering);
            const std::string action = entering ? "enter" : "leave";
            int first = 0;
            for (int frame = 1; frame <= 96; ++frame) {
                warm(1);
                if (mode && stats.localUpdated && !first) first = frame;
                if (frame > 16 && frame % 6 != 0) continue;
                fs::path path;
                if (frame == 1 || frame == 2 || frame == 6 || frame == 12 || frame == 96)
                    path = output / (tag+"-"+action+"-"+std::to_string(frame)+".png");
                const auto patch = RayQueryTestAccess::Read(renderer,path).center.r;
                data << tag << ',' << action << ',' << frame << ',' << patch << ',' << stats.prioritized <<
                    ',' << stats.localUpdated << ',' << stats.localPending << ',' << stats.placementChecks << '\n';
                if (frame == 2) (entering ? rise : fall)[mode] = patch;
                if (frame == 96)
                    std::cout << tag << " " << action << " red@2=" << (entering ? rise : fall)[mode]
                        << " red@96=" << patch << " first local=" << first << std::endl;
            }
            Require(!mode || (first > 0 && first <= 2), "Slow local response to a teleport");
        }
    }
    data.flush();
    Require(rise[1] > rise[0] + 10 && fall[1] < fall[0] - 10 && rise[1] > 180 && fall[1] < 40,
        "Prioritization did not improve the receiver's rise and fall after two frames");
    // Verify that transient debug controls leave a sleeping atlas untouched
    // and that a pose change resumes the local walk immediately.
    gi.adaptiveUpdates = true;
    gi.convergenceThreshold = .10f;
    for (int i=0;i<300;++i) { warm(1); if (stats.sleeping) break; }
    Require(stats.sleeping && !stats.updated && !stats.localPending, "Stopped local grid did not settle");
    gi.showLocalUpdates = true;
    warm(4);
    Require(stats.sleeping && !stats.updated, "Diagnostics woke the grid");
    move(true);
    warm(1);
    Require(!stats.sleeping && stats.prioritized && stats.updated == 256, "Missing wake on local movement");
    gi.showLocalUpdates = false;
    gi.schedule = DdgiSchedule::RoundRobin;
    warm(1);
    Require(stats.fullPlacement && !stats.prioritized && !stats.localPending && stats.valid == 1536,
        "Cyclic handoff dropped cached lighting or pending placement checks");
    // The wall is uniform. Sliding it tangentially preserves the visible
    // patch and the solid angle of a small, stationary off-screen light.
    // Track actual temporal variation instead of equating faster updates to
    // more stable lighting. No readback from this test enters GPU timings.
    gi.indirectOnly = true;
    gi.adaptiveUpdates = false;
    pose(card,{0,0,.1f},{.48f,.48f,1});
    std::ofstream noise(output/"steady.csv");
    noise << "mode,frame,red,priority\n";
    for (int mode=0; mode<3; ++mode) {
        gi.schedule = mode == 2 ? DdgiSchedule::LocalPriority : DdgiSchedule::RoundRobin;
        ++state.editor.ddgiResetSequence;
        pose(wall,{0,0,-1.5f},{6,4,1});
        warm(120);
        double sum=0, squares=0, delta=0, previous=0;
        const std::string name = mode==0 ? "static" : mode==1 ? "cyclic" : "local";
        for (int i=0; i<96; ++i) {
            if (mode) pose(wall,{.05f*std::sin(i*.07f),0,-1.5f},{6,4,1});
            warm(1);
            const double redValue = RayQueryTestAccess::Read(renderer,{}).center.r;
            noise << name << ',' << i << ',' << redValue << ',' << stats.prioritized << '\n';
            sum+=redValue;
            squares+=redValue*redValue;
            if (i) delta+=std::abs(redValue-previous);
            previous=redValue;
        }
        const double mean = sum/96.;
        const double sigma = std::sqrt(std::max(0.,squares/96.-mean*mean));
        std::cout << name << " steady mean=" << mean << " sigma=" << sigma << " step=" << delta/95. << std::endl;
        Require(mean > 50 && sigma < 8 && delta/95. < 1, "Unstable indirect lighting around a stationary light");
    }
    std::cout << "PASS local response, convergence, diagnostics, wake and live handoff" << std::endl;
}


// Collect real submission timestamps with capture and resets outside the
// timed interval. CPU counters describe current work. GPU timestamps and
// placement counters are read from retired slots in the same steady run.
struct DdgiBench {
    RenderSystem& renderer;
    std::ofstream csv;
    DdgiBench(RenderSystem& r, const fs::path& path) : renderer(r), csv(path) {
        csv << "mode,round,sample,frame,frame_ms,ddgi_ms,placement_ms,trace_ms,integrate_ms,emitters_ms,"
               "composite_ms,as_ms,skin_ms,schedule_us,updated,primary,placement,priority,local,pending,wait,checks,"
               "full,scrolled,bytes,dynamic_bytes\n";
    }

    // Each pass covers exactly the same 120-frame loop in both modes.
    // Long BackToLeeds frames make runs sensitive to clock / residency
    // changes. Interleave the two modes every 30 measured frames there.
    void Compare(const std::string& name, int rounds, auto&& advance) {
        const int segments = name == "level2" ? 4 : 1;
        const int samples = 120 / segments;
        for (int round = 0; round < rounds; ++round)
            for (int part = 0; part < segments; ++part) {
                auto play = [&](int i) { advance(part * samples + i); };
                for (int order = 0; order < 2; ++order)
                    Measure(((round + part + order) & 1) != 0, round*segments + part, samples, play);
            }
    }

    void Measure(bool local, int round, int samples, auto&& advance) {
        auto& state = RayQueryTestAccess::State(renderer);
        auto& gi = state.render.ddgi;
        gi.schedule = local ? DdgiSchedule::LocalPriority : DdgiSchedule::RoundRobin;
        gi.adaptiveUpdates = false;
        gi.indirectOnly = gi.showProbes = gi.showLocalUpdates = false;
        advance(0);
        ++state.editor.ddgiResetSequence;
        for (int i = 0; i < 48; ++i) advance(i);
        const auto& stats = state.capabilities.ddgi;
        const auto& graph = renderer.GetFrameGraph();
        auto previous = graph.frame;
        std::uint32_t priority = 0;
        int n = 0;
        for (int i = 0; i < 2*samples && n < samples; ++i) {
            advance(48+i);
            if (previous == graph.frame || graph.timingState != FrameGraph::TimingState::Ready) continue;
            previous = graph.frame;
            Require(stats.active && stats.statsReady && stats.updated == 256 && stats.rayCount <= stats.updated*64 &&
                stats.placementRays <= stats.updated*52 && stats.prioritized <= 64 &&
                stats.localUpdated <= stats.updated && stats.localPending <= stats.probeCount, "DDGI sweep exceeded limits");
            Require(local || (!stats.localPending && !stats.localUpdated && !stats.prioritized),
                "Cyclic mode retained local queue");
            Require(graph.warnings.empty(), "DDGI timing frame graph warning");
            priority += stats.prioritized;
            const auto ms = [&](const char* label) {
                for (const auto& p : graph.passes) if (p.name == label) return p.gpu.milliseconds.value_or(0.);
                return 0.;
            };
            const auto placement = ms("DDGI placement"), trace = ms("DDGI trace");
            const auto integrate = ms("DDGI integrate"), emitters = ms("DDGI emitters"), composite = ms("DDGI composite");
            const double total = placement + trace + integrate + emitters + composite;
            const auto frame = graph.gpu.milliseconds.value_or(0.);
            Require(frame > 0 && placement > 0 && trace > 0 && integrate > 0 && composite > 0,
                "Incomplete DDGI timestamps");
            const ReflectionTimings rt(graph);
            csv << (local ? "local" : "cyclic") << ',' << round << ',' << n++ << ',' << previous << ',' << frame
                << ',' << total << ',' << placement << ',' << trace << ',' << integrate << ',' << emitters
                << ',' << composite << ',' << rt.builds << ',' << rt.skinning << ',' << stats.scheduleUs
                << ',' << stats.updated << ',' << stats.rayCount << ',' << stats.placementRays
                << ',' << stats.prioritized << ',' << stats.localUpdated << ',' << stats.localPending
                << ',' << stats.oldestPending << ',' << stats.placementChecks << ',' << stats.fullPlacement
                << ',' << stats.scrolled << ',' << stats.bytes << ',' << state.capabilities.rayQuery.skinnedBytes << '\n';
        }
        csv.flush();
        std::cout << (local ? "local" : "cyclic") << " samples=" << n << " priority=" << priority
            << " grids=" << stats.probeCount << " spacing=" << stats.spacing[0] << "," << stats.spacing[1]
            << "," << stats.spacing[2] << " last placement=" << stats.placementRays
            << " pending=" << stats.localPending << " full=" << stats.fullPlacement << std::endl;
        Require(n == samples && csv.good() && (!local || priority), "Missing local updates or GPU samples");
    }
};

void BenchmarkDdgi(RenderSystem& renderer, const fs::path& output, const std::string& name, auto&& advance) {
    const auto& caps = RayQueryTestAccess::State(renderer).capabilities;
    std::cout << "Timings for " << name << " samples per mode 480+240" << std::endl;
    for (bool fullHd : {false,true}) {
        if (fullHd) {
            glfwSetWindowSize(renderer.GetGLFWWindow(),1920,1080);
            // Large BackToLeeds frames can still show residency spikes
            // after two loops. Warm each mode equally before sampling.
            for (int warmup=0; warmup<(name=="level2" ? 4 : 2); ++warmup) {
                auto& gi = RayQueryTestAccess::State(renderer).render.ddgi;
                gi.schedule = (warmup&1) ? DdgiSchedule::LocalPriority : DdgiSchedule::RoundRobin;
                for (int i=0;i<120;++i) advance(i);
            }
        }
        DdgiBench test(renderer,output/(name+(fullHd ? "-1080p.csv" : "-720p.csv")));
        test.Compare(name, fullHd ? 2 : 4, advance);
        Require(caps.ddgi.active && caps.ddgi.message.empty(), "DDGI failed during timing");
        // Validate dimensions via the actual framebuffer readback after timings.
        RayQueryTestAccess::EnableCapture(renderer);
        for (int i=0;i<6;++i) advance(i);
        RayQueryTestAccess::Read(renderer,output/(name+(fullHd ? "-1080p.png" : "-720p.png")),
            fullHd ? VkExtent2D{1920,1080} : VkExtent2D{1280,720});
    }
    glfwSetWindowSize(renderer.GetGLFWWindow(),1280,720);
    for (int i=0;i<18;++i) advance(i);
}

void CheckLocalScene(RenderSystem& renderer, const fs::path& output, const std::string& id, glm::mat4 camera) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& scene = RayQueryTestAccess::Scene(renderer);
    auto& r = state.render;
    auto& gi = r.ddgi;
    auto& stats = state.capabilities.ddgi;
    std::cout << "Testing " << id << " authored DDGI=" << UsesDdgi(r) << " reflection=" << r.ssrEnabled << std::endl;
    auto tick = [&] { SunTick(renderer,camera); };
    auto warm = [&](int n) { for (int i=0;i<n;++i) tick(); };
    auto save = [&](const std::string& suffix) {
        return RayQueryTestAccess::Read(renderer,output/(id+"-"+suffix+".png"));
    };
    warm(52);
    RayQueryTestAccess::EnableCapture(renderer);
    warm(8);
    save("authored");
    gi.enabled = r.giEnabled = true;
    r.eyeAdaptation.enabled = false;
    r.contactShadows.mode = DirectionalShadowMode::Hybrid;
    gi.adaptiveUpdates = false;
    const auto original = camera;
    // The same saved view, scene and camera path are used in both modes.
    // The studio has no authored DDGI override. Only the test process opts in.
    Capture before;
    for (int mode = 0; mode < 2; ++mode) {
        gi.schedule = static_cast<DdgiSchedule>(mode);
        ++state.editor.ddgiResetSequence;
        warm(72);
        Require(stats.active && stats.updated == 256 && !stats.prioritized && !stats.localPending,
            "Unexpected static scheduling");
        auto image = save(mode ? "still-local" : "still-cyclic");
        if (!mode) before = std::move(image);
        else {
            const auto error = MeanDelta(before,image);
            std::cout << id << " stationary RGB8 MAE=" << error << std::endl;
            Require(error < 1.0, "Stationary local grid changed baseline shading");
        }
    }
    // Move a small emissive rigid panel in the actual room. No changes to
    // the authored meshes, sun, probe count, grid placement or material map.
    EngineModel model;
    auto& material = model.materials.emplace_back();
    material.fromGltf = true;
    material.metallicFactor = 0;
    material.roughnessFactor = .8f;
    material.emissiveFactor = glm::vec4(.9f,.12f,.02f,1);
    material.imported.emissiveStrength = .24f;
    auto& mesh = model.meshes.emplace_back();
    mesh.materialIndex = 0;
    mesh.positions = {{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    mesh.normals.assign(4,glm::vec3(0,0,1));
    mesh.texcoords = {{0,0},{1,0},{1,1},{0,1}};
    mesh.indices = {0,1,2,0,2,3};
    mesh.localAabbMin = {-1,-1,0}; mesh.localAabbMax = {1,1,0};
    const auto asset = RayQueryTestAccess::UploadPanel(renderer,id,std::move(model));
    scene.load_static_model(asset->model,asset->firstMesh,asset->firstMaterial,RenderLayer::Default);
    auto panel = scene.create_dynamic_entity(nullptr,asset->firstMesh,asset->firstMaterial,camera);
    panel.remove<DynamicObject>().add<StaticObject>().set<ModelAssetReference>({asset});
    auto move = [&](float x) {
        const auto pose = glm::scale(glm::translate(original,{x,-.38f,-2.3f}),glm::vec3(.31f,.55f,1.f));
        panel.set<LocalTransform>({pose}).set<WorldTransform>({pose});
    };
    move(-1.8f);
    warm(24);
    auto advance = [&](int i) { move(1.35f*std::sin(6.2831853f*(i%120)/120.f)); tick(); };
    Capture clean;
    for (int mode = 0; mode < 3; ++mode) {
        gi.schedule = mode ? DdgiSchedule::LocalPriority : DdgiSchedule::RoundRobin;
        ++state.editor.ddgiResetSequence;
        move(-1.8f);
        warm(72);
        move(.42f);
        warm(1);
        if (mode < 2) save(mode ? "move-local" : "move-cyclic");
        if (mode) {
            Require(stats.prioritized && !stats.fullPlacement && stats.valid == stats.probeCount,
                "Moved object missed local scheduling");
            gi.showLocalUpdates = mode==2;
            move(-.08f);
            tick();
            if (mode==1) clean = save("clean");
            else Require(MeanDelta(save("markers"),clean) > 0, "No marker image");
            gi.showLocalUpdates = false;
        }
    }
    // Keep the ROI well above the panel's path, on the rear wall of Main.
    // Read only indirect lighting and exclude bloom/exposure changes.
    if (id == "main") {
        std::ofstream data(output/"main-far.csv");
        data << "mode,frame,luma,mean_pixel_step\n";
        const bool bloom = r.bloomEnabled;
        r.bloomEnabled = false;
        gi.indirectOnly = true;
        for (int mode=0; mode<2; ++mode) {
            gi.schedule = static_cast<DdgiSchedule>(mode);
            ++state.editor.ddgiResetSequence;
            for (int i=0; i<120; ++i) advance(i);
            auto last = RayQueryTestAccess::Read(renderer,{});
            double meanStep = 0, peakStep = 0;
            for (int i=0; i<120; ++i) {
                advance(i);
                auto image = RayQueryTestAccess::Read(renderer,i==0 ? output/(mode ? "main-far-local.png" :
                    "main-far-cyclic.png") : fs::path{});
                double level = 0, step = 0;
                for (int y=64; y<160; ++y) for (int x=600; x<728; ++x) {
                    auto luma = [&](const Capture& frame) {
                        const auto* p = &frame.rgb[3*(y*1280 + x)];
                        return .2126*p[0] + .7152*p[1] + .0722*p[2];
                    };
                    const double value = luma(image);
                    level += value;
                    step += std::abs(value - luma(last));
                }
                level /= 128*96;
                step /= 128*96;
                meanStep += step/120;
                peakStep = std::max(peakStep,step);
                data << (mode ? "local" : "cyclic") << ',' << i << ',' << level << ',' << step << '\n';
                last = std::move(image);
            }
            std::cout << (mode ? "local" : "cyclic") << " far indirect mean step=" << meanStep
                << " largest step=" << peakStep << std::endl;
            Require(data.good() && meanStep < 3, "Unstable distant indirect lighting");
        }
        gi.indirectOnly = false;
        r.bloomEnabled = bloom;
    }
    BenchmarkDdgi(renderer,output,id,advance);
    // Exercise small non-power-of-two volumes, cap the budget, scroll the
    // near atlas, then remove the mover entirely (layout fallback).
    gi.schedule = DdgiSchedule::LocalPriority;
    gi.nearField = true;
    gi.counts = {13,7,11};
    gi.probesPerFrame = 16;
    gi.localBudget = .75f;
    gi.localRadius = 3.f;
    warm(148);
    std::uint32_t scrolled = 0;
    for (int i=0;i<100;++i) {
        camera = glm::translate(original,glm::vec3(2.1f*std::sin(i*.12f),0,0));
        advance(i);
        Require(stats.nearCount && stats.updated == 16 && stats.prioritized <= 12 && stats.rayCount <= 1024 &&
            stats.localPending <= stats.probeCount, "Near work or poll reserve exceeded");
        scrolled += stats.scrolled;
    }
    camera = original;
    panel.destruct();
    warm(1);
    Require(stats.fullPlacement && !stats.localPending, "Layout fallback lost placement checks");
    std::cout << "PASS " << id << " low-budget scroll=" << scrolled << " and layout fallback" << std::endl;
}


void CheckRiderDdgi(RenderSystem& renderer, const fs::path& output, const std::string& level,
                     const RiderReplay& ride, bool rigidOnly) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& render = state.render;
    auto& gi = render.ddgi;
    const auto& status = state.capabilities.ddgi;
    auto& scene = RayQueryTestAccess::Scene(renderer);
    Require(ride.frames.size() == 61 && ride.palette && ride.palette->size() >= 40,
        "Missing actual Bikers gameplay replay");
    render.eyeAdaptation.enabled = false;
    gi.adaptiveUpdates = false;
    auto advance = [&](int i) {
        auto k = i%120;
        if (k>60) k = 120-k;
        ride.Apply(k);
        SkinTick(renderer,ride.frames[k].camera);
    };
    auto view = [&](const std::string& label) {
        return RayQueryTestAccess::Read(renderer,output/(level+"-"+label+".png"));
    };
    auto measureRigid = [&](int rounds, int warmup) {
        render.reflections.skinned = false;
        render.contactShadows.skinned = false;
        for (int i=0; i<warmup; ++i) advance(i);
        DdgiBench plain(renderer,output/(level+"-rigid.csv"));
        plain.Compare(level, rounds, advance);
        Require(!state.capabilities.rayQuery.skinnedBytes, "DDGI requested its own animated geometry");
    };
    if (rigidOnly) {
        // Independent control without a 1080p -> 720p resource transition.
        // Avoid counting the first-time removal of the shared skin instances.
        measureRigid(8, 240);
        RayQueryTestAccess::EnableCapture(renderer);
        for (int i=0; i<6; ++i) advance(i);
        view("rigid-720p");
        std::cout << "PASS fixed 720p rigid-only replay " << level << std::endl;
        return;
    }
    Capture clean;
    for (int mode=0;mode<3;++mode) {
        gi.schedule = mode ? DdgiSchedule::LocalPriority : DdgiSchedule::RoundRobin;
        advance(0);
        ++state.editor.ddgiResetSequence;
        for (int i=0;i<72;++i) advance(i);
        gi.showLocalUpdates = mode==2;
        advance(72);
        if (mode == 2) Require(MeanDelta(view("markers"),clean) > 0, "Missing Bikers markers");
        else clean = view(mode ? "local" : "cyclic");
        Require(status.active && status.rayCount <= 16384 && status.nearCount > 0,
            "Missing Bikers near grid");
    }
    gi.showLocalUpdates = false;
    // Actual GPU skinning is shared by contact shadows and reflections.
    // DDGI itself must continue to query only the rigid prefix.
    Require(state.capabilities.rayQuery.skinnedInstances >= 2, "Rider not in shared acceleration structure");
    BenchmarkDdgi(renderer,output,level,advance);
    measureRigid(2, 0);

    // Stop in the same pose. Test steady lighting and the moving light path
    // independent of the real-time gameplay speed and camera controls.
    RayQueryTestAccess::EnableCapture(renderer);
    gi.schedule = DdgiSchedule::LocalPriority;
    gi.adaptiveUpdates = true;
    for (int i=0;i<48;++i) advance(30);
    Require(!status.localPending && !status.placementRays && !status.localUpdated,
        "Stationary bike retained moving probe work");
    auto lamp = scene.find_entity("Bike_0::headlight");
    Require(IsEntityAlive(lamp) && lamp.has<LightComponent>(), "No live headlamp");
    const auto savedLight = lamp.get<LightComponent>();
    auto off = savedLight;
    off.intensity = 0.f;
    lamp.set<LightComponent>(off);
    for (int i=0;i<18;++i) advance(30);
    view("lamp-off");
    lamp.set<LightComponent>(savedLight);
    for (int i=0;i<18;++i) advance(30);
    view("lamp-on");

    // Substantial horizontal camera travel without moving the underlying
    // geometry retires near cells, not the fixed atlas.
    std::uint32_t retired = 0;
    for (int i = 0; i < 80; ++i) {
        auto camera = ride.frames[30].camera;
        camera[3].z += (40-std::abs(i-40))*.55f;
        SkinTick(renderer,camera);
        retired += status.scrolled;
        Require(status.valid >= 1536 && !status.fullPlacement && !status.localPending, "Scrolling reset fixed probes");
    }
    Require(retired > 0, "Street camera did not scroll the near grid");
    std::cout << "PASS " << level << " rider replay, rigid-only budget, stopped bike, headlight, scrolled="
        << retired << std::endl;
}

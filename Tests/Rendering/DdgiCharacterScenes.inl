// Repeatable pose stress in each real Sponza level. The same Bikers mesh
// and palette are used across levels. The game tests below use recorded IK.
struct SponzaRider {
    RiderReplay parts;
    std::vector<glm::mat4> bind;
    glm::vec3 shoulders[2]{};
    glm::mat4 origin{1};

    SponzaRider(RenderSystem& renderer, const std::string& path, glm::mat4 root) : origin(root) {
        const auto owner = renderer.load_animated_model(path.c_str());
        Require(IsEntityAlive(owner) && owner.has<SkinComponent>(), "Cannot load test rider");
        auto& scene = RayQueryTestAccess::Scene(renderer);
        const auto& skin = owner.get<SkinComponent>();
        const auto instance = skin.instance;
        parts.palette = &instance->palettes.at(skin.skinIndex);
        scene.get_world().each([&](flecs::entity e, const SkinComponent& component) {
            if (component.instance==instance) parts.rider.push_back(e);
        });
        bind = *parts.palette;
        Require(bind.size()==49 && parts.rider.size()==2, "Unexpected rider topology");
        for (int i=0;i<2;++i) {
            const auto node = instance->asset->skins.at(skin.skinIndex).joints.at(i?24:8);
            shoulders[i] = instance->globals.at(node)[3];
        }
        const auto [lo,hi] = parts.Bounds(renderer);
        Require(hi.y>lo.y, "Degenerate rider height");
        origin = glm::translate(glm::scale(origin,glm::vec3(1.9f/(hi.y-lo.y))),
            glm::vec3(-.5f*(lo.x+hi.x),-lo.y,-.5f*(lo.z+hi.z)));
    }

    void Pose(float x, float phase) const {
        const auto root = glm::translate(glm::mat4(1),glm::normalize(glm::vec3(origin[0]))*x)*origin;
        for (auto e : parts.rider) e.set<WorldTransform>({root});
        for (int arm=0;arm<2;++arm) {
            const auto p = shoulders[arm];
            const auto tilt = (.72f + .48f*std::sin(phase+3.14159f*arm)) * (p.x>0.f ? -1.f:1.f);
            const auto rotation = glm::rotate(glm::translate(glm::mat4(1),p),tilt,glm::vec3(0,0,1));
            const auto delta = glm::translate(rotation,-p);
            for (int i=arm?24:8;i<(arm?39:23);++i) (*parts.palette)[i] = delta * bind[i];
        }
    }
};

// Keep the real character mesh and materials, but isolate a single light
// path so even a small on-screen silhouette has a measurable reference.
// The first camera sees only the receiver. A side view shows the rider.
void CheckRiderLight(RenderSystem& renderer, SceneManager& scene, const fs::path& output, const std::string& path) {
    ConfigureCharacterLighting(renderer);
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    auto& gi = r.ddgi;
    r.giEnabled = gi.enabled = gi.indirectOnly = true;
    gi.multiBounce = gi.adaptiveUpdates = gi.nearField = false;
    gi.autoBounds = gi.relocation = gi.classification = true;
    gi.schedule = DdgiSchedule::LocalPriority;
    gi.fastResponse = true;
    const auto rear = glm::translate(glm::mat4(1),glm::vec3(0,0,-.68f));
    const auto side = glm::inverse(glm::lookAt(glm::vec3(-2.15f,.16f,.54f),
        glm::vec3(.15f,-.12f,-.36f),glm::vec3(0,1,0)));
    // Fit the static grid to the five actual room faces. Oversized
    // planes would position samples outside the walls and darken corners.
    const glm::vec3 lo{-4,-1.17f,-1.5f}, hi{2,1.35f,.95f};
    const auto center = (lo+hi)*.5f, extent = (hi-lo)*.5f;
    auto face = [&](const char* name, bool front, glm::vec3 p, glm::vec3 size, glm::mat4 basis=glm::mat4(1)) {
        PlacePanel(PosePanel(renderer,scene,name,false,false,front),p,size,basis);
    };
    const auto horizontal = glm::rotate(glm::mat4(1),-1.5707963f,{1,0,0});
    face("near-wall",true,{center.x,center.y,lo.z},{extent.x,extent.y,1});
    face("far-wall",false,{center.x,center.y,hi.z},{extent.x,extent.y,1});
    face("floor",true,{center.x,-center.z,lo.y},{extent.x,extent.z,1},horizontal);
    face("ceiling",false,{center.x,-center.z,hi.y},{extent.x,extent.z,1},horizontal);
    face("end-wall",true,{center.z,center.y,-hi.x},{extent.z,extent.y,1},
        glm::rotate(glm::mat4(1),-1.5707963f,{0,1,0}));
    scene.create_light_entity("TorsoLight",LightType::Point,{1,1,1},4.f,
        glm::translate(glm::mat4(1),{0,0,-.37f}),8);
    SponzaRider actor(renderer,path,glm::translate(glm::mat4(1),{0,-1.16f,0}));
    scene.Update(0.f);
    RayQueryTestAccess::EnableCapture(renderer);
    auto frame = [&](int i) {
        actor.Pose(i==3 ? 2.5f : 0.f,1.7f);
        SkinTick(renderer,rear);
    };
    double mean[4]{};
    for (int i : {0,1,3,2}) {
        const auto mode = characterModes[i==3 ? 1 : i];
        mode.Set(r);
        const std::string id = i==3 ? "cleared" : mode.name;
        // Run the exit immediately after the occluded sample, retaining
        // the original probes and history. Only the rider moves.
        if (i!=3) ++state.editor.ddgiResetSequence;
        frame(i);
        const auto& c = state.capabilities;
        if (i==3) Require(!c.ddgi.fullPlacement && c.ddgi.skinnedUpdated && !c.ddgi.placementChecks,
            "Moving a real rider did not update the previous footprint");
        for (int j=1;j<96;++j) frame(i);
        Require(c.ddgi.active && !c.reflections.active && !c.contactShadows.active &&
            c.ddgi.skinnedDraws==(i ? 2u:0u) && c.rayQuery.skinnedTriangles==(i ? 35858u:0u),
            "Rider booth did not isolate the DDGI request");
        mean[i] = RayQueryTestAccess::Read(renderer,output/("rider-receiver-"+id+".png")).center.r;
        SkinTick(renderer,side);
        RayQueryTestAccess::Read(renderer,output/("rider-side-"+id+".png"));
    }
    std::cout << "Rider receiver rigid / shadow / bounce / clear " << mean[0] << " / " << mean[1] <<
        " / " << mean[2] << " / " << mean[3] << std::endl;
    Require(mean[0]>mean[1]+10 && std::abs(mean[3]-mean[0])<10,
        "Real off-screen rider did not block and restore indirect light");
}

void CheckPoseAdmission(RenderSystem& renderer, const fs::path& output, const std::string& id, auto&& tick) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    auto& gi = r.ddgi;
    const auto& s = state.capabilities.ddgi;
    const auto& rays = state.capabilities.rayQuery;
    auto warm = [&](int n) { for (int i=0;i<n;++i) tick(); };
    gi.schedule = DdgiSchedule::LocalPriority;
    gi.adaptiveUpdates = false;
    gi.probesPerFrame = 256;
    gi.raysPerProbe = 64;
    r.reflections.skinnedBudget = 64000;
    characterModes[2].Set(r);
    warm(72);
    CheckCharacterBudget(state.capabilities,characterModes[2]);
    const auto revision = rays.rigidRevision;
    const auto source = RayQueryTestAccess::Surfaces(renderer);
    const auto rigid = RayQueryTestAccess::Rigid(renderer);
    const auto first = source.batches.size()-source.skinnedCount;
    Require(first == rigid.batches.size() && source.meshes!=rigid.meshes &&
        std::equal(rigid.batches.begin(),rigid.batches.end(),source.batches.begin()), "Inconsistent rigid prefix");
    for (auto* part : source.batches.subspan(first)) {
        Require(part->isSkinned && part->boneCount, "Invalid rider table record");
        CheckPoseEnvelope(RayQueryTestAccess::Mesh(renderer,part->meshIndex),part->transform,
            source.bones.subspan(part->boneBaseIndex,part->boneCount));
    }
    const auto emitters = s.emitterCount;
    const auto parts = s.skinnedDraws;
    r.reflections.skinnedBudget = 1000;
    tick();
    std::cout << id << " budget exit draws/skips=" << rays.skinnedInstances << "/" << rays.skippedSkins
        << " changed=" << s.skinnedChanged << " probes=" << s.skinnedUpdated << " pending=" << s.localPending
        << " placement=" << s.fullPlacement << "/" << s.placementChecks << " revision=" << revision
        << "/" << rays.rigidRevision << std::endl;
    Require(!rays.skinnedInstances && rays.skippedSkins>=parts && !s.skinnedDraws &&
        s.skinnedChanged && s.skinnedUpdated && !s.fullPlacement && !s.placementChecks &&
        rays.rigidRevision==revision, "Budget exit left a partial rider or stale irradiance");
    warm(12);
    Require(!rays.skinnedBytes && s.emitterCount==emitters && !s.localPending, "Old flight slot or emitter leak");
    r.reflections.skinnedBudget = 64000;
    tick();
    Require(s.skinnedUpdated && s.skinnedDraws==parts && rays.rigidRevision==revision &&
        rays.tlasUploadBytes==rays.instanceCount*sizeof(VkAccelerationStructureInstanceKHR),
        "Rider did not return after budget increase");
    warm(18);
    Require(!s.fullPlacement && !s.placementRays && !s.localPending && !s.skinnedChanged && !rays.tlasUploadBytes,
        "Stationary pose kept dirtying placement or lighting");
    const auto bytes = rays.skinnedBytes;
    r.rayAlphaTest = true;
    warm(24);
    std::cout << id << " skin bytes before/after alpha=" << bytes << "/" << rays.skinnedBytes
        << " alpha status=" << rays.cutoutMessage << std::endl;
    Require(rays.cutoutMessage.empty() && rays.skinnedBytes==bytes, "Alpha forked the skin allocation");
    const auto shared = rays.skinnedBytes;
    r.reflections.skinned = r.contactShadows.skinned = true;
    warm(12);
    Require(rays.skinnedBytes==shared && rays.rigidRevision==revision && s.skinnedDraws==parts &&
        s.emitterCount==emitters, "Shared consumers duplicated geometry or changed emitter index");
    std::cout << id << " poses=" << parts << " triangles=" << rays.skinnedTriangles << " dynamic=" << shared
        << " cutouts=" << rays.cutoutInstances << " alpha maps=" << rays.cutoutMaps << " bytes=" << rays.cutoutBytes
        << " static emitters=" << emitters << std::endl;
    RayQueryTestAccess::Read(renderer,output/(id+"-shared.png"));
    // No second multiplication of the direct-only contact mask into GI.
    gi.indirectOnly = true;
    auto indirect = [&](DirectionalShadowMode mode) {
        r.contactShadows.mode = mode;
        ++state.editor.ddgiResetSequence;
        warm(48);
        return RayQueryTestAccess::Read(renderer,{});
    };
    const auto reference = indirect(DirectionalShadowMode::Cascades);
    const auto active = indirect(DirectionalShadowMode::Hybrid);
    const auto error = MeanDelta(reference,active);
    std::cout << id << " contacts, matched indirect MAE=" << error << std::endl;
    Require(error<.15, "Sun contact mask altered indirect lighting");
    gi.indirectOnly = false;
}

double FarStep(const Capture& a, const Capture& b, const std::string& id) {
    // The upper-left of the studio is sky, so use the material stand.
    const int x0 = id=="pbr-studio" ? 415 : 160;
    const int y0 = id=="pbr-studio" ? 190 : 160;
    double total = 0;
    for (int y=y0;y<y0+96;++y) for (int x=x0;x<x0+128;++x) {
        const auto k = 3*(1280*y+x);
        total += std::abs(.2126*(int(a.rgb[k])-b.rgb[k])+.7152*(int(a.rgb[k+1])-b.rgb[k+1])+
                         .0722*(int(a.rgb[k+2])-b.rgb[k+2]));
    }
    return total/(128*96);
}

void CaptureCharacterModes(RenderSystem& renderer, const fs::path& output, const std::string& id,
                           auto&& pose) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    auto& gi = r.ddgi;
    const auto& s = state.capabilities.ddgi;
    const auto& rays = state.capabilities.rayQuery;
    std::ofstream quality(output/(id+"-stability.csv"));
    quality << "mode,frame,far_luma,poses,local,priority,pending,wait,primary,placement,checks,scrolled\n";
    Capture reference;
    const auto debug = gi.indirectOnly;
    const bool fast = gi.fastResponse;
    for (int m : {0,1,2,5,6}) {
        const auto mode = characterModes[m];
        mode.Set(r);
        const std::string name = id+"-"+mode.name;
        gi.indirectOnly = false;
        gi.fastResponse = fast;
        ++state.editor.ddgiResetSequence;
        for (int i=0;i<96;++i) pose(30);
        Require(s.active && s.updated==256 && !s.sleeping && rays.cutoutMessage.empty(), "Missing DDGI comparison");
        RayQueryTestAccess::Read(renderer, output/(name+".png"));
        gi.indirectOnly = true;
        pose(30);
        auto prior = RayQueryTestAccess::Read(renderer,output/(name+"-indirect.png"));
        if (!m) reference = prior;
        double sum = 0, worst = 0;
        const auto diff = MeanDelta(reference,prior);
        bool moved = false;
        const int frames = id=="main" ? 120 : 24;
        for (int i=0;i<frames;++i) {
            pose(31+i);
            auto now = RayQueryTestAccess::Read(renderer,{});
            const auto delta = FarStep(now,prior,id);
            sum += delta;
            worst = std::max(worst,delta);
            prior = std::move(now);
            moved |= s.skinnedUpdated!=0;
            quality << mode.name << ',' << i << ',' << delta << ',' << s.skinnedUpdated << ',' << s.localUpdated
                << ',' << s.prioritized << ',' << s.localPending << ',' << s.oldestPending << ',' << s.rayCount << ','
                << s.placementRays << ',' << s.placementChecks << ',' << s.scrolled << '\n';
            Require(s.rayCount<=16384 && !s.skinnedFallback, "Invalid pose coverage");
        }
        Require(mode.shadows==moved, "Moving character did not tag probes");
        std::cout << name << " fast=" << fast << " indirect MAE=" << diff << " fixed camera patch luma "
            << sum/frames << " max=" << worst << std::endl;
    }
    gi.indirectOnly = debug;
}

void CheckCharacterRest(RenderSystem& renderer, const fs::path& output, const std::string& id,
                        auto&& pose, bool useSceneThreshold) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& gi = state.render.ddgi;
    const auto& s = state.capabilities.ddgi;
    const auto& graph = renderer.GetFrameGraph();
    const auto threshold = gi.convergenceThreshold;
    std::ofstream idle(output/(id+"-idle.csv"));
    idle << "mode,frame,sleeping,updated,placement,pending,drift,frame_ms\n";
    for (int mode : {0,2}) {
        characterModes[mode].Set(state.render);
        gi.adaptiveUpdates = true;
        // Match the Phase 9 stress test in the benchmark. The separate
        // functional run also covers each scene's authored tolerance.
        gi.convergenceThreshold = useSceneThreshold ? threshold : DdgiSettings::kMaxConvergence;
        ++state.editor.ddgiResetSequence;
        int first = 0;
        for (int i=1;i<=540;++i) {
            pose(30);
            if (s.sleeping) {
                Require(!s.updated && !s.localPending && !s.placementRays && !HasPass(graph,"DDGI trace"),
                    "Sleeping volume continued to issue probe work");
                if (!first) first = i;
            }
            if (i==120) Require(!s.localPending && !s.skinnedChanged && !s.placementRays, "Idle rider not stationary");
            idle << characterModes[mode].name << ',' << i << ',' << s.sleeping << ',' << s.updated << ','
                 << s.placementRays << ',' << s.localPending << ',' << s.drift << ','
                 << graph.gpu.milliseconds.value_or(0.) << '\n';
            if (first && i>=first+72) break;
        }
        Require(first && s.sleeping && !s.localPending, "Idle probe volume never settled");
        std::cout << id << " " << characterModes[mode].name << " idle sleep frame=" << first
            << " drift=" << s.drift << " pending=" << s.localPending
            << " threshold=" << gi.convergenceThreshold << std::endl;
        pose(45);
        if (mode) Require(!s.sleeping && s.updated && s.skinnedChanged && s.skinnedUpdated,
            "Probe volume missed the next motion");
        else Require(!s.skinnedChanged && !s.skinnedUpdated, "Rigid DDGI received animation work");
    }
    gi.convergenceThreshold = threshold;
    gi.adaptiveUpdates = false;
}

void CheckCharacterSponza(RenderSystem& renderer, const fs::path& output, const std::string& id,
                           glm::mat4 authored, const std::string& path, bool timings) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    auto& gi = r.ddgi;
    const auto& s = state.capabilities.ddgi;
    const auto& rays = state.capabilities.rayQuery;
    std::cout << id << " saved DDGI=" << UsesDdgi(r) << " fast=" << gi.fastResponse << std::endl;
    for (int i=0;i<56;++i) SunTick(renderer,authored);
    RayQueryTestAccess::EnableCapture(renderer);
    for (int i=0;i<6;++i) SunTick(renderer,authored);
    RayQueryTestAccess::Read(renderer,output/(id+"-authored.png"));
    r.giEnabled = gi.enabled = true;
    r.eyeAdaptation.enabled = gi.adaptiveUpdates = false;
    gi.schedule = DdgiSchedule::LocalPriority;
    r.contactShadows.mode = DirectionalShadowMode::Hybrid;
    r.ssrEnabled = true;
    r.reflections.mode = ReflectionMode::Hybrid;
    r.reflections.technique = ReflectionTechnique::Ggx;
    // The saved level alone has no rider. Enabling character support must
    // neither create a skin pass nor perturb its rigid materials.
    Capture baseline;
    for (int mode : {0,2,6}) {
        characterModes[mode].Set(r);
        ++state.editor.ddgiResetSequence;
        for (int i=0;i<96;++i) SunTick(renderer,authored);
        Require(!rays.skinnedBytes && !s.skinnedDraws && !s.localPending && s.active && rays.cutoutMessage.empty(),
            "Empty rig created animation work");
        const auto still = RayQueryTestAccess::Read(renderer,output/(id+"-static-"+characterModes[mode].name+".png"));
        if (mode==0) baseline = still;
        else std::cout << id << " empty rig " << mode << " MAE=" << MeanDelta(baseline,still)
            << " masked=" << rays.cutoutInstances << std::endl;
        if (mode==2) Require(MeanDelta(baseline,still)<1, "Enabling an empty rig changed the static level");
    }
    const bool hall = id=="main", studio = id=="pbr-studio";
    const auto foot = hall ? glm::vec3(-5.f,0,-.6f) : studio ? glm::vec3(-1.1f,-.95f,-1.4f) : glm::vec3(2.54f,.4f,-15.8f);
    const auto eye = hall ? glm::vec3(-9.3f,1.65f,-.5f) : studio ? glm::vec3(-.6f,1.25f,2.9f) : glm::vec3(-.8f,2.1f,-11.5f);
    const auto view = glm::inverse(glm::lookAt(eye,foot+glm::vec3(0,studio?1.55f:1.f,0),glm::vec3(0,1,0)));
    auto root = glm::translate(glm::mat4(1),foot);
    if (!studio) root = glm::rotate(root,hall?-1.5707963f:-.66f,glm::vec3(0,1,0));
    SponzaRider actor(renderer,path,root);
    auto pose = [&](int i) {
        const float phase = 6.2831853f*(i%120)/120.f;
        actor.Pose(1.15f*std::cos(phase),phase);
        SkinTick(renderer,view);
    };
    CheckPoseAdmission(renderer,output,id,[&]{pose(30);});
    CaptureCharacterModes(renderer,output,id,pose);
    gi.fastResponse = true;
    // Bone motion with a fixed root, then teleport across the same room.
    for (int i=0;i<36;++i) pose(30);
    const auto revision = rays.rigidRevision;
    actor.Pose(0.f,4.f);
    SkinTick(renderer,view);
    Require(s.skinnedUpdated && !s.fullPlacement && !s.placementChecks && rays.rigidRevision==revision,
        "Stationary-root animation disturbed rigid placement");
    Require(rays.tlasUploadBytes==rays.skinnedInstances*sizeof(VkAccelerationStructureInstanceKHR),
        "Deformation re-uploaded the rigid prefix");
    actor.Pose(-4.f,4.f);
    SkinTick(renderer,view);
    Require(s.skinnedUpdated && !s.fullPlacement && !s.placementChecks && rays.rigidRevision==revision,
        "Teleport failed to update light at its endpoints");
    if (id=="color-room") {
        CaptureCharacterModes(renderer,output,id+"-fast",pose);
        auto& scene = RayQueryTestAccess::Scene(renderer);
        flecs::entity roof, white;
        scene.get_world().each([&](flecs::entity e, const SceneEntityIdentity& identity) {
            if (identity.value=="ceiling") roof = e;
            if (identity.value=="wall-white") white = e;
        });
        Require(IsEntityAlive(roof) && IsEntityAlive(white), "Missing Color Room roof or wall");
        const auto originalRoof = roof.get<WorldTransform>();
        const auto originalWall = white.get<WorldTransform>();
        const auto saved = gi;
        gi.skyMode = DdgiSkyMode::Ddgi;
        gi.skyOcclusion = true;
        gi.skyContribution = 1;
        auto sky = [&](const char* label) {
            for (int i=0;i<96;++i) pose(30);
            return RayQueryTestAccess::Read(renderer,output/(id+"-"+label+".png"));
        };
        // Measure a settled closed reference and recovery separately
        // from the first update after the rigid roof returns.
        for (int i=0;i<192;++i) pose(30);
        const auto closed = sky("closed");
        auto lifted = originalRoof;
        lifted.matrix[3].x += 100.f;
        roof.set<WorldTransform>(lifted);
        const auto open = sky("open");
        roof.set<WorldTransform>(originalRoof);
        const auto early = sky("restored-96");
        for (int i=0;i<96;++i) pose(30);
        const auto restored = sky("restored");
        std::cout << "Roof sky MAE=" << MeanDelta(closed,open) << " after 96=" << MeanDelta(closed,early)
            << " after 288=" << MeanDelta(closed,restored) << std::endl;
        Require(MeanDelta(closed,open)>4*MeanDelta(closed,restored), "Ceiling failed to re-occlude sky");
        auto moved = originalWall;
        moved.matrix[3].x -= 3.f;
        white.set<WorldTransform>(moved);
        pose(31);
        Require(s.placementChecks && s.skinnedUpdated, "Rigid and skinned tasks did not coexist");
        white.set<WorldTransform>(originalWall);
        gi = saved;
    }
    CheckCharacterRest(renderer,output,id,pose,!timings);
    if (timings) TimeCharacters(renderer,output,id,pose);
    std::cout << "PASS character GI " << id << std::endl;
}

void CheckCharacterRide(RenderSystem& renderer, const fs::path& output, const std::string& id,
                        const RiderReplay& ride, bool timings, CharacterReplaySettings replay) {
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    auto& gi = r.ddgi;
    const auto& s = state.capabilities.ddgi;
    const auto& rays = state.capabilities.rayQuery;
    Require(ride.frames.size()==61 && ride.palette && ride.palette->size()==49, "No live rider recording");
    r.eyeAdaptation.enabled = false;
    auto pose = [&](int i) {
        auto k = i%120;
        if (k>60) k = 120-k;
        ride.Apply(k);
        SkinTick(renderer,ride.frames[k].camera);
    };
    if (replay.height) {
        // Supplemental measurement from native gameplay without a viewport
        // resize or the functional suite's readbacks and streaming stress.
        TimeCharacters(renderer,output,id,pose,replay);
        return;
    }
    auto tick = [&] { pose(30); };
    CheckPoseAdmission(renderer,output,id,tick);
    // Entire recorded skeleton, including the endpoints of the pedal cycle,
    // must fit our analytic envelope. Test each uploaded material section.
    for (size_t i=0;i<ride.frames.size();i+=5) {
        ride.Apply(i);
        for (const auto& e : ride.rider)
            CheckPoseEnvelope(RayQueryTestAccess::Mesh(renderer,e.get<MeshComponent>().meshIndex),
                e.get<WorldTransform>().matrix,*ride.palette);
    }
    // Keep screen coordinates registered for the temporal measurements.
    // Timings below replay the moving camera with the very same skeleton.
    CaptureCharacterModes(renderer,output,id,[&](int i) {
        ride.Apply(i);
        SkinTick(renderer,ride.frames[30].camera);
    });
    gi.fastResponse = true;
    CheckCharacterRest(renderer,output,id,pose,!timings);
    auto& scene = RayQueryTestAccess::Scene(renderer);
    auto lamp = scene.find_entity("Bike_0::headlight");
    Require(IsEntityAlive(lamp) && lamp.has<LightComponent>(), "Missing headlamp");
    const auto light = lamp.get<LightComponent>();
    auto off = light;
    off.intensity = 0;
    for (bool on : {false,true}) {
        lamp.set<LightComponent>(on?light:off);
        for (int i=0;i<36;++i) tick();
        RayQueryTestAccess::Read(renderer,output/(id+(on?"-on.png":"-off.png")));
    }
    const auto revision = rays.rigidRevision;
    unsigned scrolled = 0;
    gi.probesPerFrame = 16;
    gi.localBudget = .75f;
    for (int i=0;i<100;++i) {
        auto camera = ride.frames[30].camera;
        camera[3].z += (50-std::abs(i-50))*.6f;
        *ride.palette = ride.frames[i%61].bones;
        const auto cursor = s.fixedCursor;
        SkinTick(renderer,camera);
        scrolled += s.scrolled;
        Require(s.active && s.nearCount && s.updated==16 && s.fixedCursor!=cursor && !s.fullPlacement &&
            s.valid>=1536 && s.prioritized<=12 && s.localPending<=s.probeCount && rays.rigidRevision==revision,
            "Low-budget walk stalled or moving limb reset fixed grid");
    }
    Require(scrolled>0,"No close-range probe cells recycled");
    gi.probesPerFrame = 256;
    gi.localBudget = .25f;
    for (int i=0;i<56;++i) tick();
    Require(!s.localPending && !s.placementRays && !s.skinnedUpdated, "Stopped rider left persistent probe work");
    std::cout << id << " rolled cells=" << scrolled << std::endl;
    if (timings) TimeCharacters(renderer,output,id,pose);
    std::cout << "PASS live rider GI " << id << std::endl;
}

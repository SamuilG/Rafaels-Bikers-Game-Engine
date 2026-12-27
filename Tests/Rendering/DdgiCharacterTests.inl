// Phase 9.1 through 10. All assets and overrides are test-process only.
// The image oracle uses the rendered viewport; the CPU oracle checks the
// same packed joint stream against a brute-force skin of every vertex.
void CheckPoseEnvelope(const EngineMesh& mesh, const glm::mat4& root, std::span<const glm::mat4> palette) {
    engine::ddgi::PoseBounds bound;
    const auto b = bound.Evaluate(mesh, 1, root, palette);
    Require(b.Valid(), "Invalid pose bounds");
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
        glm::vec4 p(0);
        for (int j = 0; j < 4; ++j) {
            const auto index = std::min(size_t(mesh.jointIndices[i][j]), palette.size()-1);
            p += mesh.jointWeights[i][j] * (palette[index] * glm::vec4(mesh.positions[i],1.f));
        }
        p.w = 1.f;
        const auto d = glm::abs(glm::vec3(root*p) - b.center);
        Require(glm::all(glm::lessThanEqual(d, b.halfExtent + .001f)), "Vertex escaped joint bounds");
    }
}

void CheckCharacterQueue() {
    engine::RayInstanceUpdates pages;
    pages.Reset(131);
    pages.Mark(0, 5);
    pages.Mark(127, 6);
    pages.Mark(130, 7);
    const auto old = pages.Since(4), middle = pages.Since(5), recent = pages.Since(6);
    Require(old.size==1 && old.writes[0].first==0 && old.writes[0].count==131 &&
        middle.size==1 && middle.writes[0].first==64 && middle.writes[0].count==67 &&
        recent.size==1 && recent.writes[0].first==128 && recent.writes[0].count==3 && !pages.Since(7).size,
        "Rigid page coverage lost a submission or overran the clipped final page");
    pages.Reset(1101);
    for (int i=0;i<9;++i) pages.Mark(128*i,8);
    const auto scattered = pages.Since(7);
    Require(scattered.size==1 && !scattered.writes[0].first && scattered.writes[0].count==1101,
        "Scattered motion exceeded the TLAS upload range limit");

    using Queue = engine::ddgi::LocalQueue;
    const engine::ddgi::LayerMapping grid{{0,0,0},{1,1,1},{11,11,11},{0,0,0},{1,0},true};
    constexpr std::uint32_t n = 11*11*11;
    const auto point = [](float x) { return RenderBounds{{x,5,5},{.01f,.01f,.01f}}; };
    const auto id = [](int x) { return x+11*(5+11*5); };
    Queue q;
    q.Reset(n);
    std::uint32_t left = 16384;
    // The pose at X=8 and the wall at X=5 share a lighting request,
    // outside the wall's placement footprint. X=5 needs both surveys.
    Require(q.Mark(grid,point(5),3.f,left) && q.Mark(grid,point(5),.5f,left,true) &&
        q.Mark(grid,point(8),.5f,left,true,true) && q.Mark(grid,point(8),.5f,left,true,true) &&
        q.Mark(grid,point(10),.5f,left,true), "Cannot queue overlapping pose bounds");
    std::vector<std::uint8_t> phase(n,1);
    std::uint32_t valid=n, cursor=0;
    std::vector<std::uint32_t> tasks(n);
    DdgiStatus stats{};
    q.Schedule(phase,valid,cursor,n,.5f,0,[](auto i) { return i; },
        [&](auto,auto task) { tasks[task&65535u] = task; },stats,true);
    constexpr auto flags = Queue::kRigid | Queue::kCheck | Queue::kSkin | Queue::kSkinSurface;
    Require((tasks[id(5)]&flags)==(Queue::kRigid|Queue::kCheck|Queue::kSkin) &&
        (tasks[id(8)]&flags)==(Queue::kRigid|Queue::kSkin|Queue::kSkinSurface) &&
        (tasks[id(10)]&flags)==Queue::kSkin && stats.skinnedUpdated==3 && !stats.localPending,
        "Overlapping requests lost the rigid, placement or skin flag");
    q.Reset(n,true);
    Require(q.Mark(grid,point(8),.5f,left,true,true) && q.HasTags() &&
        q.ConsumeTag(id(8),stats)==(Queue::kSkin|Queue::kSkinSurface) &&
        !q.HasTags() && !q.ConsumeTag(id(8),stats), "Cyclic response tag did not expire");
    Require(q.Mark(grid,point(8),.5f,left,true), "Failed to tag near cell");
    phase[id(8)] = 0;
    q.Scroll(phase);
    left = 1;
    Require(!q.HasTags() && !q.ConsumeTag(id(8),stats) && !q.Mark(grid,point(3),4.f,left,true) &&
        !q.Mark(grid,{},1.f,left,true) && !q.HasTags(), "Recycled or over-budget pose retained a tag");

    EngineMesh mesh;
    mesh.positions = {{-2,0,1},{1,0,-1},{0,1,1}};
    mesh.jointIndices.assign(3,glm::uvec4(0,1,0,0));
    mesh.jointWeights = {{.6f,.45f,0,0},{0,0,0,0},{.3f,.69f,0,0}};
    const glm::mat4 transforms[]{glm::translate(glm::mat4(1),glm::vec3(3,-3,5)),
        glm::rotate(glm::mat4(1),1.2f,glm::vec3(0,0,1))};
    const auto root = glm::scale(glm::rotate(glm::mat4(1),-.5f,glm::vec3(0,1,0)),glm::vec3(-1,2,.6f));
    CheckPoseEnvelope(mesh,root,transforms);
    mesh.jointWeights[0].x = -1;
    Require(!engine::ddgi::PoseBounds{}.Evaluate(mesh,1,root,transforms).Valid(), "Unsafe influence accepted");
    std::cout << "PASS overlapping tasks, recycled tags, endpoint cap and weighted joint bounds" << std::endl;
}

flecs::entity PosePanel(RenderSystem& renderer, SceneManager& scene, const std::string& name,
                        bool animated, bool mask, bool front, bool colorMap = false, bool constantMask = false) {
    EngineModel model;
    auto& m = model.materials.emplace_back();
    m.fromGltf = true;
    m.alphaMasked = mask || constantMask;
    m.metallicFactor = 0;
    m.roughnessFactor = 1;
    m.baseColorFactor = glm::vec4(.85f,.85f,.85f,1.f);
    if (mask || colorMap) {
        auto& t = model.textures.emplace_back();
        // An odd, non-square map with offset UVs catches byte addressing,
        // tiling and V/U transposition bugs. The central opening has a
        // second, narrower slot to the right.
        t.width = 93; t.height = 57; t.space = ETextureSpace::srgb;
        t.pixels.resize(4*t.width*t.height);
        for (int y=0; y<t.height; ++y) for (int x=0; x<t.width; ++x) {
            const bool open = (std::abs(x-46)<18 && std::abs(y-28)<21) || (x>77 && x<84);
            const auto k = 4*(y*t.width+x);
            t.pixels[k] = 255;
            t.pixels[k+1] = colorMap ? 12 : 255;
            t.pixels[k+2] = colorMap ? 4 : 255;
            t.pixels[k+3] = mask && open ? 0 : 255;
        }
        m.baseColorTexture = 0;
        if (mask) m.alphaMaskTexture = 0;
        if (colorMap) m.emissiveTexture = 0;
    }
    auto& mesh = model.meshes.emplace_back();
    mesh.positions = {{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    mesh.normals.assign(4,glm::vec3(0,0,front ? 1.f : -1.f));
    mesh.texcoords = {{-1,1},{0,1},{0,2},{-1,2}};
    mesh.indices = front ? std::vector<uint32_t>{0,1,2,0,2,3} : std::vector<uint32_t>{0,2,1,0,3,2};
    mesh.localAabbMin = {-1,-1,0};
    mesh.localAabbMax = {1,1,0};
    if (animated) {
        mesh.isSkinned = true;
        mesh.jointIndices.assign(4,glm::uvec4(0,1,0,0));
        mesh.jointWeights = {{1,0,0,0},{.8f,.2f,0,0},{0,1,0,0},{.3f,.7f,0,0}};
    }
    const auto asset = RayQueryTestAccess::UploadPanel(renderer,"character-"+name,std::move(model));
    scene.load_static_model(asset->model,asset->firstMesh,asset->firstMaterial,RenderLayer::Default);
    auto e = scene.create_dynamic_entity(nullptr,asset->firstMesh,asset->firstMaterial,glm::mat4(1.f));
    e.remove<DynamicObject>().add<StaticObject>().set<ModelAssetReference>({asset});
    if (animated) e.set<SkinComponent>({-1,{glm::mat4(1),glm::mat4(1)},{}});
    return e;
}

void PlacePanel(flecs::entity e, glm::vec3 p, glm::vec3 size, const glm::mat4& frame = glm::mat4(1.f)) {
    const auto m = glm::scale(glm::translate(frame,p),size);
    e.set<LocalTransform>({m}).set<WorldTransform>({m});
}

void BendPanel(flecs::entity e, float x, float tip = 0.f) {
    auto& p = e.get_mut<SkinComponent>().boneMatrices;
    p[0] = glm::translate(glm::mat4(1),glm::vec3(x,0,0));
    p[1] = glm::translate(glm::mat4(1),glm::vec3(x+tip,0,0));
    e.modified<SkinComponent>();
}

void TintPanel(flecs::entity e, glm::vec3 base, glm::vec3 emission, float alpha = 1.f) {
    auto& m = e.get_mut<MaterialComponent>().instance.emplace();
    m.baseColorFactor = glm::vec4(base,alpha);
    m.metallicFactor = 0;
    m.roughnessFactor = 1;
    m.emissiveFactor = emission;
    m.properties.emissiveStrength = 1;
    e.modified<MaterialComponent>();
}

void ConfigureCharacterLighting(RenderSystem& renderer) {
    auto& r = RayQueryTestAccess::State(renderer).render;
    r = {};
    ConfigureComparison(renderer);
    r.environment.ignoreSceneOverride = true;
    r.environment.atmosphere.enabled = false;
    r.iblEnabled = r.volumetricLighting.enabled = r.ssaoEnabled = false;
    r.bloomEnabled = r.eyeAdaptation.enabled = r.ssrEnabled = false;
    r.bloomExposure = 1.f;
    r.contactShadows.skinned = false;
}

void CheckCharacterChart(RenderSystem& renderer, SceneManager& scene, const fs::path& output) {
    CheckCharacterQueue();
    ConfigureCharacterLighting(renderer);
    auto& state = RayQueryTestAccess::State(renderer);
    auto& r = state.render;
    const auto& stats = state.capabilities.ddgi;
    const auto& rays = state.capabilities.rayQuery;
    auto warm = [&](int n) { for (int i=0;i<n;++i) SunTick(renderer,glm::mat4(1)); };
    auto read = [&](const std::string& name, int n=1) {
        warm(n);
        Require(rays.cutoutMessage.empty() && rays.skinMessage.empty(), "Ray fallback in chart");
        return RayQueryTestAccess::Read(renderer, name.empty() ? fs::path{} : output/(name+".png"));
    };
    warm(8);
    auto receiver = PosePanel(renderer,scene,"receiver",false,false,true);
    auto back = PosePanel(renderer,scene,"back",false,false,false);
    auto body = PosePanel(renderer,scene,"blocker",true,false,false,true);
    PlacePanel(receiver,{0,0,-1.5f},{6,4,1});
    PlacePanel(back,{0,0,.8f},{4.f,3.f,1});
    PlacePanel(body,{0,0,.1f},{1.4f,1.4f,1});
    TintPanel(body,glm::vec3(0),glm::vec3(0));
    auto light = scene.create_light_entity("RearLight",LightType::Point,{1,1,1},5.f,
        glm::translate(glm::mat4(1),{0,0,-1.15f}),8);
    auto& gi = r.ddgi;
    r.giEnabled = gi.enabled = gi.indirectOnly = true;
    gi.autoBounds = gi.multiBounce = gi.relocation = gi.classification = gi.adaptiveUpdates = false;
    gi.center = {0,0,-.5f};
    gi.size = {16,8,12};
    gi.schedule = DdgiSchedule::LocalPriority;
    warm(18);
    RayQueryTestAccess::EnableCapture(renderer);
    const auto open = read("light-rigid",72);
    Require(stats.active && !rays.skinnedInstances && !stats.skinnedDraws, "Rigid baseline requested skins");
    const auto revision = rays.rigidRevision;
    gi.skinnedOcclusion = true;
    const auto blocked = read("light-visibility",96);
    std::cout << "Offscreen light path " << open.center.r << " -> " << blocked.center.r << std::endl;
    Require(stats.active && stats.skinnedDraws == 1 && rays.skinnedInstances == 1 &&
        !state.capabilities.reflections.active && !state.capabilities.contactShadows.active &&
        rays.rigidRevision == revision && !stats.fullPlacement && !stats.placementChecks,
        "Independent skin request invalidated placement");
    Require(blocked.center.r + 15 < open.center.r, "Skinned character did not occlude secondary light");
    BendPanel(body,30.f);
    warm(1);
    Require(stats.skinnedChanged && stats.skinnedUpdated && !stats.fullPlacement && !stats.placementChecks,
        "Bone-only move missed local light queue");
    const auto reopened = read("light-reopened",95);
    Require(std::abs(open.center.r-reopened.center.r)<12, "Departed blocker left a dark trail");
    // A non-emissive textured shirt can return red light onto the
    // white receiver. Both samples use the same white point light.
    BendPanel(body,0);
    gi.skinnedBounce = true;
    const auto black = read("diffuse-black",96).center;
    TintPanel(body,glm::vec3(1),glm::vec3(0));
    const auto shirt = read("diffuse-red",96).center;
    std::cout << "Lit diffuse red " << black.r << "," << black.g << "," << black.b
        << " -> " << shirt.r << "," << shirt.g << "," << shirt.b << std::endl;
    Require(shirt.r > black.r+10 && shirt.r > shirt.g+10, "Non-emissive skin did not return colored light");
    state.editor.rayQueryView = RayQueryView::Instances;
    warm(4);
    Require(rays.active && rays.skinnedInstances==1 && !stats.active && !state.capabilities.reflections.active,
        "Debug view lost DDGI-only geometry or continued updating probes");
    state.editor.rayQueryView = RayQueryView::Off;
    warm(12);
    Require(stats.active && stats.skinnedDraws==1, "DDGI did not resume after inspecting instances");
    BendPanel(body,30.f);
    gi.skinnedBounce = false;
    auto screen = PosePanel(renderer,scene,"light-grille",true,true,false);
    PlacePanel(screen,{0,0,.1f},{1.4f,1.4f,1});
    const auto unmasked = read("light-legacy-screen",96).center;
    r.rayAlphaTest = true;
    const auto perforated = read("light-open-screen",96).center;
    TintPanel(screen,glm::vec3(1),glm::vec3(0),.2f);
    const auto removed = read("light-no-screen",96).center;
    std::cout << "Visibility through mask " << unmasked.r << " -> " << perforated.r << " -> " << removed.r << std::endl;
    Require(perforated.r > blocked.center.r+4 && removed.r > perforated.r+4 &&
        std::abs(open.center.r-removed.r)<12 && std::abs(open.center.r-unmasked.r)<12,
        "Skinned shadow visibility did not follow the cutout");
    screen.destruct();
    r.rayAlphaTest = false;
    // A source behind the camera is visible only through probe rays.
    light.destruct();
    back.destruct();
    TintPanel(body,glm::vec3(0),glm::vec3(1));
    BendPanel(body,0);
    const auto shadowOnly = read("bounce-shadow-only",96);
    Require(shadowOnly.center.r < 8, "Visibility mode included a primary character hit");
    gi.skinnedBounce = true;
    const auto red = read("bounce-color",96);
    std::cout << "Textured bounce " << red.center.r << "," << red.center.g << "," << red.center.b << std::endl;
    Require(red.center.r > 100 && red.center.g < red.center.r/3 && red.center.b < red.center.r/3,
        "Animated primary hit used the wrong material, vertex or UV");
    const auto hits = RayQueryTestAccess::Surfaces(renderer);
    const auto rigid = RayQueryTestAccess::Rigid(renderer);
    Require(hits.skinnedCount==1 && hits.batches.size()==rigid.batches.size()+1 && hits.meshes!=rigid.meshes &&
        hits.batches.back()->entityId==body.id() && hits.batches.back()->isSkinned && hits.bones.size()>=2,
        "TLAS suffix does not match DDGI primary surface table");
    CheckPoseEnvelope(RayQueryTestAccess::Mesh(renderer,hits.batches.back()->meshIndex),
        hits.batches.back()->transform,hits.bones.subspan(hits.batches.back()->boneBaseIndex,2));
    std::ofstream trace(output/"response.csv");
    trace << "mode,action,frame,red,green,blue,pose,waiting,placement,primary\n";
    for (int mode : {0,1,2}) {
        gi.schedule = mode ? DdgiSchedule::LocalPriority : DdgiSchedule::RoundRobin;
        gi.fastResponse = mode!=1;
        const std::string tag = !mode ? "cyclic" : mode==1 ? "local" : "fast";
        ++state.editor.ddgiResetSequence;
        BendPanel(body,30);
        warm(72);
        for (const bool enter : {true,false}) {
            BendPanel(body,enter?0.f:30.f);
            int first{};
            const std::string label = enter?"enter":"leave";
            for (int f=1;f<=240;++f) {
                warm(1);
                if (!first && stats.skinnedUpdated) first = f;
                Require(!stats.fullPlacement && !stats.placementChecks && stats.rayCount<=16384,
                    "Pose touched placement or exceeded ray budget");
                if (f>16 && f%6) continue;
                fs::path path;
                if (f==2 || f==6 || f==96 || f==240) path = output/(tag+"-"+label+"-"+std::to_string(f)+".png");
                const auto patch = RayQueryTestAccess::Read(renderer,path).center;
                trace << tag << ',' << label << ',' << f << ',' << patch.r << ',' << patch.g << ',' << patch.b << ','
                      << stats.skinnedUpdated << ',' << stats.localPending << ',' << stats.placementRays << ',' << stats.rayCount << '\n';
                if (f==2 || f==96 || f==240) std::cout << tag << ' ' << label << " f" << f << "=" << patch.r << std::endl;
                if (f==96 && mode!=1 && !enter) Require(patch.r<25, "Fast pose response left a long ghost");
                if (f==240) Require(enter ? (patch.r>100) : (patch.r<30), "Missing color or persistent motion ghost");
            }
            Require(first && first<=(mode ? 2 : 6) && (mode || !stats.prioritized),
                "Cyclic/priority dispatch mismatch");
        }
    }
    trace.flush();
    // With no lights or emission, a black off-screen panel must leave
    // ordinary sky IBL unchanged even with primary character hits.
    gi.skyMode = DdgiSkyMode::LegacyIbl;
    r.iblEnabled = true;
    gi.indirectOnly = false;
    TintPanel(body,glm::vec3(0),glm::vec3(0));
    BendPanel(body,0.f);
    gi.skinnedBounce = false;
    ++state.editor.ddgiResetSequence;
    const auto ibl = read("ibl-visibility",96);
    gi.skinnedBounce = true;
    ++state.editor.ddgiResetSequence;
    const auto iblHit = read("ibl-primary",96);
    std::cout << "Legacy IBL " << ibl.center.r << " -> " << iblHit.center.r << std::endl;
    Require(stats.active && stats.skinnedDraws==1 && ibl.center.r>5 &&
        std::abs(ibl.center.r-iblHit.center.r)<2, "Character hit changed legacy IBL");
    // Sky-only mode separates sky misses from color bounce. The primary
    // surface leaves the screen and the old pose must still get serviced.
    gi.indirectOnly = true;
    gi.skyMode = DdgiSkyMode::Ddgi;
    gi.skyOcclusion = true;
    gi.skinnedBounce = false;
    const auto skyOpen = read("sky-visibility",96).center.r;
    gi.skinnedBounce = true;
    const auto skyHidden = read("sky-primary",96).center.r;
    gi.skinnedOcclusion = false;
    warm(1);
    Require(stats.skinnedChanged && stats.skinnedUpdated && !stats.skinnedDraws && !stats.fullPlacement,
        "Disabling DDGI skinning ignored the old pose");
    const auto skyClean = read("sky-restored",95).center.r;
    std::cout << "Sky visibility " << skyOpen << " -> " << skyHidden << " -> " << skyClean << std::endl;
    Require(skyOpen > skyHidden + 10 && std::abs(skyClean-skyOpen)<6 && !rays.skinnedBytes,
        "Sky occlusion did not recover after disabling animated GI");
    // Introduce real MASK geometry and use both sides of its material
    // threshold. The masked location lies between the camera and sky.
    body.destruct();
    auto grille = PosePanel(renderer,scene,"grille",true,true,false);
    PlacePanel(grille,{0,0,.1f},{1.4f,1.4f,1});
    gi.skinnedOcclusion = true;
    const auto closed = read("sky-grille-opaque",96).center.r;
    r.rayAlphaTest = true;
    const auto holes = read("sky-grille-cutout",96).center.r;
    Require(rays.cutoutInstances==1 && rays.cutoutMaps==1 && rays.cutoutBytes && !stats.fullPlacement,
        "No per-instance cutout table for animated primary hits");
    TintPanel(grille,glm::vec3(1),glm::vec3(0),.2f);
    const auto transparent = read("sky-grille-low-factor",96).center.r;
    std::cout << "Masked sky " << closed << " -> " << holes << " -> " << transparent << std::endl;
    Require(holes>closed+3 && transparent>holes+3 && std::abs(transparent-skyOpen)<6,
        "DDGI ignored cutout texture or instance alpha");
    TintPanel(grille,glm::vec3(1),glm::vec3(0),1.f);
    // A fixed probe cannot change position, classification or placement
    // costs just because two bones move in different directions.
    gi.relocation = gi.classification = gi.adaptiveUpdates = true;
    gi.convergenceThreshold = .1f;
    gi.skyOcclusion = false;
    gi.skyMode = DdgiSkyMode::LegacyIbl;
    r.iblEnabled = false;
    for (int i=0;i<420 && !stats.sleeping;++i) warm(1);
    Require(stats.sleeping && !stats.updated, "Static pose never slept");
    const auto placements = stats.relocated, inactive = stats.inactive;
    BendPanel(grille,0.f,1.3f);
    warm(1);
    Require(stats.skinnedChanged && stats.skinnedUpdated && !stats.sleeping && !stats.placementChecks &&
        !stats.fullPlacement, "Limb motion did not wake just the nearby lighting");
    for (int i=0;i<420 && !stats.sleeping;++i) warm(1);
    Require(stats.sleeping && stats.relocated==placements && stats.inactive==inactive && !stats.localPending,
        "Animated geometry changed placement or prevented sleep");
    std::cout << "PASS sky recovery, material override, limb wake and sleep" << std::endl;

    // Two layers behind the eye: a perforated red plane and a blue
    // emitter farther away. Test all three RT algorithms, including
    // untextured hit shaders, plus independent consumer switches.
    receiver.destruct();
    r.giEnabled = gi.enabled = false;
    r.ssrEnabled = true;
    auto& rt = r.reflections;
    rt.mode = ReflectionMode::RayTraced;
    rt.skinned = true;
    rt.temporal = rt.spatial = rt.alphaTest = false;
    auto [mirror,other] = RayQueryTestAccess::AddTargets(renderer,scene,glm::mat4(1),"masked-layers",false,true);
    auto blue = PosePanel(renderer,scene,"blue",false,false,false);
    PlacePanel(blue,{0,0,1},{2,1,1});
    TintPanel(blue,glm::vec3(0),glm::vec3(0,0,1));
    TintPanel(grille,glm::vec3(0),glm::vec3(1,0,0));
    PlacePanel(grille,{0,0,.35f},{1,.5f,1});
    BendPanel(grille,0);
    for (int k=0;k<3;++k) {
        rt.technique = static_cast<ReflectionTechnique>(k);
        rt.material = k==1 ? ReflectionMaterial::Proxy : ReflectionMaterial::Balanced;
        r.rayAlphaTest = false;
        const auto solid = read("mirror-solid-"+std::to_string(k),10);
        r.rayAlphaTest = true;
        const auto grid = read("mirror-holes-"+std::to_string(k),10);
        std::cout << "Mirror " << k << " RGB (" << solid.center.r << ',' << solid.center.b << ") -> ("
            << grid.center.r << ',' << grid.center.b << ')' << std::endl;
        Require(state.capabilities.reflections.active && solid.center.r > solid.center.b + 80 &&
            grid.center.b > grid.center.r + 80, "Reflection did not continue to the second layer");
        BendPanel(grille,.65f);
        const auto side = read("mirror-bar-"+std::to_string(k),6);
        Require(side.center.r > side.center.b+80,"Animated masked bar lost its solid pixels");
        BendPanel(grille,0);
    }

    // If a MASK texture is missing, no candidate may dereference the
    // incomplete table. The old reflection policy must remain usable.
    r.rayAlphaTest = false;
    warm(2);
    auto& source = RayQueryTestAccess::MaskSource(renderer,grille);
    auto held = std::move(source);
    r.rayAlphaTest = true;
    warm(4);
    const auto fallback = RayQueryTestAccess::Read(renderer,{});
    Require(rays.active && !rays.cutoutMessage.empty() && !rays.cutoutBytes &&
        fallback.center.r>fallback.center.b+80, "Missing mask did not select legacy visibility");
    source = std::move(held);
    r.rayAlphaTest = false;
    warm(1);
    r.rayAlphaTest = true;
    Require(read("mirror-recovered",6).center.b>120 && rays.cutoutMaps==1, "Mask retry failed");

    // Constant MASK factors also work without a texture and include
    // equality at the cutoff. The new rigid draw changes all suffix IDs.
    auto plain = PosePanel(renderer,scene,"constant-alpha",false,false,false,false,true);
    PlacePanel(plain,{0,0,.65f},{1,.5f,1});
    TintPanel(plain,glm::vec3(0),glm::vec3(0,1,0),.49f);
    const auto clear = read("mirror-factor-below",6);
    TintPanel(plain,glm::vec3(0),glm::vec3(0,1,0),.5f);
    const auto equal = read("mirror-factor-equal",6);
    Require(rays.cutoutInstances==2 && rays.cutoutMaps==1 && clear.center.b>clear.center.g+80 &&
        equal.center.g>equal.center.b+80, "Non-textured MASK cutoff or TLAS remap failed");
    plain.destruct();
    std::cout << "PASS missing mask fallback, retry and exact factor cutoff" << std::endl;

    // Isolate the caster mask from cascades and from the DDGI result.
    mirror.destruct(); blue.destruct();
    r.ssrEnabled = rt.skinned = false;
    auto wall = PosePanel(renderer,scene,"contact-wall",false,false,true);
    PlacePanel(wall,{0,0,-3},{7,4,1});
    const float gap = .30f/std::sqrt(5.f);
    PlacePanel(grille,{2*gap,0,-3+gap},{.13f,.20f,1});
    scene.create_light_entity("MainSun",LightType::Directional,{1,1,1},3.f,glm::mat4(1),10,{-2,0,-1});
    auto& c = r.contactShadows;
    c.mode = DirectionalShadowMode::Hybrid;
    c.strength = 1;
    c.rayLength = .55f;
    c.skinned = c.showMask = true;
    c.halfResolution = false;
    // The projected central hole is only 13 px wide. Keep each 8x8
    // measurement entirely within the opening or its adjacent solid bar.
    const auto maskMean = [](const Capture& image, int x = 640) {
        double sum = 0;
        for (int y=356;y<364;++y)
            for (int i=x-4;i<x+4;++i) sum += image.rgb[3*(1280*y+i)];
        return sum/64;
    };
    auto center = read("contact-holes",12);
    CheckSunPass(renderer,true);
    BendPanel(grille,.62f);
    auto side = read("contact-bar",6);
    r.rayAlphaTest = false;
    auto legacy = read("contact-legacy",6);
    std::cout << "Contact alpha " << maskMean(center) << " -> " << maskMean(side) << " -> " << maskMean(legacy) << std::endl;
    Require(maskMean(center)<4 && maskMean(center,628)>250 && maskMean(side)>250 && maskMean(legacy)<4, "Contact mask did not follow animated cutouts");
    r.rayAlphaTest = true;
    c.skinned = false;
    gi.skinnedOcclusion = r.giEnabled = gi.enabled = true;
    Require(maskMean(read("contact-ddgi-only",8))<4 && rays.skinnedInstances==1 && stats.skinnedDraws==1,
        "DDGI-only skinned geometry leaked into rigid contact shadows");
    gi.skinnedOcclusion = false;
    grille.destruct();
    auto rigidGrid = PosePanel(renderer,scene,"rigid-grille",false,true,false);
    PlacePanel(rigidGrid,{2*gap,0,-3+gap},{.13f,.20f,1});
    const auto hole = maskMean(read("contact-rigid-hole",12));
    PlacePanel(rigidGrid,{2*gap+.08f,0,-3+gap},{.13f,.20f,1});
    const auto bar = maskMean(read("contact-rigid-bar",6));
    Require(hole<15 && bar>200 && !rays.skinnedInstances && rays.cutoutInstances==1,
        "Rigid contact shadows missed the mask");
    // Hold a skin in the TLAS while the rigid prefix stops moving.
    // Check every retired slot, including those that missed the change.
    auto extra = PosePanel(renderer,scene,"outside",true,false,false);
    PlacePanel(extra,{20,0,0},{1,1,1});
    gi.skinnedOcclusion = true;
    warm(10);
    Require(rays.skinnedInstances==1 && !rays.tlasUploadBytes, "Idle animated world rewrote instances");
    for (bool solid : {false,true,false}) {
        PlacePanel(rigidGrid,{2*gap+(solid?.08f:0.f),0,-3+gap},{.13f,.20f,1});
        for (int i=0; i<RayQueryTestAccess::FlightCount(renderer)+1; ++i) {
            const auto sample = maskMean(read(""));
            Require(solid ? sample>200 : sample<15, "Rigid change lost across animated TLAS flight slots");
        }
        Require(!rays.tlasUploadBytes, "Settled prefix did not stop uploading");
    }
    std::cout << "PASS independent DDGI skins, animated and rigid cutouts, slot-local instance updates" << std::endl;
}

// Regression against the real Flecs scene extraction and production CSM math.
#include "Runtime/Renderer/RenderUtilities/PortalShadowCache.hpp"
#include "Runtime/Renderer/RenderUtilities/RigidDrawStream.hpp"
#include "Runtime/Scene/SceneRenderer.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/Scene/HlodBuilder.hpp"
#include "Runtime/Scene/SceneHierarchy.hpp"
#include "Runtime/UserState/UserState.hpp"
#include <algorithm>
#include <cstdio>
#include <limits>
#include <stdexcept>

using namespace engine;
static void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
static bool Contains(const std::vector<RenderBatch>& batches, flecs::entity entity) {
    return std::ranges::any_of(batches, [&](const auto& batch) { return batch.entityId == entity.id(); });
}
static flecs::entity Import(SceneManager& scene, const char* name, glm::vec3 position, uint32_t meshIndex,
    glm::vec3 minimum = glm::vec3(-0.25f), glm::vec3 maximum = glm::vec3(0.25f)) {
    EngineModel model;
    EngineMesh mesh;
    mesh.localAabbMin = minimum;
    mesh.localAabbMax = maximum;
    model.meshes.push_back(mesh);
    model.scenes.push_back({0, glm::translate(glm::mat4(1), position), name});
    return scene.load_static_model(model, meshIndex, 0, RenderLayer::Default);
}

static void TestRigidDrawOrder() {
    struct Draw { uint32_t meshIndex, materialIndex; };
    RigidDrawOrder order;
    for (uint32_t gap : {0u, 1000000u}) {
        // Include a material override of the same mesh and several disjoint
        // runs of the same instance group. The two sorting paths must agree.
        const std::vector<Draw> input{{2 + gap, 1}, {0, 2}, {0, 1}, {2 + gap, 1}, {1, 2}, {2 + gap, 1}};
        const auto sorted = order.Sort(input);
        constexpr uint32_t expected[]{2, 0, 3, 5, 1, 4};
        Require(sorted.size() == std::size(expected), "Batching must preserve all visible instances");
        for (size_t i = 0; i < sorted.size(); ++i) {
            const auto item = sorted[i];
            Require(item.source == expected[i] && item.material == input[item.source].materialIndex &&
                item.mesh == input[item.source].meshIndex, "Rigid draw order lost a mesh, material or source transform");
        }
    }
    Require(order.Sort(std::vector<Draw>{}).empty(), "An empty view retained a previous instance group");
}

static void TestHlod(SceneManager& scene) {
    // Two dense planar grids on either side of a tile boundary, plus an
    // alpha-blended part which must never be baked into either level.
    auto asset = std::make_shared<ModelAsset>();
    auto& model = asset->model;
    auto& grid = model.meshes.emplace_back();
    constexpr uint32_t width = 65;
    for (uint32_t y = 0; y < width; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            grid.positions.emplace_back(x / 16.f, y / 16.f, 0.f);
            grid.normals.emplace_back(0, 0, 1);
            grid.texcoords.emplace_back(x / 64.f, y / 64.f);
            const auto i = y * width + x;
            if (x && y) grid.indices.insert(grid.indices.end(), {
                i - width - 1, i - width, i, i - width - 1, i, i - 1});
        }
    }
    grid.localAabbMax = {4, 4, 0};
    model.meshes.push_back(grid);
    model.meshes[1].materialIndex = 1;
    model.materials.resize(2);
    model.materials[1].alphaBlend = true;
    model.scenes = {{0, glm::mat4(1), "left"},
        {0, glm::translate(glm::mat4(1), glm::vec3(42, 0, 0)), "right"},
        {1, glm::mat4(1), "glass"}};
    std::vector<EngineMesh> proxies;
    asset->hlod = BuildHlod(model, proxies);
    Require(asset->hlod.roots.size() == 1 && asset->hlod.cells.size() == 3 &&
        proxies.size() == 3, "Two adjacent tiles should merge into one parent");
    for (const auto& p : proxies) {
        Require(!p.indices.empty() && p.indices.size() < model.meshes[0].indices.size() &&
            p.positions.size() == p.normals.size() && p.positions.size() == p.texcoords.size() &&
            std::ranges::max(p.indices) < p.positions.size(), "Damaged HLOD streams");
    }
    asset->firstMesh = 4;
    asset->firstMaterial = 5;
    asset->firstProxyMesh = 9;
    asset->proxyMeshCount = uint32_t(proxies.size());
    const auto placement = glm::translate(glm::mat4(1), glm::vec3(0, 0, -10));
    HlodSelection lod;
    lod.Add(asset, placement, {100, 101, 102});
    std::vector<RenderBatch> batches(3);
    for (uint32_t i = 0; i < 3; ++i) {
        auto& batch = batches[i];
        batch.entityId = 100 + i;
        batch.meshIndex = 4 + model.scenes[i].meshIndex;
        batch.materialIndex = 5 + model.scenes[i].meshIndex;
        batch.transform = placement * model.scenes[i].transform;
    }
    std::swap(batches[0], batches[2]);
    const auto select = [&](float d, float focal = 700.f) {
        return lod.Select(batches, {0, 0, d - 10.f}, focal, 2.f);
    };
    Require(!select(1), "Near camera must retain source geometry");
    const auto* mid = select(130);
    Require(mid && mid->parts == 2 && mid->cells == 2 && mid->proxies.size() == 2 &&
        !mid->replaced[0], "Midrange must preserve glass and draw each leaf once");
    Require(!select(130, 2000), "Zoom or higher resolution should restore detail");
    const auto cached = [&](uint64_t revision, float z) {
        return lod.Select(batches, {0,0,z}, 700.f, 2.f, {}, revision);
    };
    Require(cached(1, 990) && cached(1, 990)->cells == 1, "Cached HLOD lost a stable parent");
    Require(!cached(1, -9), "Static HLOD cache must still respond to camera movement");
    batches[2].materialInstance.emplace();
    Require(cached(2, 990) && cached(2, 990)->parts == 1, "An override must invalidate a cached HLOD cell");
    batches[2].materialInstance.reset();
    Require(cached(3, 990) && cached(3, 990)->parts == 2, "Restoring source material did not restore the proxy");
    const glm::vec3 portalEyes[]{{0, 0, 800}, {0, 0, -9}};
    Require(!lod.Select(batches, {0, 0, 990}, 700.f, 2.f, portalEyes),
        "A near exit or nested camera must retain source detail even for a distant viewer");
    Require(lod.Select(batches, {0, 0, 990}, 700.f, 2.f, {portalEyes, 1}),
        "A distant portal must not disable HLOD");
    const auto* distant = select(1000);
    Require(distant && distant->parts == 2 && distant->cells == 1 && distant->proxies.size() == 1 &&
        distant->proxies[0].transform == placement && distant->proxies[0].materialIndex == 5 &&
        distant->proxies[0].meshIndex == 11 && distant->proxies[0].bounds.center.z == -10,
        "Distant parent should replace both children in the correct asset space");
    std::vector<RenderBatch> casters;
    const auto view = BuildFrustum(glm::mat4(1));
    const auto visible = scene.SelectRigidRenderBatches(batches, {&view}, &casters, distant);
    Require(casters.size() == 2 && casters[1].meshIndex == 11 && visible.size() == 1,
        "Off-screen proxy must remain a sun caster without any duplicate source parts");
    const auto* hysteresis = select(200);
    Require(hysteresis && hysteresis->cells == 1, "Small camera movements must not toggle HLOD");
    const auto original = batches[2];
    auto checkEdit = [&] {
        const auto* edited = select(1000);
        Require(edited && edited->parts == 1 && !edited->replaced[2] && edited->replaced[1],
            "An edit must invalidate its leaf and ancestors while retaining clean siblings");
        batches[2] = original;
    };
    batches[2].transform[3].x += 2.f; checkEdit();
    batches[2].materialInstance.emplace(); checkEdit();
    batches[2].meshIndex += 1; checkEdit();
    batches[2].materialIndex += 1; checkEdit();
    batches[2].ditherFade = 0.5f; checkEdit();
    batches[2].entityId += 1ull << 32; checkEdit();
    for (auto& batch : batches) batch.transform[3].x += 50.f;
    const auto* moved = select(1000);
    Require(moved && moved->cells == 1 && moved->proxies[0].transform[3].x == 50.f,
        "A rigid motion of the entire import must move its proxies");
    batches.pop_back();
    const auto* deleted = select(1000);
    Require(deleted && deleted->parts == 1, "A missing part must not reappear in a proxy");

    // A single near part can contain disconnected islands across a whole
    // city. Check lossless partitioning and source-space bounds at the origin.
    auto spanning = std::make_shared<ModelAsset>();
    auto& islands = spanning->model.meshes.emplace_back();
    for (float offset : {0.f, 600.f}) {
        const auto base = uint32_t(islands.positions.size());
        const auto& source = model.meshes.front();
        for (auto p : source.positions) islands.positions.push_back(p + glm::vec3(offset, 0, 0));
        for (auto index : source.indices) islands.indices.push_back(index + base);
        islands.normals.insert(islands.normals.end(), source.normals.begin(), source.normals.end());
        islands.texcoords.insert(islands.texcoords.end(), source.texcoords.begin(), source.texcoords.end());
    }
    islands.localAabbMax = {604, 4, 0};
    spanning->model.materials.resize(1);
    const auto origin = glm::translate(glm::mat4(1), glm::vec3(0.25f, -2, 0.5f));
    spanning->model.scenes.push_back({0, origin, "islands"});
    spanning->hlod = BuildHlod(spanning->model, proxies);
    Require(proxies.size() == 2 && proxies[0].indices.size() + proxies[1].indices.size() == islands.indices.size(),
        "Partitioning a spanning part must retain every triangle");
    HlodSelection split;
    split.Add(spanning, glm::mat4(1), {42});
    RenderBatch island{};
    island.transform = origin;
    island.entityId = 42;
    const std::vector<RenderBatch> sourceBatches{island};
    const auto* exact = split.Select(sourceBatches, {}, 700.f, 2.f);
    Require(exact && exact->parts == 1 && exact->proxies.size() == 2 && exact->proxies[0].transform == origin &&
        scene.SelectRigidRenderBatches(sourceBatches, {&view}, &casters, exact).size() == 1 && casters.size() == 2,
        "Only the visible island should render while both remain shadow casters");
    asset.reset();
    Require(!select(1000), "HLOD history must not keep an unused asset resident");
}

static void TestIndexedSnapshot() {
    SceneManager scene;
    scene.Init();
    EngineModel city;
    auto& mesh = city.meshes.emplace_back();
    mesh.localAabbMin = glm::vec3(-0.2f);
    mesh.localAabbMax = glm::vec3(0.2f);
    for (int i = 0; i < 513; ++i) {
        const glm::vec3 p(float(i % 27 - 13), 0, -float(i / 27 + 1));
        city.scenes.push_back({0, glm::translate(glm::mat4(1), p), "part" + std::to_string(i)});
    }
    auto first = scene.load_static_model(city, 0, 0, RenderLayer::Default);
    const auto dynamic = scene.create_dynamic_entity("moving", 0, 0, glm::mat4(1), 12);
    const auto unknown = scene.create_dynamic_entity("unknown", 100, 0, glm::mat4(1));
    const auto projection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
    const auto spot = BuildFrustum(compute_spotlight_matrix({15,0,-5}, {-1,0,0}, 30, 20));
    std::vector<RenderBatch> actual, shadows, reference, unfiltered;
    auto compare = [](const auto& indexed, const auto& expected) {
        Require(indexed.size() == expected.size(), "Spatial query and linear scan returned different counts");
        for (size_t i = 0; i < indexed.size(); ++i) {
            const auto& a = indexed[i]; const auto& b = expected[i];
            Require(a.entityId == b.entityId && a.meshIndex == b.meshIndex && a.transform == b.transform &&
                a.materialIndex == b.materialIndex && a.materialInstance == b.materialInstance &&
                a.castShadow == b.castShadow && a.compoundBodyID == b.compoundBodyID &&
                a.ditherFade == b.ditherFade && a.bounds.center == b.bounds.center &&
                a.bounds.halfExtent == b.bounds.halfExtent, "Stale or reordered render batch");
        }
    };
    auto check = [&] {
        const auto& snapshot = scene.PrepareRigidRenderCandidates();
        scene.CollectRigidRenderCandidates(reference, true);
        compare(snapshot, reference);
        HlodFrame simulated;
        simulated.replaced.assign(snapshot.size(), 0);
        simulated.replaced[1] = 1;
        simulated.parts = 1;
        simulated.proxies.push_back(snapshot[2]);
        for (const HlodFrame* lod : std::array<const HlodFrame*, 2>{nullptr, &simulated}) {
            for (const float x : {-12.f, 0.f, 14.f}) {
                auto view = BuildFrustum(projection * glm::translate(glm::mat4(1), glm::vec3(-x,0,0)),
                    glm::vec2(0.001f), x > 0 ? glm::vec4(1,0,0,-2) : glm::vec4(0));
                scene.FillRigidRenderBatches(snapshot, {&view, 0.1f}, actual, &shadows, lod, &spot);
                auto expected = scene.SelectRigidRenderBatches(reference, {&view, 0.1f, false}, &unfiltered, lod);
                compare(actual, expected);
                Require(Contains(actual, unknown), "Missing bounds must be conservative");
                std::erase_if(unfiltered, [&](const auto& b) { return !IntersectsBounds(spot, b.bounds, 0.05f); });
                compare(shadows, unfiltered);

                // Simulate GPU ownership of every static source. HLOD proxies
                // and fading parts must still be in the CPU list exactly once.
                const auto slots = scene.StaticSlots();
                std::vector<RenderBatch> cpu;
                for (size_t i = 0; i < snapshot.size(); ++i) {
                    const auto& b = snapshot[i];
                    Require(scene.FadingSlots()[i] == (b.ditherFade != 1.f), "Stale frame selection mask");
                    if ((lod && lod->replaced[i]) || (slots[i] && b.ditherFade == 1.f)) continue;
                    if (IntersectsBounds(view, b.bounds, 0.1f)) cpu.push_back(b);
                }
                if (lod) for (const auto& b : lod->proxies)
                    if (IntersectsBounds(view, b.bounds, 0.1f)) cpu.push_back(b);
                scene.FillRigidRenderBatches(snapshot, {&view, 0.1f}, actual, &shadows, lod, &spot, slots);
                compare(actual, cpu);
                compare(shadows, unfiltered);
                Require(scene.LastFrustumVisible() == expected.size(), "GPU split changed camera statistics");
                Require(Contains(actual, unknown), "Dynamic object incorrectly marked static");
            }
        }
        scene.FillRigidRenderBatches(snapshot, {}, actual, &shadows, nullptr, nullptr);
        compare(actual, reference);
        std::erase_if(reference, [](const auto& batch) { return !batch.castShadow; });
        compare(shadows, reference);
    };
    check();
    const auto originalRevision = scene.StaticDrawRevision();
    dynamic.get_mut<WorldTransform>().matrix[3] = {2,0,-3,1};
    check();
    Require(originalRevision == scene.StaticDrawRevision(), "Moving physics body invalidated static inputs");
    first.get_mut<WorldTransform>().matrix[3] = {0,0,-6,1};
    first.get_mut<MaterialComponent>().instance.emplace();
    dynamic.get_mut<WorldTransform>().matrix[3] = {-12,0,-9,1};
    check();
    Require(scene.StaticDrawRevision() > originalRevision, "Direct static edit missed by GPU cache");
    first.set<OpacityComponent>({0.4f, 1.f}).set<LayerComponent>({RenderLayer::Emissive});
    dynamic.remove<PhysicsBody>();
    check();
    const auto fadeRevision = scene.StaticDrawRevision();
    first.get_mut<OpacityComponent>().currentFade = 0.7f;
    check();
    Require(fadeRevision == scene.StaticDrawRevision(), "Animated fade rebuilt static geometry");
    first.get_mut<EntityStatus>().should_render = false;
    check();
    first.destruct();
    scene.create_dynamic_entity("replacement", 0, 0, glm::mat4(1));
    check();
}

static void TestFrustumPlanes() {
    const auto view = BuildFrustum(glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.05f, 1000.0f));
    const RenderBounds tooNear{{0, 0, -0.035f}, glm::vec3(0.003f)};
    Require(!IntersectsBounds(view, tooNear), "Vulkan's near plane must reject geometry before z=0");
    Require(IntersectsBounds(view, tooNear, 0.02f), "padding must retain a near-plane candidate");
    Require(IntersectsBounds(view, {{0, 0, -0.05f}, glm::vec3(0.003f)}), "geometry straddling the near plane must survive");
    Require(!IntersectsBounds(view, {{0, 0, -1050}, glm::vec3(0.25f)}), "small far-plane normals must remain active");
    Require(IntersectsBounds(view, {{0, 0, -995}, glm::vec3(0.25f)}), "geometry before the far plane must survive");

    const RenderBounds atSide{{1.0006f, 0, 0.5f}, glm::vec3(0.0001f)};
    Require(!IntersectsBounds(BuildFrustum(glm::mat4(1)), atSide) &&
        IntersectsBounds(BuildFrustum(glm::mat4(1), glm::vec2(0.001f)), atSide),
        "the subpixel guard band must retain geometry that jitter can reveal");
    const auto portal = BuildFrustum(glm::mat4(1), glm::vec2(0), glm::vec4(1, 0, 0, 0));
    Require(!IntersectsBounds(portal, {{-0.5f, 0, 0.5f}, glm::vec3(0.1f)}) &&
        IntersectsBounds(portal, {{0, 0, 0.5f}, glm::vec3(0.1f)}),
        "portal clipping must reject only boxes completely behind the destination plane");
    Require(IntersectsBounds(portal, {{0.05f, 0, 0.5f}, glm::vec3(0.05f)}, -2.0f),
        "negative padding must not shrink the visible volume");
    const auto aperture = BuildFrustum(glm::mat4(1), glm::vec2(0.04f),
        glm::vec4(1, 0, 0, -0.1f), glm::vec4(0.5f, 0.1f, 0.8f, 0.4f));
    Require(IntersectsBounds(aperture, {{0.62f, -0.5f, 0.5f}, glm::vec3(0.01f)}) &&
        !IntersectsBounds(aperture, {{0.7f, -0.5f, 0.5f}, glm::vec3(0.01f)}) &&
        !IntersectsBounds(aperture, {{0.3f, 0.1f, 0.5f}, glm::vec3(0.01f)}) &&
        !IntersectsBounds(aperture, {{0.04f, -0.5f, 0.5f}, glm::vec3(0.01f)}),
        "Portal culling must honor off-center UV bounds, filtering and the exit clip plane");

    const auto matrix = glm::rotate(glm::mat4(1), 0.6f, glm::vec3(0, 1, 0)) *
        glm::scale(glm::mat4(1), glm::vec3(-2, 3, 0.5f));
    const auto flat = MakeRenderBounds({-1, -2, 0}, {1, 2, 0}, matrix);
    Require(flat.Valid() && flat.halfExtent.z > 0 && flat.halfExtent.y == 6,
        "rotated, mirrored flat meshes must produce a valid enclosing box");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Require(!MakeRenderBounds({nan, 0, 0}, {1, 1, 1}, matrix).Valid() &&
        !MakeRenderBounds({2, 0, 0}, {1, 1, 1}, matrix).Valid() &&
        IntersectsBounds(view, MakeRenderBounds({}, {}, matrix)),
        "missing or malformed bounds must fail open");
}

static void TestPortalShadowCache() {
    Require(ChoosePortalShadowResolution(0.18f, 1024) == 1024 &&
        ChoosePortalShadowResolution(0.18f, 2048) == 2048 &&
        ChoosePortalShadowResolution(0.21f, 1024) == 2048 &&
        ChoosePortalShadowResolution(0.13f, 2048) == 1024,
        "small portal shadows need separate promotion and demotion thresholds");
    Require(ChoosePortalShadowResolution(0.40f, 2048) == 2048 &&
        ChoosePortalShadowResolution(0.40f, 4096) == 4096 &&
        ChoosePortalShadowResolution(0.45f, 2048) == 4096 &&
        ChoosePortalShadowResolution(0.35f, 4096) == 2048 &&
        ChoosePortalShadowResolution(0.05f, 1024, true) == 4096,
        "large or crossing portals must keep the appropriate shadow resolution");

    using Action = PortalFarShadowAction;
    const PortalShadowKey base{.resolution = 1024};
    const auto verifyChange = [&](auto change, const char* message) {
        PortalFarShadowHistory history;
        Require(history.Update(base) == Action::Render && history.Update(base) == Action::Store &&
            history.Update(base) == Action::Restore, "a stationary portal must populate then reuse its far shadow");
        auto changed = base;
        change(changed);
        Require(history.Update(changed) == Action::Render && history.Update(changed) == Action::Store &&
            history.Update(changed) == Action::Restore, message);
        history.Reset();
        Require(history.Update(changed) == Action::Render, "a recreated shadow cache must never restore old depth");
    };
    verifyChange([](auto& key) { key.camera[3][0] = 1.0f; }, "camera movement must refresh the cached shadow");
    verifyChange([](auto& key) { key.lightVP[3][0] = 1.0f; }, "a changed light projection must refresh the cached shadow");
    verifyChange([](auto& key) { ++key.lightEntityId; }, "a different primary light must refresh the cached shadow");
    verifyChange([](auto& key) { key.resolution = 2048; }, "a different raster resolution must refresh the cached shadow");
    verifyChange([](auto& key) { key.bias.x = 1.0f; }, "a changed raster bias must refresh the cached shadow");
    verifyChange([](auto& key) { ++key.casterFingerprint; }, "different rigid casters must refresh the cached shadow");
    verifyChange([](auto& key) { ++key.skinFingerprint; }, "a different skinned pose must refresh the cached shadow");
    verifyChange([](auto& key) { ++key.resourceRevision; }, "changed shadow resources must refresh the cached shadow");

    PortalFarShadowHistory moving;
    for (int i = 0; i < 8; ++i) {
        auto key = base;
        key.camera[3][0] = float(i);
        Require(!moving.TrackCamera(key.camera), "moving views must skip the full light-space cache scan");
        Require(moving.Update(key) == Action::Render, "moving views must avoid repeatedly writing the cache");
    }
    auto stationary = base;
    stationary.camera[3][0] = 7.f;
    Require(moving.TrackCamera(stationary.camera), "a stopped camera must resume checking all far casters");
    moving.Reset();
    Require(!moving.TrackCamera(stationary.camera), "reset must invalidate the remembered portal eye");
}

int main() {
    try {
        TestRigidDrawOrder();
        std::puts("PASS dense and sparse instance groups, overrides and stable source ordering");
        TestFrustumPlanes();
        std::puts("PASS Vulkan near/far planes, padding, jitter, portal clip, and conservative bounds");
        TestIndexedSnapshot();
        std::puts("PASS indexed camera and spotlight sets match ordered linear scans through edits and ID reuse");
        TestPortalShadowCache();
        std::puts("PASS portal shadow coverage hysteresis and far cascade cache invalidation");
        UserState state;
        auto sceneState = state.Scene();
        SceneManager scene;
        scene.SetState(&sceneState); scene.Init();
        TestHlod(scene);
        std::puts("PASS spatial HLOD, simplification, visibility, edits, shadow casters and retirement");
        SceneRenderer renderer(&scene);
        const glm::vec3 receiverPosition(0, 0, -5), casterPosition(5, 0, -5);
        const auto receiver = Import(scene, "receiver", receiverPosition, 0);
        const auto caster = Import(scene, "offscreen-caster", casterPosition, 1);
        const auto hidden = Import(scene, "hidden", casterPosition, 2);
        hidden.set<EntityStatus>({false, false});
        const auto emissive = Import(scene, "emissive", casterPosition, 3);
        emissive.set<LayerComponent>({RenderLayer::Emissive});
        const auto hiddenParent = scene.get_world().entity("hidden-parent").set<EntityStatus>({false, false});
        const auto child = Import(scene, "hidden-child", casterPosition, 4);
        child.child_of(hiddenParent);

        const auto projection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
        const auto cameraFrustum = BuildFrustum(projection);
        const auto visible = renderer.BuildOpaque({&cameraFrustum});
        Require(Contains(visible, receiver) && !Contains(visible, caster), "fixture must cull the offscreen caster but retain its receiver");
        const auto candidates = renderer.LastFrustumCandidates(), count = renderer.LastFrustumVisible();
        Require(candidates == 3 && count == 1, "main camera statistics must describe camera-visible geometry");
        const auto shadow = renderer.BuildShadowCasters();
        Require(Contains(shadow, caster) && Contains(shadow, receiver), "offscreen casters must survive camera culling");
        Require(!Contains(shadow, hidden) && !Contains(shadow, child) && !Contains(shadow, emissive), "hidden entities, hidden descendants and non-casting layers stay excluded");
        Require(renderer.LastFrustumCandidates() == candidates && renderer.LastFrustumVisible() == count, "shadow extraction must not overwrite camera statistics");

        LightComponent sun;
        sun.type = LightType::Directional; sun.primaryDirectional = true;
        sun.direction = {-1, 0, 0}; // caster -> visible receiver along the light ray
        auto lighting = BuildSceneLighting({{1, "MainSun", glm::mat4(1), sun}});
        const auto frame = BuildDirectionalShadowFrame(lighting.directional, glm::mat4(1), glm::radians(60.0f), 1, 0.1f, 100);
        const auto projectedReceiver = frame.cascades.lightVP[0] * glm::vec4(receiverPosition, 1);
        const auto projectedCaster = frame.cascades.lightVP[0] * glm::vec4(casterPosition, 1);
        Require(glm::length(glm::vec2(projectedReceiver - projectedCaster)) < 0.0001f && projectedCaster.z < projectedReceiver.z,
            "offscreen fixture must occlude the visible receiver in the production directional shadow projection");
        Require(std::abs(projectedCaster.x) < 1 && std::abs(projectedCaster.y) < 1 && projectedCaster.z >= 0 && projectedReceiver.z <= 1,
            "fixture must be inside the directional shadow volume");
        const auto spotVP = compute_spotlight_matrix({10, 0, -5}, {-1, 0, 0}, 30, 20);
        const auto spotReceiver = spotVP * glm::vec4(receiverPosition, 1);
        const auto spotCaster = spotVP * glm::vec4(casterPosition, 1);
        Require(glm::length(glm::vec2(spotReceiver / spotReceiver.w - spotCaster / spotCaster.w)) < 0.0001f &&
            spotCaster.z / spotCaster.w < spotReceiver.z / spotReceiver.w,
            "the same offscreen caster must also occlude the receiver in the production spotlight projection");
        auto otherCamera = glm::lookAt(glm::vec3(0, 0, -10), receiverPosition, glm::vec3(0, 1, 0));
        const auto portalFrustum = BuildFrustum(projection * otherCamera);
        Require(!Contains(renderer.BuildOpaque({&portalFrustum}), caster), "portal camera must independently cull the caster");
        Require(Contains(renderer.BuildShadowCasters(), caster), "portal shadows must have the same unculled caster source");
        std::vector<RenderBatch> frameCandidates;
        std::vector<RenderBatch> frameCasters;
        scene.CollectRigidRenderCandidates(frameCandidates, true);
        const auto mainDraws = scene.SelectRigidRenderBatches(frameCandidates, {&cameraFrustum}, &frameCasters);
        const auto portalDraws = scene.SelectRigidRenderBatches(frameCandidates, {&portalFrustum, 0, false});
        Require(Contains(mainDraws, receiver) && Contains(frameCasters, caster) &&
            !Contains(mainDraws, caster) && !Contains(portalDraws, caster),
            "shared candidates must preserve independent camera and shadow visibility");
        Require(scene.LastFrustumCandidates() == candidates && scene.LastFrustumVisible() == count,
            "portal selection from a shared snapshot must retain main view statistics");
        const auto unculled = renderer.BuildOpaque({});
        auto expected = unculled;
        std::erase_if(expected, [](const auto& batch) { return !batch.castShadow; });
        Require(shadow.size() == expected.size(), "caster set must match the culling-disabled reference");
        for (const auto& batch : shadow) Require(std::ranges::any_of(expected, [&](const auto& ref) {
            return ref.entityId == batch.entityId && ref.meshIndex == batch.meshIndex && ref.transform == batch.transform;
        }), "shadow geometry must remain identical with camera culling on or off");
        std::puts("PASS real scene: offscreen directional/spot caster, independent portal views, visibility rules and unchanged view statistics");

        Require(std::ranges::any_of(frameCasters, [&](const auto& batch) {
            return batch.entityId == caster.id() && batch.meshIndex == 1;
        }), "shared shadow preparation must retain the original mesh");
        const auto animated = Import(scene, "offscreen-skinned", casterPosition, 5);
        SkinComponent skin;
        skin.boneMatrices = {glm::translate(glm::mat4(1), glm::vec3(0, 1, 0))};
        animated.set<SkinComponent>(skin);
        glm::mat4 bones[8]; size_t boneCount = 0;
        auto skinned = renderer.BuildSkinned(bones, 8, boneCount);
        Require(Contains(skinned, animated) && boneCount == 1 && skinned[0].boneBaseIndex == 0 && bones[0] == skin.boneMatrices[0],
            "offscreen animated casters must retain the matching uploaded bone slice");
        Require(!Contains(renderer.BuildShadowCasters(), animated), "animated casters must not be duplicated in the static shadow list");
        animated.set<EntityStatus>({false, false});
        Require(renderer.BuildSkinned(bones, 8, boneCount).empty(), "hidden animated geometry must remain excluded");
        Require(SceneRenderer{}.BuildShadowCasters().empty(), "empty scene has no shadow casters");
        std::puts("PASS real scene: shadow preparation and offscreen skinning preserve mesh and bone contracts");
        const auto shifted = Import(scene, "offset-bounds", {5, 0, -5}, 6, {-5.25f, -0.25f, -0.25f},
            {-4.75f, 0.25f, 0.25f});
        scene.CollectRigidRenderCandidates(frameCandidates, true);
        const auto draws = scene.SelectRigidRenderBatches(frameCandidates, {&cameraFrustum}, &frameCasters);
        const auto selected = std::ranges::find_if(draws, [&](const auto& batch) { return batch.entityId == shifted.id(); });
        Require(selected != draws.end() && selected->meshIndex == 6 && std::abs(selected->bounds.center.x) < 0.001f,
            "visible geometry must use its transformed mesh bounds even with an offscreen origin");
        std::puts("PASS shared candidates cull against transformed mesh bounds");
        return 0;
    } catch (const std::exception& error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}

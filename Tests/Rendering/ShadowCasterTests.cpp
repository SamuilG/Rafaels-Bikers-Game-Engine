// Regression against the real Flecs scene extraction and production CSM math.
#include "Runtime/Renderer/RenderUtilities/PortalShadowCache.hpp"
#include "Runtime/Renderer/RenderUtilities/RigidDrawStream.hpp"
#include "Runtime/Scene/SceneRenderer.hpp"
#include "Runtime/Scene/SceneManager.hpp"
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
        Require(moving.Update(key) == Action::Render, "moving views must avoid repeatedly writing the cache");
    }
}

int main() {
    try {
        TestRigidDrawOrder();
        std::puts("PASS dense and sparse instance groups, overrides and stable source ordering");
        TestFrustumPlanes();
        std::puts("PASS Vulkan near/far planes, padding, jitter, portal clip, and conservative bounds");
        TestPortalShadowCache();
        std::puts("PASS portal shadow coverage hysteresis and far cascade cache invalidation");
        UserState state;
        auto sceneState = state.Scene();
        SceneManager scene;
        scene.SetState(&sceneState); scene.Init();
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

#include "Runtime/Animation/AnimationSystem.hpp"
#include "Runtime/Event/EventSystem.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace engine;

void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void TestRiders() {
    auto resource = std::make_shared<ModelAsset>();
    auto& model = resource->model;
    model = load_engine_model_glb("Assets/Models/character.glb");
    resource->skeleton = std::make_shared<SkeletonAsset>(model);
    Require(model.animations.empty() && model.scenes.size() == 2 && model.skins.at(0).joints.size() == 49,
        "Wrong rider fixture");
    for (const auto& mesh : model.meshes) {
        Require(mesh.positions.size() == mesh.jointIndices.size() && mesh.positions.size() == mesh.jointWeights.size(),
            "Invalid vertex stream length");
        for (auto w : mesh.jointWeights)
            Require(std::abs(glm::dot(w, glm::vec4(1)) - 1.f) < 1e-5f && w.x >= w.y && w.y >= w.z && w.z >= w.w,
                "Skin weights must retain four strongest normalized influences");
    }
    SceneManager scene;
    scene.Init();
    AnimationSystem system;
    system.set_scene_manager(&scene);
    auto& world = scene.get_world();
    auto rider = scene.load_animated_model(model, 0, 0, resource);
    auto other = scene.load_animated_model(model, 0, 0, resource);
    const auto a = rider.get<SkinComponent>().instance;
    const auto b = other.get<SkinComponent>().instance;
    Require(a != b && a->asset == b->asset && world.count<AnimatorComponent>() == 2 &&
        world.count<SkinComponent>() == 4, "Shared asset with exactly one animator per import");

    const auto bikeModel = load_engine_model_glb("Assets/Models/tbikeWithAnchor.glb");
    auto bike = scene.load_C_model(bikeModel, 90, 2, 2, RenderLayer::Default);
    const auto seat = glm::translate(glm::mat4(1), glm::vec3(0,-.7f,0)) * glm::scale(glm::mat4(1), glm::vec3(2.1f));
    RiderIKComponent ik;
    ik.bikeEntityId = bike.id();
    ik.leanAngleDeg = 35;
    auto add = [&](const char* start, const char* mid, const char* tip, const char* part, glm::vec3 pole) {
        auto& c = ik.chains.emplace_back();
        c.rootBone = start;
        c.midBone = mid;
        c.endBone = tip;
        c.targetEntityId = scene.find_entity(part).id();
        c.localTargetOffset = {0, .06f, 0};
        c.localBikePole = pole;
        Require(c.targetEntityId != 0, "Bike target not found");
    };
    add("LeftArm", "LeftForeArm", "LeftHand", "handle_left_4", {.8f,.6f,.3f});
    add("RightArm", "RightForeArm", "RightHand", "handle_right_5", {-.8f,.6f,.3f});
    add("LeftUpLeg", "LeftLeg", "LeftFoot", "pedal_left_8", {.45f,.2f,.4f});
    add("RightUpLeg", "RightLeg", "RightFoot", "pedal_right_9", {-.45f,.2f,.4f});
    // Drive the second instance to catch global first-match name lookup.
    other.set<RiderIKComponent>(ik);
    world.defer_begin();
    world.each([&](flecs::entity e, const SkinComponent& sc) {
        if (sc.instance == b) e.set<RiderBinding>({bike.id(), seat});
    });
    world.defer_end();
    auto rest = a->globals;
    scene.Update(0);
    system.Update(0);
    Require(a->globals == rest && a->globals != b->globals, "Rider affects the wrong skeleton");
    for (const auto& chain : other.get<RiderIKComponent>().chains) {
        int end = b->asset->FindNode(chain.endBone);
        auto p = glm::vec3(other.get<WorldTransform>().matrix * b->globals.at(end)[3]);
        Require(glm::distance(p, chain.worldTarget) < .003f, "Rider hand or foot missed target");
    }

    std::vector<glm::mat4> buffer(99, glm::mat4(42.f));
    size_t written = 0;
    auto draws = scene.get_skinned_batches(buffer.data(), 98, written);
    Require(draws.size() == 4 && written == 98 && buffer[98] == glm::mat4(42.f), "Wrong palette size");
    for (auto& draw : draws) {
        const auto& palette = world.entity(draw.entityId).get<SkinComponent>().Palette();
        Require(draw.boneCount == 49 && draw.boneBaseIndex + draw.boneCount <= written &&
            std::equal(palette.begin(), palette.end(), buffer.begin() + draw.boneBaseIndex),
            "Shared palette offset mismatch");
    }
    draws = scene.get_skinned_batches(buffer.data(), 49, written);
    Require(written == 49 && draws.size() == 2 && scene.SkippedSkinDraws() == 2, "Overflow draws not dropped");
    draws = scene.get_skinned_batches(buffer.data(), 48, written);
    Require(written == 0 && draws.empty(), "Part of an oversized palette submitted");
    auto solved = b->globals;
    scene.DestroyEntity(other);
    scene.Update(0);
    system.Update(0);
    Require(solved == b->globals && world.count<RiderIKComponent>() == 1, "Rider IK lost with first mesh");
    Require(world.count<AnimatorComponent>() == 2 && world.count<SkinComponent>() == 3, "Owner not promoted");
    std::puts("PASS real GLB, rider IK, actor isolation, ownership, shared palettes and overflow");
}

void TestRootAxes() {
    EngineModel model;
    const auto x = glm::angleAxis(glm::radians(50.f), glm::vec3(1,0,0));
    const auto y = glm::angleAxis(glm::radians(75.f), glm::vec3(0,1,0));
    const auto last = y * x;
    model.nodes = {{-1, glm::mat4(1), "Root"}};
    model.skins.push_back({{0}, {}, 0});
    model.meshes.resize(1);
    model.materials.resize(1);
    model.scenes.push_back({0, glm::mat4(1), "Part", 0, 0});
    EngineAnimation clip;
    clip.duration = 1.f;
    clip.samplers.push_back({{0, .5f, 1}, {{0,0,0,1}, {x.x,x.y,x.z,x.w}, {last.x,last.y,last.z,last.w}}, 0});
    clip.samplers.push_back({{0, 1}, {{0,0,0,0}, {1,2,3,0}}, 0});
    clip.channels = {{0,0,1}, {1,0,0}};
    model.animations.push_back(clip);
    SceneManager scene;
    scene.Init();
    AnimationSystem system;
    system.set_scene_manager(&scene);
    const auto owner = scene.load_animated_model(model, 0, 0);
    auto& player = owner.get<AnimatorComponent>().Controller();
    player.looping = false;
    player.rootMotionNode = 0;
    player.extractRootRotation = true;
    system.Update(.5f);
    system.Update(.5f);
    const auto world = owner.get<WorldTransform>().matrix;
    Require(glm::distance(glm::vec3(world[3]), glm::vec3(1,2,3)) < 1e-4f &&
        std::abs(glm::dot(glm::quat_cast(world), last)) > .9999f,
        "Multiple root axes must compose in source order without rotating the translation twice");
    std::puts("PASS multi-axis root rotation and translation");
}

void TestMotionAndEvents() {
    EngineModel model;
    model.nodes = {{-1, glm::mat4(1), "Root"}, {0, glm::translate(glm::mat4(1), {1.f,0.f,0.f}), "Elbow"},
                   {1, glm::translate(glm::mat4(1), {1.f,0.f,0.f}), "Tip"}};
    model.skins.push_back({{0,1,2}, {}, 0});
    model.meshes.resize(1);
    model.materials.resize(1);
    model.scenes.assign(2, {0, glm::mat4(1), "Part", 0, 0});
    model.animations.push_back({"Move", {{{0,1}, {{0,0,0,0},{4,0,0,0}}, 0}}, {{0,0,0}}, 1.f});

    SceneManager scene;
    scene.Init();
    EventSystem events;
    AnimationSystem system;
    system.SetEventSystem(&events);
    system.set_scene_manager(&scene);
    auto owner = scene.load_animated_model(model, 0, 0);
    auto rig = owner.get<AnimatorComponent>().instance;
    auto& animator = rig->animator;
    animator.rootMotionNode = 0;
    animator.events = {{0, .2f, "step"}};
    int received = 0, deferred = 0;
    events.Subscribe(EventType::Custom, [&](Event&) { ++deferred; });
    events.Subscribe(EventType::AnimationMarker, [&](Event& e) {
        const auto& marker = static_cast<AnimationMarkerEvent&>(e);
        Require(marker.entityId == owner.id() && marker.marker == "step", "Animation event payload");
        ++received;
        events.QueueEvent(std::make_unique<CustomEvent>("step-sound"));
    });
    auto parent = scene.get_world().entity().set<LocalTransform>({glm::translate(glm::mat4(1), {5.f,0.f,0.f})})
        .set<WorldTransform>({glm::mat4(1)});
    scene.get_world().defer_begin();
    scene.get_world().each([&](flecs::entity e, const SkinComponent&) { e.child_of(parent); });
    scene.get_world().defer_end();
    scene.RefreshTransforms();
    rig->preview = animator;
    rig->previewPlaying = true;
    system.UpdateEditor(.25f);
    events.Update(0);
    Require(received == 0 && animator.currentTime == 0 && rig->preview->currentTime == .25f &&
        owner.get<LocalTransform>().matrix[3].x == 0, "Preview changed authored time or applied motion/events");
    rig->preview.reset();
    rig->previewPlaying = false;
    rig->chains.push_back({0, 1, 2, {7,1,0}, {6,1,0}, 1, false, true});
    system.Update(.25f);
    events.Update(0);
    Require(received == 1 && deferred == 0 && animator.currentTime == .25f, "Extra or missing tick/marker");
    Require(glm::length(rig->pose[0].translation) < 1e-6f, "Root motion was applied twice");
    scene.get_world().each([&](flecs::entity e, const SkinComponent&) {
        auto transform = e.get<WorldTransform>().matrix;
        Require(transform[3].x == 6.f && e.get<LocalTransform>().matrix[3].x == 1.f,
            "Root motion or group transform not applied once to each part");
        Require(glm::distance(glm::vec3(transform * rig->globals[2][3]), glm::vec3(7,1,0)) < .001f,
            "World-space IK used stale pre-motion transform");
    });
    rig->constraints.push_back({0, glm::vec3(0), glm::vec3(0)});
    system.Update(0);
    Require(std::abs(rig->pose[0].rotation.w) > .9999f, "Rotation limit not applied after IK");
    animator.Pause();
    system.Update(1.f);
    events.Update(0);
    Require(received == 1 && deferred == 1 && animator.currentTime == .25f, "Paused playback or deferred events");
    std::puts("PASS ECS marker dispatch, root motion, constraints, preview isolation and world-space IK");
}
}

int main() {
    try {
        TestRiders();
        TestMotionAndEvents();
        TestRootAxes();
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "FAIL %s\n", ex.what());
        return 1;
    }
}


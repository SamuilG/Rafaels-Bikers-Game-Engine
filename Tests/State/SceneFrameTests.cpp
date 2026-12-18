#include "Runtime/Scene/SceneFrameUpdate.hpp"
#include "Runtime/Scene/EntityValidity.hpp"
#include "Runtime/Scene/TransformPropagation.hpp"
#include "Runtime/Core/FrameScheduler.hpp"

#if !defined(FLECS_DEBUG) || defined(NDEBUG) || defined(FLECS_NDEBUG)
#error Entity validity regressions must run with real Flecs Debug assertions enabled.
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace engine;

namespace {
    void Require(bool condition, const std::string& message) {
        if (!condition) {
            std::fprintf(stderr, "FAIL: %s\n", message.c_str());
            std::exit(1);
        }
    }

    void Near(double actual, double expected, const char* message) {
        Require(std::isfinite(actual) && std::abs(actual - expected) < 0.000001,
            std::string(message) + " actual=" + std::to_string(actual) + " expected=" + std::to_string(expected));
    }

    struct LocalPosition { float x = 0; };
    struct WorldPosition { float x = 0; };

    struct Scene {
        flecs::world world;
        int simulationCalls = 0;
        int intervalCalls = 0;
        int transformCalls = 0;
        float transformDt = -1;
        flecs::system transformSystem;
        flecs::entity editedEntity;

        Scene() {
            world.system("OrdinarySimulation").run([this](flecs::iter&) { ++simulationCalls; });
            world.system("IntervalSimulation").interval(0.1f)
                .run([this](flecs::iter&) { ++intervalCalls; });
            transformSystem = world.system<const LocalPosition, WorldPosition>("TransformPropagation")
                .each([this](flecs::iter& it, size_t, const LocalPosition& local, WorldPosition& output) {
                    ++transformCalls;
                    transformDt = it.delta_time();
                    output.x = local.x;
                });
            editedEntity = world.entity("EditorMovedEntity")
                .set<LocalPosition>({1.0f}).set<WorldPosition>({-1.0f});
        }

        void Advance(const FrameExecution& frame, int count) {
            for (int index = 0; index < count; ++index)
                UpdateSceneWorld(world, transformSystem, frame, 0.05f);
        }

        void CheckStopped(const FrameExecution& frame) {
            Require(!frame.runSimulationSystems, "test must supply a stopped production frame plan");
            const auto before = *world.get_info();
            const int beforeSimulation = simulationCalls;
            const int beforeInterval = intervalCalls;
            const int beforeTransform = transformCalls;
            // A full second of paused updates would fire many timer callbacks if
            // world.progress were mistakenly called, even with time_scale = 0.
            for (int index = 0; index < 20; ++index) {
                const float position = 20.0f + static_cast<float>(index);
                editedEntity.set<LocalPosition>({position});
                UpdateSceneWorld(world, transformSystem, frame, 0.05f);
                Near(editedEntity.get<WorldPosition>().x, position,
                    "editor transform edits still propagate in a stopped frame");
                Near(transformDt, 0.0, "stopped transform propagation receives zero simulation time");
            }
            Require(simulationCalls == beforeSimulation && intervalCalls == beforeInterval,
                "stopped frames call neither ordinary simulation systems nor interval timers");
            Require(transformCalls == beforeTransform + 20, "only transform propagation runs once per stopped frame");
            const auto after = *world.get_info();
            Near(after.world_time_total, before.world_time_total, "scaled world clock remains frozen");
            Near(after.world_time_total_raw, before.world_time_total_raw, "raw timer clock remains frozen");
            Require(after.frame_count_total == before.frame_count_total,
                "paused editor updates never enter the Flecs world progression pipeline");
        }
    };

    FrameExecution BeginWithoutReload(GameFlowController& flow) {
        return FrameScheduler::BeginFrame(flow, [] {
            Require(false, "unexpected reload request");
            return false;
        });
    }

    void TestPauseFreezesWorldAndResumesTimers() {
        Scene scene;
        GameFlowController flow;
        Require(flow.Request(GameFlowCommand::Start), "queue start");
        auto frame = BeginWithoutReload(flow);
        scene.Advance(frame, 10);
        Require(scene.simulationCalls == 10 && scene.intervalCalls > 0 && scene.transformCalls == 10,
            "real world progression executes simulation, interval timers and transforms before pause");
        Require(flow.Request(GameFlowCommand::Pause), "queue pause");
        frame = BeginWithoutReload(flow);
        scene.CheckStopped(frame);
        const auto beforeResume = *scene.world.get_info();
        const int beforeSimulation = scene.simulationCalls;
        const int beforeInterval = scene.intervalCalls;
        Require(flow.Request(GameFlowCommand::Resume), "queue resume");
        frame = BeginWithoutReload(flow);
        scene.Advance(frame, 4);
        Require(scene.simulationCalls == beforeSimulation + 4 && scene.intervalCalls > beforeInterval,
            "ordinary systems and interval timers both resume with Playing simulation");
        Near(scene.world.get_info()->world_time_total - beforeResume.world_time_total, 0.2,
            "resume advances only supplied simulation time without catching up paused wall time");
        Near(scene.world.get_info()->delta_time_raw, 0.05,
            "interval timers receive the supplied frame delta on resume");
        std::puts("PASS real Flecs pause freezes ordinary systems, interval timers and both clocks while editor transforms propagate");
    }

    void TestMenuAndSettingsKeepOnlyTransformsAlive() {
        Scene scene;
        GameFlowController flow;
        scene.CheckStopped(BeginWithoutReload(flow));
        Require(flow.Request(GameFlowCommand::Start), "queue start from menu");
        scene.Advance(BeginWithoutReload(flow), 3);
        Require(flow.Request(GameFlowCommand::OpenSettings), "queue independent settings pause");
        const auto settings = BeginWithoutReload(flow);
        Require(settings.flowState == GameFlowState::Playing && settings.settingsOpen,
            "Settings pauses a flow that remains nominally Playing");
        scene.CheckStopped(settings);
        Require(flow.Request(GameFlowCommand::CloseSettings), "queue settings close");
        const int before = scene.simulationCalls;
        scene.Advance(BeginWithoutReload(flow), 1);
        Require(scene.simulationCalls == before + 1, "closing settings resumes actual ECS simulation");
        std::puts("PASS MainMenu and Playing-with-Settings allow transform editing without ECS simulation or timer updates");
    }

    void TestReloadCompletionKeepsWorldStopped() {
        Scene scene;
        GameFlowController flow;
        Require(flow.Request(GameFlowCommand::Start), "queue first scene start");
        scene.Advance(BeginWithoutReload(flow), 3);
        Require(flow.Request(GameFlowCommand::Restart), "queue a successful scene rebuild");
        int reloads = 0;
        const auto reloaded = FrameScheduler::BeginFrame(flow, [&] { ++reloads; return true; });
        Require(reloads == 1 && flow.CanSimulate() && reloaded.flowState == GameFlowState::Playing &&
            reloaded.reloadHandled && !reloaded.runSimulationSystems,
            "successful reload publishes Playing but still suppresses the completion frame");
        scene.CheckStopped(reloaded);
        const int before = scene.simulationCalls;
        scene.Advance(BeginWithoutReload(flow), 1);
        Require(scene.simulationCalls == before + 1 && reloads == 1,
            "world resumes on the following frame without consuming the reload again");
        std::puts("PASS successful reload's Playing state cannot bypass its stopped ECS frame gate");
    }

    void TestTransformCache() {
        TransformPropagation cache;
        flecs::world world;
        const auto system = cache.Install(world);
        auto changes = world.query_builder<const WorldTransform>().detect_changes().build();
        auto pose = [](float x) {
            glm::mat4 m(1.0f);
            m[3].x = x;
            return m;
        };
        const auto root = world.entity();
        const auto empty = world.entity().child_of(root);
        const auto parent = world.entity().child_of(empty);
        auto child = [&](float x) {
            return world.entity().child_of(parent)
                .set<LocalTransform>({pose(x)}).set<WorldTransform>({pose(-1)});
        };
        auto a = child(2), b = child(5);
        // Match the children's archetype first and give the parent no cached world pose.
        parent.set<LocalTransform>({pose(10)});
        auto scale = pose(3);
        scale[0].x = 2;
        root.set<LocalTransform>({scale}).set<WorldTransform>({pose(-1)});
        GameFlowController flow;
        const auto stopped = BeginWithoutReload(flow);
        auto update = [&] { UpdateSceneWorld(world, system, stopped, 0.05f); };
        auto check = [&](flecs::entity e, float x) {
            Near(e.get<WorldTransform>().matrix[3].x, x, "cached hierarchy world position");
        };
        update();
        check(a, 27); check(b, 33);
        Require(changes.changed(), "initial transforms are visible to readers");
        changes.run([](flecs::iter& it) { while (it.next()) {} });
        Require(!changes.changed(), "world reader acknowledges current table versions");
        update();
        Require(!changes.changed(), "unchanged transform tables stay clean");

        auto& local = a.get_mut<LocalTransform>();
        auto& derived = b.get_mut<WorldTransform>();
        update();
        Require(!changes.changed(), "taking a mutable reference should not dirty a clean transform table");
        local.matrix = pose(4);
        derived.matrix = pose(-2);
        update();
        check(a, 31); check(b, 33);
        Require(changes.changed(), "direct unnotified local edits dirty derived world poses");
        derived.matrix = pose(-5);
        update();
        check(b, 33);

        root.get_mut<LocalTransform>().matrix = pose(100);
        world.progress(0.01f);
        check(root, 100); check(a, 114); check(b, 115);
        a.child_of(root);
        update();
        check(a, 104); check(b, 115);
        b.destruct();
        auto replacement = child(7);
        update();
        check(replacement, 117);
        parent.remove<LocalTransform>();
        update();
        check(replacement, 107);
        std::puts("PASS transform cache skips clean tables and handles direct edits, ancestors, reparenting and recycled rows");
    }

    void TestEmptyEntityHandles() {
        flecs::world world;
        const flecs::entity nullHandle;
        const auto emptySelection = world.entity(flecs::entity_t{0});
        const auto missingEntity = world.lookup("MissingEditorSelection");
        Require(nullHandle.id() == 0, "default entity handle has no entity ID");
        Require(emptySelection.id() == 0 && emptySelection.world() == world.c_ptr(),
            "empty editor selection retains a real world with entity ID zero");
        Require(missingEntity.id() == 0 && missingEntity.world() == world.c_ptr(),
            "missing lookup retains a real world with entity ID zero");
        Require(!IsEntityAlive(nullHandle), "default null handle is safely rejected");
        Require(!IsEntityAlive(emptySelection), "world-backed empty selection is safely rejected");
        Require(!IsEntityAlive(missingEntity), "failed lookup is safely rejected");
        std::puts("PASS real Flecs Debug safely rejects null, zero-ID selection and missing lookup handles");
    }

    void TestAliveAndDeletedEntityHandles() {
        flecs::world world;
        auto entity = world.entity("SelectedEntity");
        const flecs::entity_view selection = entity;
        Require(IsEntityAlive(entity) && IsEntityAlive(selection),
            "live entity and retained editor selection are accepted");
        Require(IsEntityAlive(world.lookup("SelectedEntity")), "successful name lookup is accepted");
        entity.destruct();
        Require(!IsEntityAlive(selection), "selection becomes invalid after the entity is deleted");
        Require(!IsEntityAlive(world.lookup("SelectedEntity")), "deleted name lookup is safely rejected");
        std::puts("PASS real Flecs live selections are accepted and deleted selections are rejected");
    }

    void TestRecycledEntityDoesNotReviveSelection() {
        flecs::world world;
        auto original = world.entity();
        const flecs::entity_view oldSelection = original;
        const auto oldId = original.id();
        original.destruct();
        const auto replacement = world.entity();
        Require((oldId & ECS_ENTITY_MASK) == (replacement.id() & ECS_ENTITY_MASK),
            "real Flecs recycles the deleted entity's slot for this regression");
        Require(oldId != replacement.id(), "recycled entity has a new generation");
        Require(IsEntityAlive(replacement), "replacement entity is alive");
        Require(!IsEntityAlive(oldSelection), "a recycled slot does not revive an old editor selection");
        std::puts("PASS recycled Flecs entity slots keep stale-generation editor selections invalid");
    }
}

int main() {
    TestPauseFreezesWorldAndResumesTimers();
    TestMenuAndSettingsKeepOnlyTransformsAlive();
    TestReloadCompletionKeepsWorldStopped();
    TestTransformCache();
    TestEmptyEntityHandles();
    TestAliveAndDeletedEntityHandles();
    TestRecycledEntityDoesNotReviveSelection();
    std::puts("PASS all 7 production scene frame/entity validity regression groups (real Flecs Debug, no GPU/window)");
}

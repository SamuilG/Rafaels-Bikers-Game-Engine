#include "Runtime/UserState/UserState.hpp"
#include "Runtime/UserState/StateViews.hpp"
#include "Runtime/UserState/FrameExecution.hpp"
#include "Runtime/Core/FrameScheduler.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace engine;

static_assert(std::is_same_v<decltype(std::declval<PlayerController&>().State()), const PlayerState&>);
static_assert(std::is_same_v<decltype(std::declval<CameraController&>().State()), const CameraState&>);
static_assert(!std::is_invocable_v<decltype(&PlayerController::Die), decltype(std::declval<RendererStateView>().player)>);
static_assert(!std::is_invocable_v<decltype(&PlayerController::Die), decltype(std::declval<RuntimeUiStateView>().player)>);
static_assert(std::is_same_v<decltype(std::declval<GameplayState>().frame), const FrameExecution&>);
static_assert(std::is_same_v<decltype(std::declval<SceneStateView>().frame), const FrameExecution&>);
static_assert(std::is_same_v<decltype(std::declval<RendererStateView>().frame), const FrameExecution&>);

namespace {
    constexpr float kDt = 1.0f / 60.0f;

    void Require(bool condition, const std::string& message) {
        if (!condition) {
            std::fprintf(stderr, "FAIL: %s\n", message.c_str());
            std::exit(1);
        }
    }
    void Near(float actual, float expected, float tolerance, const char* message) {
        Require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
            std::string(message) + " actual=" + std::to_string(actual) + " expected=" + std::to_string(expected));
    }
    void SameVector(const glm::vec3& actual, const glm::vec3& expected, const char* message) {
        for (int axis = 0; axis < 3; ++axis) Near(actual[axis], expected[axis], 0.0001f, message);
    }
    void SameMatrix(const glm::mat4& actual, const glm::mat4& expected, const char* message) {
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row) Near(actual[column][row], expected[column][row], 0.0001f, message);
    }
    void FiniteCamera(const CameraController& camera) {
        const auto& state = camera.State();
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                Require(std::isfinite(state.camera2world[column][row]), "camera transform stays finite");
        Require(std::isfinite(state.cameraFov) && std::isfinite(state.targetFov) &&
            std::isfinite(state.Yaw) && std::isfinite(state.Pitch) && std::isfinite(state.Distance),
            "camera lens and orbit stay finite");
    }
    void Settle(CameraController& camera, const PlayerController& player, int frames = 300) {
        for (int frame = 0; frame < frames; ++frame) camera.Update(kDt, CameraInput{}, player.State());
        FiniteCamera(camera);
    }
    PortalCameraRequest PortalRequest() {
        PortalCameraRequest request;
        request.entrySurface = glm::mat4(1.0f);
        request.exitSurface = glm::translate(glm::mat4(1.0f), glm::vec3(20.0f, 0.0f, 0.0f));
        request.portalMap = request.exitSurface * glm::rotate(glm::mat4(1.0f), glm::pi<float>(), glm::vec3(0, 1, 0));
        request.mappedFollowTarget = glm::vec3(20.0f, 0.0f, 1.0f);
        return request;
    }

    void TestPlayerLifeCycle() {
        PlayerController player;
        Require(player.CanControl() && player.State().isAlive, "new player can be controlled");
        player.UnlockJump(); player.UnlockHorn(); player.UnlockRadio();
        player.PublishMotion(42.0f, 0.6f, 0.1f, 0.2f, glm::vec3(1, 2, 3));
        const auto beforeDeath = player.State().motionResetRevision;
        Require(player.Die(), "gameplay death request is accepted once");
        Require(!player.CanControl() && player.State().deathCount == 1 &&
            player.State().motionResetRevision > beforeDeath, "death disables control and invalidates drive history");
        player.UpdateEffects(0.08f);
        const auto deathRevision = player.State().motionResetRevision;
        Require(!player.Die(), "duplicate death is rejected");
        Near(player.State().deathTimer, 0.08f, 0.0001f, "duplicate death preserves elapsed effects");
        Require(player.State().deathCount == 1 && player.State().motionResetRevision == deathRevision,
            "duplicate death preserves count and motion revision");
        player.SetControlEnabled(true);
        player.PublishMotion(50.0f, 0.8f, 0.0f, 0.0f);
        Require(!player.CanControl() && !player.State().isAlive, "control or telemetry updates cannot revive player");
        Require(player.Respawn(1.2f, glm::vec3(7, 8, 9)), "only explicit respawn restores player");
        Require(player.CanControl() && !player.State().isExtremeSpeed && player.State().deathCount == 1,
            "respawn restores control and clears velocity without erasing death count");
        Require(player.State().jumpEnabled && player.State().hornEnabled && player.State().radioEnabled,
            "respawn retains collected abilities");
        SameVector(player.State().position, glm::vec3(7, 8, 9), "respawn publishes checkpoint position");
        Near(player.State().bikeYaw, 1.2f, 0.0001f, "respawn publishes checkpoint heading");
        const auto respawnRevision = player.State().motionResetRevision;
        Require(!player.Respawn(2.0f) && player.State().motionResetRevision == respawnRevision,
            "duplicate respawn cannot reset a live player");
        player.ResetForNewRun();
        Require(player.CanControl() && player.State().deathCount == 0 && !player.State().jumpEnabled &&
            !player.State().hornEnabled && !player.State().radioEnabled &&
            player.State().motionResetRevision > respawnRevision, "new run resets gameplay and invalidates old drive input");
        std::puts("PASS player death/respawn idempotence, abilities, checkpoints and new-run reset");
    }

    void TestPlayerEffectsAndMotion() {
        PlayerController player;
        player.SetControlEnabled(false);
        const auto disabledRevision = player.State().motionResetRevision;
        player.SetControlEnabled(false);
        Require(player.State().motionResetRevision == disabledRevision, "repeated control suppression does not reset every frame");
        player.PublishMotion(-36.0f, 0.4f, 0.2f, 0.3f, glm::vec3(4, 5, 6));
        Require(!player.CanControl() && player.State().isExtremeSpeed, "disabled control still accepts extreme-speed telemetry");
        player.NotifyTeleported(1.1f, glm::vec3(9, 10, 11));
        Require(player.State().motionResetRevision > disabledRevision && !player.CanControl(),
            "teleport invalidates pedal/steering history without re-enabling control");
        Near(player.State().bikeSpeed, 36.0f, 0.0001f, "teleport preserves speed");
        Near(player.State().bikeSteerAngle, 0, 0.0001f, "teleport clears steering history");
        SameVector(player.State().position, glm::vec3(9, 10, 11), "teleport publishes new position");
        const auto resetTeleportRevision = player.State().motionResetRevision;
        player.NotifyTeleported(1.2f, glm::vec3(12, 13, 14), true);
        Require(player.State().motionResetRevision == resetTeleportRevision,
            "momentum-preserving teleport keeps the accumulated drive state");
        Near(player.State().bikeSpeed, 36.0f, 0.0001f, "momentum-preserving teleport keeps extreme speed");
        SameVector(player.State().position, glm::vec3(12, 13, 14),
            "momentum-preserving teleport still publishes its destination");
        player.PublishMotion(35.99f, 0, 0, 0);
        Require(!player.State().isExtremeSpeed, "dropping below the threshold clears extreme speed");
        SameVector(player.State().position, glm::vec3(12, 13, 14), "motion-only feedback preserves position");
        player.Die();
        player.UpdateEffects(0.16f);
        Near(player.State().deathFactor, 1, 0.0001f, "death effect reaches its peak");
        for (const float dt : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()}) player.UpdateEffects(dt);
        Near(player.State().deathTimer, 0.16f, 0.0001f, "inactive or invalid simulation time does not advance effects");
        player.UpdateEffects(4.0f);
        Require(player.State().deathFactor > 0 && player.State().deathFactor < 1, "death effect decays over simulation time");
        player.UpdateEffects(10.0f);
        Near(player.State().deathFactor, 0, 0.0001f, "death effect finishes");
        Require(!player.State().isAlive, "finishing a visual effect never revives the player");
        std::puts("PASS player motion feedback, control suppression, teleport and simulation-owned death effects");
    }

    void TestCameraCannotControlPlayerLife() {
        PlayerController player;
        CameraController camera;
        camera.SetOrbit(0.2f, 0.3f, 6.0f, true);
        for (int pass = 0; pass < 2; ++pass) {
            if (pass == 1) player.Die();
            const bool alive = player.State().isAlive;
            const auto revision = player.State().motionResetRevision;
            for (int repeat = 0; repeat < 4; ++repeat) {
                camera.RequestFree(); camera.Update(kDt, CameraInput{}, player.State());
                Require(camera.State().mode == CameraMode::Free && !camera.FreeFlightOwnsDriveInput(),
                    "ordinary Free camera preserves drive input routing");
                Require(camera.ToggleGameplayCamera() && camera.State().mode == CameraMode::Follow &&
                    !camera.FreeFlightOwnsDriveInput(), "gameplay toggle restores Follow and releases drive input");
                Require(camera.ToggleGameplayCamera() && camera.State().mode == CameraMode::Free &&
                    camera.FreeFlightOwnsDriveInput(), "gameplay toggle gives the free camera drive input");
                Require(player.State().isAlive == alive && player.CanControl() == alive &&
                    player.State().motionResetRevision == revision, "camera mode never revives or suppresses player control");
                Require(camera.ToggleGameplayCamera() && camera.State().mode == CameraMode::Follow &&
                    !camera.FreeFlightOwnsDriveInput(), "returning to Follow restores drive input");
            }
        }
        std::puts("PASS camera switching cannot revive the player or disable riding permission");
    }

    void TestIndependentGameplayCameras() {
        PlayerState player;
        CameraController camera;
        Require(camera.ApplySettings(CameraSettings{}, glm::mat4(1), player), "load a Follow scene");
        camera.InitializeGameplayCameras(player);
        Require(camera.State().mode == CameraMode::Follow, "gameplay starts on the player camera");
        const auto follow = camera.State();
        Require(camera.ToggleGameplayCamera() && camera.State().mode == CameraMode::Free &&
            camera.FreeFlightOwnsDriveInput(), "toggle gives Free the view and movement input");
        const auto start = camera.State();
        Require(glm::length(start.camera2world[3] - follow.camera2world[3]) > 0.001f,
            "Free starts away from the player camera");

        CameraInput flight;
        flight.localMove = {0, 0, -6};
        flight.lookDelta = {0.4f, 0.2f};
        flight.fovDelta = -12;
        flight.distanceDelta = 3;
        const glm::vec3 travel(8, 1, -3);
        player.position += travel;
        camera.Update(kDt, flight, player);
        const auto parked = camera.State();
        Near(glm::length(parked.camera2world[3] - start.camera2world[3]), 6 * kDt, 0.0001f,
            "Free moves only by its own input");
        Require(glm::length(parked.camera2world[2] - start.camera2world[2]) > 0.001f &&
            parked.cameraFov < start.cameraFov, "Free turns and zooms");
        const auto chase = camera.PlayerCameraState();
        Require(chase.mode == CameraMode::Follow, "player camera remains in Follow during flight");
        SameMatrix(chase.camera2world, glm::translate(glm::mat4(1), travel) * follow.camera2world,
            "background Follow tracks only the rider, ignoring flight controls");
        Near(chase.cameraFov, follow.cameraFov, 0.0001f, "Free zoom leaves Follow unchanged");

        Require(camera.ToggleGameplayCamera() && camera.State().mode == CameraMode::Follow,
            "toggle returns to the player");
        SameMatrix(camera.State().camera2world, chase.camera2world, "Follow resumes at the updated pose");
        camera.SetOrbit(0.7f, 0.3f, 12, true);
        camera.SetFov(42);
        camera.Update(kDt, {}, player);
        const auto adjusted = camera.State();
        camera.InitializeGameplayCameras(player);
        const auto* scanner = camera.FreeCameraState();
        Require(scanner && scanner->mode == CameraMode::Free, "scanner remains available in Follow");
        SameMatrix(scanner->camera2world, parked.camera2world, "scan frustum stays with the parked camera");
        Near(scanner->cameraFov, parked.cameraFov, 0.0001f, "scan frustum uses the free lens");
        Require(camera.ToggleGameplayCamera() && camera.State().mode == CameraMode::Free, "resume Free");
        SameMatrix(camera.PlayerCameraState().camera2world, adjusted.camera2world, "retain adjusted Follow");
        SameMatrix(camera.State().camera2world, parked.camera2world, "retain Free position and direction");
        Near(camera.State().cameraFov, parked.cameraFov, 0.0001f, "retain Free lens");
        Near(camera.State().targetFov, parked.targetFov, 0.0001f, "retain Free zoom target");

        auto portal = PortalRequest();
        portal.teleportImmediately = true;
        Require(camera.BeginPortal(portal), "the rider can teleport during flight");
        SameMatrix(camera.State().camera2world, parked.camera2world, "portal moves only the player camera");
        Require(camera.BeginCinematic() && !camera.ToggleGameplayCamera(), "cinematic retains priority");
        camera.EndCinematic();
        SameMatrix(camera.State().camera2world, parked.camera2world, "cinematic restores free camera");
        camera.ResetFollow();
        Require(camera.ToggleGameplayCamera(), "resume flight after respawn");
        SameMatrix(camera.State().camera2world, parked.camera2world, "respawn only resets the follow camera");

        camera.ResetForNewRun();
        Require(camera.State().mode == CameraMode::Follow && !camera.FreeFlightOwnsDriveInput() && !camera.FreeCameraState(),
            "new run releases flight controls");
        CameraSettings scene;
        scene.mode = CameraMode::Free;
        scene.automaticFov = false;
        scene.fov = 63;
        const auto authored = glm::translate(glm::mat4(1), glm::vec3(31, 7, -9));
        Require(camera.ApplySettings(scene, authored, player), "load a Free scene after reset");
        camera.InitializeGameplayCameras(player);
        Require(camera.FreeFlightOwnsDriveInput() && camera.PlayerCameraState().mode == CameraMode::Follow,
            "authored Free opens on the scanner with a separate player camera");
        Require(camera.ToggleGameplayCamera(), "visit Follow");
        Require(camera.ToggleGameplayCamera() && camera.State().mode == CameraMode::Free, "visit scene Free");
        SameMatrix(camera.State().camera2world, authored, "new scene replaces the previous Free pose");
        Near(camera.State().cameraFov, scene.fov, 0.0001f, "new scene supplies the Free lens");
        std::puts("PASS independent gameplay cameras preserve flight and track the rider across toggles");
    }

    void TestExtremeSpeedAcrossCameraModes() {
        PlayerController player;
        CameraController camera;
        camera.SetOrbit(0.0f, 0.25f, 6.0f, true);
        for (const auto mode : {CameraMode::Follow, CameraMode::Free, CameraMode::Portal, CameraMode::Cinematic}) {
            camera.EndCinematic(); camera.CancelPortal();
            if (mode == CameraMode::Follow) camera.RequestFollow();
            if (mode == CameraMode::Free) camera.RequestFree();
            if (mode == CameraMode::Portal) Require(camera.BeginPortal(PortalRequest()), "portal accepts takeover");
            if (mode == CameraMode::Cinematic) Require(camera.BeginCinematic(), "cinematic accepts takeover");
            for (const float speed : {36.0f, 12.0f, -40.0f, 0.0f}) {
                player.PublishMotion(speed, 0, 0, 0);
                Require(player.State().isExtremeSpeed == (std::abs(speed) >= 36.0f),
                    "physics telemetry updates extreme speed before camera runs");
                camera.Update(kDt, CameraInput{}, player.State());
                Require(player.State().isExtremeSpeed == (std::abs(speed) >= 36.0f),
                    "any active camera leaves player telemetry authoritative");
                FiniteCamera(camera);
            }
        }
        std::puts("PASS extreme speed enters and exits independently of every camera mode");
    }

    void TestManualLensAndOrbit() {
        PlayerController player;
        CameraController camera;
        camera.SetOrbit(0.1f, 0.2f, 4.0f, true);
        camera.SetFov(43.0f);
        camera.SetOrbit(0.8f, 0.5f, 18.0f);
        camera.Update(kDt, CameraInput{}, player.State());
        Require(camera.State().Distance > 4 && camera.State().Distance < 18,
            "follow distance converges rather than jumping to the new target");
        Settle(camera, player);
        Near(camera.State().Distance, 18, 0.01f, "manual distance converges");
        Near(camera.State().Yaw, 0.8f, 0.01f, "manual yaw converges");
        Near(camera.State().Pitch, 0.5f, 0.01f, "manual pitch converges");
        Near(camera.State().cameraFov, 43, 0.01f, "manual FOV survives automatic follow updates");
        Require(!camera.State().automaticFov, "manual lens disables automatic lens ownership");
        player.PublishMotion(45, 0, 0, 0.1f);
        Settle(camera, player);
        Near(camera.State().targetFov, 43, 0.01f, "extreme-speed presentation cannot overwrite the manual lens target");
        camera.RequestFree();
        const float beforeZoom = camera.State().cameraFov;
        CameraInput input; input.fovDelta = 12;
        camera.Update(kDt, input, player.State());
        Require(camera.State().cameraFov > beforeZoom, "Free mode applies lens input to actual FOV");
        Near(camera.State().targetFov, 55, 0.001f, "lens input changes the persistent target");
        Settle(camera, player);
        Near(camera.State().cameraFov, 55, 0.01f, "Free lens converges to the manual target");
        camera.RequestFollow();
        Settle(camera, player);
        Near(camera.State().cameraFov, 43, 0.01f, "Follow restores its own manual lens after editing the Free lens");
        std::puts("PASS persistent manual lens/orbit targets and smooth Follow/Free camera updates");
    }

    void TestAutomaticFollowLensAfterFree() {
        PlayerController player;
        CameraController camera;
        CameraSettings savedFree;
        savedFree.mode = CameraMode::Free;
        savedFree.automaticFov = false;
        savedFree.fov = 75.0f;
        Require(camera.ApplySettings(savedFree, glm::mat4(1.0f), player.State()), "accept the legacy Free camera settings");
        CameraInput freeZoom;
        freeZoom.fovDelta = -10.0f;
        camera.Update(kDt, freeZoom, player.State());
        Settle(camera, player);
        Near(camera.State().cameraFov, 65.0f, 0.01f, "Free keeps its chosen lens while editing");

        Require(camera.RequestFollow() && camera.State().automaticFov, "entering Follow restores automatic FOV");
        Settle(camera, player);
        const float nearFov = camera.State().cameraFov;
        CameraInput scroll;
        scroll.distanceDelta = 36.0f;
        camera.Update(kDt, scroll, player.State());
        Require(camera.State().Distance > 5.0f && camera.State().cameraFov < nearFov,
            "distance and field of view start changing together");
        Settle(camera, player);
        Near(camera.State().Distance, 41.0f, 0.01f, "scroll pulls the camera back");
        Require(camera.State().cameraFov < nearFov - 40.0f, "pulling back narrows the visible field of view");

        scroll.distanceDelta = -36.0f;
        camera.Update(kDt, scroll, player.State());
        Settle(camera, player);
        Near(camera.State().cameraFov, nearFov, 0.01f, "moving closer restores the wider lens");
        Require(camera.ApplySettings(savedFree, glm::mat4(1.0f), player.State()), "reload the authored Free lens");
        camera.ResetFollow();
        Require(camera.State().automaticFov, "respawn restores the automatic Follow lens from Free");
        Near(camera.State().cameraFov, nearFov, 0.01f, "respawn uses the lens for the restored follow distance");
        std::puts("PASS follow FOV narrows with scroll after entering Follow from a fixed Free camera");
    }

    void TestFollowZoomFraming() {
        PlayerState player;
        CameraSettings settings;
        CameraController camera;
        Require(camera.ApplySettings(settings, glm::mat4(1.0f), player), "initialize the ordinary follow camera");
        const auto halfHeight = [](const CameraState& state) {
            return state.Distance * std::tan(glm::radians(state.cameraFov * 0.5f));
        };
        const float initialFraming = halfHeight(camera.State());
        const float initialFov = camera.State().cameraFov;
        CameraInput scroll;
        scroll.distanceDelta = camera.FollowScrollDelta(1.0f);
        Require(scroll.distanceDelta > 1.0f && scroll.distanceDelta < 2.0f, "the first notch makes a fine distance adjustment");
        camera.Update(kDt, scroll, player);

        CameraController lensAtRenderedDistance;
        settings.distance = camera.State().Distance;
        Require(lensAtRenderedDistance.ApplySettings(settings, glm::mat4(1.0f), player), "preview the current orbit");
        Near(camera.State().cameraFov, lensAtRenderedDistance.State().cameraFov, 0.01f,
            "the lens follows the rendered boom during a scroll, not the unsmoothed distance request");
        for (int i = 0; i < 120; ++i) camera.Update(kDt, {}, player);
        Require(initialFraming / halfHeight(camera.State()) > 0.75f, "one notch keeps the rider readable");

        scroll.distanceDelta = camera.FollowScrollDelta(-1.0f);
        camera.Update(kDt, scroll, player);
        for (int i = 0; i < 120; ++i) camera.Update(kDt, {}, player);
        Near(camera.State().Distance, 5.0f, 0.01f, "opposite wheel notches restore the starting distance");
        Near(camera.State().cameraFov, initialFov, 0.01f, "opposite wheel notches restore the starting lens");

        camera.SetOrbit(0.0f, 0.0f, 70.0f);
        float previousSpan = halfHeight(camera.State());
        float previousFov = camera.State().cameraFov;
        for (int i = 0; i < 160; ++i) {
            camera.Update(kDt, {}, player);
            const float span = halfHeight(camera.State());
            Require(span >= previousSpan - 0.0001f && camera.State().cameraFov <= previousFov + 0.0001f,
                "pullback continually reveals more world with no reversal in apparent rider size");
            previousSpan = span;
            previousFov = camera.State().cameraFov;
        }
        Near(camera.State().Distance, 70.0f, 0.01f, "follow zoom preserves its far reach");
        Near(camera.State().cameraFov, 20.0f, 0.01f, "follow zoom preserves its far lens");
        Require(camera.FollowScrollDelta(-1.0f) < -10.0f, "far wheel steps keep an appreciable response");
        std::puts("PASS follow zoom uses fine near steps and synchronized, monotonic perspective framing");
    }

    void TestFreeMovementAndInactiveTime() {
        PlayerController player;
        CameraController camera;
        camera.RequestFree();
        const glm::mat4 original = glm::translate(glm::mat4(1), glm::vec3(3, 4, 5));
        Require(camera.SetFreeTransform(original), "set free-camera transform");
        CameraInput input; input.localMove = glm::vec3(0, 0, -6);
        input.allowFreeMovement = false;
        camera.Update(kDt, input, player.State());
        SameMatrix(camera.State().camera2world, original, "input suppression prevents free-camera translation");
        input.allowFreeMovement = true;
        camera.Update(kDt, input, player.State());
        SameVector(glm::vec3(camera.State().camera2world[3]), glm::vec3(3, 4, 4.9f),
            "free movement consumes a velocity and dt exactly once");
        const auto frozen = camera.State();
        input.lookDelta = glm::vec2(0.8f, 0.2f); input.fovDelta = 15;
        camera.Update(0, input, player.State());
        SameMatrix(camera.State().camera2world, frozen.camera2world, "zero dt does not rotate or move the camera");
        Near(camera.State().cameraFov, frozen.cameraFov, 0.0001f, "zero dt does not advance lens smoothing");
        FiniteCamera(camera);
        std::puts("PASS free movement units, explicit input suppression and zero-time stability");
    }

    void TestCinematicPriorityAndRecovery() {
        PlayerController player;
        for (const bool startFree : {false, true}) {
            CameraController camera;
            camera.SetOrbit(0.3f, 0.4f, 7, true);
            camera.SetFov(51);
            Settle(camera, player);
            if (startFree) camera.RequestFree();
            camera.SetFov(63); // Take over while the gameplay lens is still in transition.
            const auto before = camera.State();
            const glm::mat4 shot = glm::translate(glm::mat4(1), glm::vec3(20, 30, 40));
            Require(!camera.SetCinematicTransform(shot, 38), "gameplay cameras reject cinematic samples");
            SameMatrix(camera.State().camera2world, before.camera2world, "rejected takeover preserves the pose");
            Near(camera.State().cameraFov, before.cameraFov, 0, "rejected takeover preserves the active lens");
            Near(camera.State().targetFov, before.targetFov, 0, "rejected takeover preserves the target lens");
            Require(camera.BeginCinematic(), "cinematic starts");
            const auto opening = glm::translate(shot, glm::vec3(0, 0, 2));
            Require(camera.SetCinematicTransform(opening, 38), "cinematic accepts a pose and lens together");
            SameMatrix(camera.State().camera2world, opening, "the cinematic pose takes effect immediately");
            Near(camera.State().cameraFov, 38, 0, "the cinematic lens takes effect immediately");
            Near(camera.State().targetFov, 38, 0, "the lens target matches the active sample");
            Require(camera.SetCinematicTransform(shot), "cinematic director supplies the active pose");
            Require(!camera.RequestFollow() && !camera.RequestFree() && !camera.BeginPortal(PortalRequest()),
                "cinematic rejects lower-priority mode and portal requests");
            CameraInput input; input.lookDelta = glm::vec2(1); input.localMove = glm::vec3(10); input.fovDelta = 20;
            camera.Update(kDt, input, player.State());
            SameMatrix(camera.State().camera2world, shot, "normal input cannot overwrite a cinematic shot");
            Near(camera.State().cameraFov, 38, 0, "pose-only updates and normal input preserve the lens");
            Near(camera.State().targetFov, 38, 0, "pose-only updates and normal input preserve the lens target");
            camera.EndCinematic();
            Require(camera.State().mode == before.mode && !camera.State().portalCameraActive,
                "cinematic ends at the original basic mode");
            SameMatrix(camera.State().camera2world, before.camera2world, "cinematic restores the gameplay pose");
            Near(camera.State().cameraFov, before.cameraFov, 0, "cinematic restores the in-flight lens");
            Near(camera.State().targetYaw, before.targetYaw, 0.0001f, "cinematic restores orbit yaw target");
            Near(camera.State().targetPitch, before.targetPitch, 0.0001f, "cinematic restores orbit pitch target");
            Near(camera.State().targetDistance, before.targetDistance, 0.0001f, "cinematic restores distance target");
            Near(camera.State().targetFov, before.targetFov, 0.0001f, "cinematic restores manual lens target");
            const auto restored = camera.State().camera2world;
            camera.EndCinematic();
            SameMatrix(camera.State().camera2world, restored, "ending an already-ended cinematic is harmless");
        }
        std::puts("PASS cinematic priority, input isolation and original Follow/Free target recovery");
    }

    void TestCinematicLensValidation() {
        CameraController camera;
        const auto before = camera.State();
        Require(camera.BeginCinematic(), "cinematic starts for lens validation");
        const auto shot = glm::translate(glm::mat4(1), glm::vec3(2, 3, 4));
        for (float fov : {10.0f, 120.0f, 42.5f}) {
            Require(camera.SetCinematicTransform(shot, fov), "cinematic accepts the full vertical FOV range");
            Near(camera.State().cameraFov, fov, 0, "current FOV follows each lens sample");
            Near(camera.State().targetFov, fov, 0, "target FOV follows each lens sample");
        }
        for (float fov : {9.99f, 120.01f, std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
            Require(!camera.SetCinematicTransform(glm::mat4(1), fov), "cinematic rejects an invalid FOV");
        auto invalid = shot;
        invalid[3][1] = std::numeric_limits<float>::quiet_NaN();
        Require(!camera.SetCinematicTransform(invalid, 55), "cinematic rejects a nonfinite pose");
        SameMatrix(camera.State().camera2world, shot, "invalid samples preserve the last pose");
        Near(camera.State().cameraFov, 42.5f, 0, "invalid samples preserve the last FOV");
        Near(camera.State().targetFov, 42.5f, 0, "invalid samples preserve the last FOV target");
        camera.EndCinematic();
        Require(camera.State().automaticFov == before.automaticFov, "automatic lens policy survives takeover");
        std::puts("PASS cinematic lens bounds and atomic rejection of invalid samples");
    }

    void TestPortalCancellationAndPreemption() {
        PlayerController player;
        CameraController camera;
        camera.SetOrbit(0.5f, 0.3f, 9, true);
        camera.RequestFree();
        const auto original = camera.State();
        Require(camera.BeginPortal(PortalRequest()), "portal accepts Free-camera takeover");
        Require(camera.State().mode == CameraMode::Portal && camera.State().portalCameraActive, "portal owns the camera");
        Require(!camera.RequestFollow() && !camera.RequestFree(), "ordinary mode requests cannot interrupt portal traversal");
        camera.Update(kDt, CameraInput{}, player.State());
        FiniteCamera(camera);
        camera.CancelPortal();
        Require(camera.State().mode == CameraMode::Free && !camera.State().portalCameraActive, "cancel restores original Free mode");
        Require(camera.State().targetDistance > 0 && camera.State().targetDistance <= original.Distance,
            "portal cancellation retains a finite bounded traversal distance");
        Require(camera.BeginPortal(PortalRequest()), "portal can start again after cancellation");
        Require(camera.BeginCinematic(), "higher-priority cinematic preempts a portal");
        Require(!camera.State().portalCameraActive, "preempted portal is invalidated");
        camera.EndCinematic();
        Require(camera.State().mode == CameraMode::Free && !camera.State().portalCameraActive,
            "cinematic completion restores base mode without reviving a stale portal");
        camera.CancelPortal();
        Require(camera.State().mode == CameraMode::Free, "late portal cancellation leaves the restored mode intact");
        std::puts("PASS portal cancellation and cinematic preemption cannot restore an invalid portal");
    }

    void TestPortalHandoffAndImmediateTeleport() {
        for (const bool startFree : {false, true}) {
            PlayerController player;
            CameraController camera;
            camera.SetOrbit(0, 0, 5, true);
            camera.SetFov(52);
            camera.Update(kDt, CameraInput{}, player.State());
            if (startFree) camera.RequestFree();
            auto request = PortalRequest();
            request.mappedFollowTarget = glm::vec3(20, 0, 0);
            Require(camera.BeginPortal(request), "begin traversal before the camera crosses the entry plane");
            player.PublishMotion(0, 0, 0, 0, glm::vec3(20, 0, 10));
            int frames = 0;
            while (camera.State().portalCameraActive && frames < 30) {
                camera.Update(kDt, CameraInput{}, player.State());
                FiniteCamera(camera);
                ++frames;
            }
            Require(frames >= 1 && frames < 30 && !camera.State().portalCameraActive,
                "camera crossing completes portal handoff before the portal reaches the near plane");
            Require(camera.State().mode == (startFree ? CameraMode::Free : CameraMode::Follow),
                "natural portal completion restores the original basic mode");
            Near(camera.State().targetFov, 52, 0.0001f, "portal handoff retains the manual lens preference");
            Near(camera.State().portalCameraTimer, 0, 0.0001f, "finished portal clears its timer");
            Require(camera.State().Distance > 0 && camera.State().Distance <= 5.001f,
                "handoff preserves a bounded, nonzero camera boom");
            request.teleportImmediately = true;
            const float distanceBeforeTeleport = camera.State().Distance;
            const float targetDistanceBeforeTeleport = camera.State().targetDistance;
            Require(camera.BeginPortal(request), "immediate teleport accepts the mapped camera pose");
            Require(!camera.State().portalCameraActive &&
                camera.State().mode == (startFree ? CameraMode::Free : CameraMode::Follow),
                "instant teleport does not force Follow or leave a portal takeover active");
            Near(camera.State().Distance, distanceBeforeTeleport, 0.0001f,
                "instant teleport preserves the current camera distance");
            Near(camera.State().targetDistance, targetDistanceBeforeTeleport, 0.0001f,
                "instant teleport preserves the camera distance target");
            FiniteCamera(camera);
        }
        std::puts("PASS natural portal handoff and immediate teleport restore Follow/Free without stale takeover state");
    }

    void TestMovingPortalOrbit() {
        const auto exitFrame = glm::translate(glm::mat4(1), glm::vec3(30, 2, 10)) *
            glm::rotate(glm::mat4(1), glm::radians(-90.0f), glm::vec3(0, 1, 0));
        const auto gate = glm::scale(glm::mat4(1), glm::vec3(6.3f, 6.3f, 1.0f));
        const auto map = exitFrame * glm::rotate(glm::mat4(1), glm::pi<float>(), glm::vec3(0, 1, 0));
        const auto through = [&](glm::vec3 p) { return glm::vec3(map * glm::vec4(p, 1.0f)); };
        for (const float dt : {1.0f / 30.0f, 1.0f / 60.0f, 1.0f / 120.0f}) {
            for (const bool fast : {true, false}) {
                PlayerController player;
                player.SetBikeScale(0.75f);
                const float speed = fast ? 30.0f : 12.0f;
                const glm::vec3 start(0.0f, 0.0f, speed * dt);
                player.PublishMotion(speed, 0, 0, 0, start);
                CameraController camera;
                camera.SetOrbit(0, glm::radians(15.0f), 5, true);
                if (!fast) camera.SetFov(52);
                Settle(camera, player);
                CameraInput turn;
                turn.lookDelta = {0.10f, 0.04f};
                camera.Update(dt, turn, player.State());
                CameraController uninterrupted = camera;
                PortalCameraRequest request;
                request.entrySurface = gate;
                request.exitSurface = exitFrame * gate;
                request.portalMap = map;
                request.teleportImmediately = fast;
                const glm::vec3 correction(0, 0, -0.32f);
                request.exitCorrection = glm::mat3(map) * correction;
                request.mappedFollowTarget = through(camera.State().followTargetPos - start + correction);
                Require(camera.BeginPortal(request), "accept a moving rider through an upright rotated portal");
                const auto step = [&](glm::vec3 pos) {
                    player.PublishMotion(speed, 0, 0, 0, pos);
                    uninterrupted.Update(dt, {}, player.State());
                    player.PublishMotion(speed, glm::half_pi<float>(), 0, 0, through(pos));
                    camera.Update(dt, {}, player.State());
                    const auto& state = camera.State();
                    const auto view = state.portalCameraActive ? map * state.camera2world : state.camera2world;
                    Near(state.Pitch, uninterrupted.State().Pitch, 0.0001f, "one physics step must not flatten the chase pitch");
                    SameMatrix(view, map * uninterrupted.State().camera2world,
                        "camera boom, shoulder offset and pending orbit motion stay continuous");
                    Near(state.cameraFov, uninterrupted.State().cameraFov, 0.0001f, "the portal does not restart the lens transition");
                };
                step(correction);
                Require(camera.State().portalCameraActive != fast, "only an ordinary crossing waits for the camera");
                if (!fast) {
                    Require(!camera.PortalExitBackfaceToSkip(), "the camera at the entrance still sees both backfaces");
                    step({0, 0, -4.70f});
                }
                const auto skip = camera.PortalExitBackfaceToSkip();
                Require(skip.has_value(), "the eye has handed off just behind the exit");
                SameMatrix(*skip, request.exitSurface, "only the traversed exit is suppressed");
                step({0, 0, fast ? -0.35f : -4.73f});
                Require(camera.PortalExitBackfaceToSkip().has_value(), "continue hiding the exit while approaching it");
                auto cancelled = camera;
                cancelled.CancelPortal();
                Require(!cancelled.PortalExitBackfaceToSkip(), "cancellation clears the transient exit");
                auto reset = camera;
                reset.ResetFollow();
                Require(!reset.PortalExitBackfaceToSkip(), "respawn clears the transient exit");
                auto reversed = camera;
                auto retreat = player.State();
                retreat.position -= glm::vec3(exitFrame[2]) * 0.1f;
                reversed.Update(dt, {}, retreat);
                Require(!reversed.PortalExitBackfaceToSkip(), "reversing restores the backface before timeout");
                step({0, 0, -5.1f});
                Require(!camera.State().portalCameraActive, "the camera has handed off to the exit");
                Require(!camera.PortalExitBackfaceToSkip(), "passing the exit restores its normal backface");
                step({0, 0, -5.1f - speed * dt});
            }
        }
        std::puts("PASS scaled rider and angled portal preserve the moving chase camera at 30, 60 and 120 Hz");
    }

    void TestPortalLongBoom() {
        PlayerController player;
        player.SetBikeScale(0.75f);
        player.PublishMotion(12, 0, 0, 0, {0, 0, 0.2f});
        CameraController camera;
        camera.SetOrbit(0, glm::radians(15.0f), 30.0f, true);
        Settle(camera, player);
        auto request = PortalRequest();
        request.mappedFollowTarget = glm::vec3(request.portalMap *
            glm::vec4(camera.State().followTargetPos - glm::vec3(0, 0, 0.52f), 1));
        const auto mappedAxis = glm::vec3(request.portalMap * camera.State().camera2world[2]);
        Require(camera.BeginPortal(request), "accept a zoomed-out camera");
        float distance = camera.State().Distance;
        Near(distance, 30.0f, 0.0001f, "a long boom starts at its existing distance");
        for (int i = 0; i < 90 && camera.State().portalCameraActive; ++i) {
            player.PublishMotion(12, glm::pi<float>(), 0, 0, {20, 0, 0.32f + i * 0.2f});
            camera.Update(kDt, {}, player.State());
            const auto& state = camera.State();
            Require(state.Distance <= distance + 0.0001f && state.Distance >= 7.999f,
                "long camera still pulls inward toward its eight metre limit");
            distance = state.Distance;
            const auto pose = state.portalCameraActive ? request.portalMap * state.camera2world : state.camera2world;
            SameVector(glm::vec3(pose[2]), mappedAxis, "automatic pull-in must keep its heading through the handoff");
            SameVector(glm::vec3(pose[3]), player.State().position + glm::vec3(-0.75f, 0.45f, 0) + mappedAxis * distance,
                "automatic pull-in keeps the scaled shoulder on the correct side");
        }
        Require(!camera.State().portalCameraActive && distance < 10.0f, "the long boom reaches the exit");
        std::puts("PASS portal pull-in preserves the camera axis and scaled shoulder on a long boom");
    }

    void TestGroupedStateAndViews() {
        UserState state;
        state.render.bloomStrength = 0.75f;
        state.render.iblEnabled = false;
        state.editor.renderMode = 7;
        state.editor.showCameraPanel = true;
        state.editor.activeParticleIndex = 4;
        state.editor.isSceneViewportHovered = true;
        state.preferences.showHints = false;
        state.capabilities.wireframeSupported = true;
        state.renderStats.frustumCullingTotalCandidates = 42;
        state.renderOverrides.iblEnabled = true;
        Require(state.renderOverrides.IblEnabled(state.render) && !state.render.iblEnabled,
            "level lighting override does not overwrite the user's render preference");
        state.player.Die();
        state.camera.RequestFree();
        state.camera.SetFov(45);
        Require(state.gameFlow.Request(GameFlowCommand::Start) && state.gameFlow.Request(GameFlowCommand::Restart) &&
            state.gameFlow.CommitPendingRequests() && state.gameFlow.TakeReloadRequest(),
            "session reset occurs inside the committed reload protocol");
        const auto loadingRevision = state.gameFlow.Revision();
        state.ResetSession();
        Require(state.gameFlow.State() == GameFlowState::Loading && state.gameFlow.Revision() == loadingRevision &&
            !state.gameFlow.TakeReloadRequest(), "session reset preserves the consumed flow request");
        Require(state.gameFlow.CompleteReload(true) && state.gameFlow.CanSimulate(), "host can complete after session reset");
        Require(state.player.CanControl() && state.player.State().deathCount == 0 &&
            state.camera.State().mode == CameraMode::Follow && state.camera.State().automaticFov,
            "session reset rebuilds player and camera for a new run");
        Require(!state.renderOverrides.IblEnabled(state.render), "clearing a level override reveals the retained user preference");
        Near(state.render.bloomStrength, 0.75f, 0.0001f, "resetting game controllers preserves rendering settings");
        Require(state.editor.renderMode == 7 && state.editor.showCameraPanel && !state.preferences.showHints,
            "player/camera reset leaves editor configuration and gameplay preference intact");
        Require(state.capabilities.wireframeSupported && state.renderStats.frustumCullingTotalCandidates == 0 &&
            state.editor.activeParticleIndex == -1 && !state.editor.isSceneViewportHovered,
            "reset retains device capabilities but clears measurements and stale scene selection");
        auto ui = state.RuntimeUi();
        Require(&ui.player == &state.player && &ui.preferences == &state.preferences,
            "narrow views reference the composition-root instances");
        std::puts("PASS grouped state separates render preferences, level overrides and editor/game ownership");
    }

    void TestFrameExecutionPlan() {
        GameFlowController flow;
        Require(flow.Request(GameFlowCommand::Start) && flow.CommitPendingRequests(), "start first simulated frame");
        const FrameExecution playing = FrameExecution::Plan(flow, false);
        Require(playing.runGameplay && playing.runSimulationSystems && playing.runPresentation,
            "playing frame runs gameplay, simulation and presentation");
        Require(playing.flowState == GameFlowState::Playing && !playing.settingsOpen &&
            playing.flowRevision == flow.Revision(), "plan snapshots the committed flow generation");

        Require(flow.Request(GameFlowCommand::Pause) && flow.CommitPendingRequests(), "commit pause for following frame");
        const FrameExecution paused = FrameExecution::Plan(flow, false);
        Require(!paused.runGameplay && !paused.runSimulationSystems && paused.runPresentation,
            "paused frame keeps presentation while stopping simulation");

        Require(flow.Request(GameFlowCommand::Resume) && flow.CommitPendingRequests(), "restore Playing for reload gate test");
        const FrameExecution reloaded = FrameExecution::Plan(flow, true);
        Require(reloaded.reloadHandled && !reloaded.runGameplay && !reloaded.runSimulationSystems &&
            reloaded.runPresentation,
            "reload completion prevents a partial old/new simulation frame");
        Require(playing.flowRevision < flow.Revision() && playing.flowState == GameFlowState::Playing &&
            playing.runSimulationSystems, "later state changes never rewrite an existing frame plan");
        std::puts("PASS fixed frame execution gates input, simulation and presentation");
    }

    FrameExecution BeginWithoutReload(GameFlowController& flow) {
        return FrameScheduler::BeginFrame(flow, [] {
            Require(false, "this frame must not begin a scene reload");
            return false;
        });
    }

    void TestVictoryAtFrameBoundary() {
        GameFlowController flow;
        Require(flow.Request(GameFlowCommand::Start), "queue initial start");
        const FrameExecution playing = BeginWithoutReload(flow);
        const auto playingRevision = flow.Revision();
        std::vector<std::string> stages;
        int renderSimulationCount = 0;
        FrameSteps steps;
        const auto record = [&](const char* name, float dt) {
            stages.emplace_back(name);
            Near(dt, kDt, 0.0001f, "a playing stage receives the frame delta once");
            Require(flow.State() == GameFlowState::Playing && flow.Revision() == playingRevision &&
                playing.flowState == GameFlowState::Playing && playing.runSimulationSystems,
                "every current-frame consumer sees the same committed Playing generation after a victory request");
        };
        steps.gameplay = [&](float dt) {
            record("gameplay", dt);
            Require(flow.Request(GameFlowCommand::Victory), "scene submits Victory during gameplay");
            Require(!flow.Request(GameFlowCommand::Pause), "a later pause cannot displace pending Victory");
        };
        steps.events = [&](float dt) { record("events", dt); };
        steps.physics = [&](float dt) { record("physics", dt); };
        steps.postPhysics = [&](float dt) { record("postPhysics", dt); };
        steps.scene = [&](float dt) { record("scene", dt); };
        steps.animation = [&](float dt) { record("animation", dt); };
        steps.gameEffects = [&](float dt) { record("gameEffects", dt); };
        steps.presentation = [&](float dt) {
            record("presentation", dt);
            if (playing.runSimulationSystems) ++renderSimulationCount;
        };
        steps.audio = [&](float dt) { record("audio", dt); };
        FrameScheduler::Execute(playing, kDt, steps);
        Require(stages == std::vector<std::string>{"gameplay", "events", "physics", "postPhysics", "scene", "animation", "gameEffects", "presentation", "audio"},
            "a scene result cannot split the established frame pipeline between old and new flow");
        Require(renderSimulationCount == 1 && flow.HasPendingRequests(), "render simulation finishes the result-request frame");

        const FrameExecution victory = BeginWithoutReload(flow);
        Require(flow.State() == GameFlowState::Victory && victory.flowState == GameFlowState::Victory &&
            victory.flowRevision == playingRevision + 1 && !victory.runSimulationSystems,
            "Victory becomes authoritative only at the next frame boundary");
        stages.clear();
        const auto forbidden = [](float) { Require(false, "no gameplay or simulation stage may run on a Victory frame"); };
        steps.gameplay = forbidden; steps.events = forbidden; steps.physics = forbidden;
        steps.postPhysics = forbidden; steps.animation = forbidden; steps.gameEffects = forbidden;
        steps.scene = [&](float) { stages.emplace_back("scene"); };
        steps.presentation = [&](float) {
            stages.emplace_back("presentation");
            if (victory.runSimulationSystems) ++renderSimulationCount;
        };
        steps.audio = [&](float) { stages.emplace_back("audio"); };
        FrameScheduler::Execute(victory, kDt, steps);
        Require(stages == std::vector<std::string>{"scene", "presentation", "audio"} && renderSimulationCount == 1,
            "next-frame simulation including render simulation stops while scene presentation and audio stay alive");
        std::puts("PASS gameplay-requested Victory finishes every current-frame stage and stops all next-frame simulation");
    }

    void TestReloadPipelineAndSettingsBoundaries() {
        for (const bool success : {false, true}) {
            UserState state;
            auto gameplayView = state.Gameplay();
            auto sceneView = state.Scene();
            auto rendererView = state.Renderer();
            Require(state.gameFlow.Request(GameFlowCommand::Start), "queue initial start");
            state.frame = BeginWithoutReload(state.gameFlow);
            Require(state.gameFlow.Request(GameFlowCommand::Restart), "queue restart during Playing frame");
            int reloads = 0;
            const auto beforeReload = state.frame;
            state.frame = FrameScheduler::BeginFrame(state.gameFlow, [&] {
                ++reloads;
                Require(state.gameFlow.State() == GameFlowState::Loading && !state.gameFlow.CanSimulate() &&
                    !state.gameFlow.TakeReloadRequest(), "scheduler owns the committed reload once before invoking host work");
                state.ResetSession();
                Require(state.frame.flowRevision == beforeReload.flowRevision,
                    "session reset cannot replace a frame snapshot during reload");
                return success;
            });
            Require(reloads == 1 && state.frame.reloadHandled && !state.frame.runGameplay &&
                !state.frame.runSimulationSystems && state.frame.runPresentation,
                "a completed reload frame never partially simulates either scene");
            Require(state.frame.flowState == (success ? GameFlowState::Playing : GameFlowState::LoadFailed) &&
                state.frame.flowRevision == state.gameFlow.Revision(), "reload plan snapshots the final host result");
            Require(&gameplayView.frame == &state.frame && &sceneView.frame == &state.frame &&
                &rendererView.frame == &state.frame && !rendererView.frame.runSimulationSystems &&
                sceneView.frame.reloadHandled && gameplayView.frame.reloadHandled,
                "views created before reload keep sharing the updated application-owned frame, even when state is Playing");
            std::vector<std::string> stages;
            FrameSteps steps;
            const auto forbidden = [](float) { Require(false, "reload completion cannot run any simulation callback"); };
            steps.gameplay = forbidden; steps.events = forbidden; steps.physics = forbidden;
            steps.postPhysics = forbidden; steps.animation = forbidden; steps.gameEffects = forbidden;
            steps.scene = [&](float) { stages.emplace_back("scene"); };
            steps.presentation = [&](float) {
                stages.emplace_back("presentation");
                Require(!rendererView.frame.runSimulationSystems, "renderer particles/HUD/triggers use the stopped reload plan");
            };
            steps.audio = [&](float) { stages.emplace_back("audio"); };
            FrameScheduler::Execute(state.frame, kDt, steps);
            Require(stages == std::vector<std::string>{"scene", "presentation", "audio"},
                "reload frame preserves presentation without bypassing simulation gates");
            state.frame = BeginWithoutReload(state.gameFlow);
            Require(!state.frame.reloadHandled && state.frame.runSimulationSystems == success && reloads == 1,
                "next frame runs only a successfully loaded scene and never replays reload work");
            Require(gameplayView.frame.runGameplay == success && sceneView.frame.runSimulationSystems == success &&
                rendererView.frame.runSimulationSystems == success,
                "existing subsystem views observe the new frame together without reconstruction");
        }

        GameFlowController flow;
        Require(flow.Request(GameFlowCommand::Start), "queue Playing");
        auto frame = BeginWithoutReload(flow);
        Require(flow.Request(GameFlowCommand::Pause) && flow.Request(GameFlowCommand::OpenSettings),
            "pause and settings may be requested in one input frame");
        Require(frame.runSimulationSystems && flow.CanSimulate(), "pause requests do not change the active simulation frame");
        frame = BeginWithoutReload(flow);
        Require(frame.flowState == GameFlowState::Paused && frame.settingsOpen && !frame.runSimulationSystems,
            "next frame snapshots both independent pause reasons");
        Require(flow.Request(GameFlowCommand::Resume), "resume only the pause reason");
        frame = BeginWithoutReload(flow);
        Require(frame.flowState == GameFlowState::Playing && frame.settingsOpen && !frame.runSimulationSystems,
            "resuming while settings stays open does not resume world simulation");
        Require(flow.Request(GameFlowCommand::CloseSettings), "close the remaining pause reason");
        Require(!frame.runSimulationSystems, "close-settings request cannot thaw the middle of a paused frame");
        frame = BeginWithoutReload(flow);
        Require(frame.runGameplay && frame.runSimulationSystems && !frame.settingsOpen,
            "world simulation resumes together on the following frame");
        std::puts("PASS production frame scheduler owns reload completion, renderer gates and independent pause/settings boundaries");
    }
}

int main() {
    TestPlayerLifeCycle();
    TestPlayerEffectsAndMotion();
    TestCameraCannotControlPlayerLife();
    TestIndependentGameplayCameras();
    TestExtremeSpeedAcrossCameraModes();
    TestManualLensAndOrbit();
    TestAutomaticFollowLensAfterFree();
    TestFollowZoomFraming();
    TestFreeMovementAndInactiveTime();
    TestCinematicPriorityAndRecovery();
    TestCinematicLensValidation();
    TestPortalCancellationAndPreemption();
    TestPortalHandoffAndImmediateTeleport();
    TestMovingPortalOrbit();
    TestPortalLongBoom();
    TestGroupedStateAndViews();
    TestFrameExecutionPlan();
    TestVictoryAtFrameBoundary();
    TestReloadPipelineAndSettingsBoundaries();
    std::puts("PASS all real Player/Camera controller and state-boundary tests (CPU only)");
}

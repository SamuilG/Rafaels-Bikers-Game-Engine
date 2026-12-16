#include "SpaceBikeScene.hpp"

#include "Runtime/Animation/AnimationSystem.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include "Runtime/Event/EventSystem.hpp"
#include "Runtime/Input/InputSystem.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Renderer/RenderUtilities/light.hpp"
#include "Runtime/Scene/model_loader/engine_model.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>
#include <utility>

namespace engine::spacebike {

namespace {

glm::vec3 FromRVec(const JPH::RVec3& value) {
    return glm::vec3(static_cast<float>(value.GetX()), static_cast<float>(value.GetY()),
        static_cast<float>(value.GetZ()));
}

glm::mat4 TransformFromPose(const glm::vec3& position, const glm::quat& rotation) {
    return glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation);
}

EngineMaterial MakeColorMaterial(const glm::vec3& color, float emissiveScale) {
    EngineMaterial material;
    material.baseColorFactor = glm::vec4(color, 1.0f);
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 0.85f;
    material.emissiveFactor = glm::vec4(color * emissiveScale, 0.0f);
    return material;
}

class SimpleMeshBuilder {
public:
    EngineMesh& Mesh() { return mMesh; }

    void AddTriangle(glm::vec3 a, glm::vec3 b, glm::vec3 c, const glm::vec3& outwardHint) {
        glm::vec3 normal = glm::cross(b - a, c - a);
        if (glm::dot(normal, outwardHint) < 0.0f) {
            std::swap(b, c);
            normal = -normal;
        }
        normal = SafeNormalize(normal, SafeNormalize(outwardHint, glm::vec3(0.0f, 1.0f, 0.0f)));
        const uint32_t base = static_cast<uint32_t>(mMesh.positions.size());
        mMesh.positions.push_back(a);
        mMesh.positions.push_back(b);
        mMesh.positions.push_back(c);
        mMesh.normals.push_back(normal);
        mMesh.normals.push_back(normal);
        mMesh.normals.push_back(normal);
        mMesh.texcoords.push_back(glm::vec2(0.0f, 0.0f));
        mMesh.texcoords.push_back(glm::vec2(1.0f, 0.0f));
        mMesh.texcoords.push_back(glm::vec2(0.5f, 1.0f));
        mMesh.indices.push_back(base);
        mMesh.indices.push_back(base + 1);
        mMesh.indices.push_back(base + 2);
    }

    void AddQuad(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c,
        const glm::vec3& d, const glm::vec3& outwardNormal) {
        AddTriangle(a, b, c, outwardNormal);
        AddTriangle(a, c, d, outwardNormal);
    }

    void AddBox(const glm::vec3& min, const glm::vec3& max) {
        const glm::vec3 x0{min.x, min.y, min.z};
        const glm::vec3 x1{min.x, min.y, max.z};
        const glm::vec3 x2{min.x, max.y, max.z};
        const glm::vec3 x3{min.x, max.y, min.z};
        AddQuad(x0, x1, x2, x3, glm::vec3(-1.0f, 0.0f, 0.0f));

        const glm::vec3 y0{max.x, min.y, min.z};
        const glm::vec3 y1{max.x, max.y, min.z};
        const glm::vec3 y2{max.x, max.y, max.z};
        const glm::vec3 y3{max.x, min.y, max.z};
        AddQuad(y0, y1, y2, y3, glm::vec3(1.0f, 0.0f, 0.0f));

        AddQuad(glm::vec3(min.x, min.y, min.z), glm::vec3(max.x, min.y, min.z),
            glm::vec3(max.x, min.y, max.z), glm::vec3(min.x, min.y, max.z),
            glm::vec3(0.0f, -1.0f, 0.0f));
        AddQuad(glm::vec3(min.x, max.y, min.z), glm::vec3(min.x, max.y, max.z),
            glm::vec3(max.x, max.y, max.z), glm::vec3(max.x, max.y, min.z),
            glm::vec3(0.0f, 1.0f, 0.0f));
        AddQuad(glm::vec3(min.x, min.y, min.z), glm::vec3(min.x, max.y, min.z),
            glm::vec3(max.x, max.y, min.z), glm::vec3(max.x, min.y, min.z),
            glm::vec3(0.0f, 0.0f, -1.0f));
        AddQuad(glm::vec3(min.x, min.y, max.z), glm::vec3(max.x, min.y, max.z),
            glm::vec3(max.x, max.y, max.z), glm::vec3(min.x, max.y, max.z),
            glm::vec3(0.0f, 0.0f, 1.0f));
    }

    EngineMesh Finish() {
        if (!mMesh.positions.empty()) {
            mMesh.localAabbMin = mMesh.positions.front();
            mMesh.localAabbMax = mMesh.positions.front();
            for (const auto& position : mMesh.positions) {
                mMesh.localAabbMin = glm::min(mMesh.localAabbMin, position);
                mMesh.localAabbMax = glm::max(mMesh.localAabbMax, position);
            }
        }
        return std::move(mMesh);
    }

private:
    EngineMesh mMesh;
};

// Local +X is forward (clear pointed nose), local +Y is up (tail fin).
EngineMesh GenerateSpaceBikeMesh() {
    SimpleMeshBuilder builder;
    builder.AddBox(glm::vec3(-0.45f, -0.10f, -0.15f), glm::vec3(0.15f, 0.10f, 0.15f));
    builder.AddBox(glm::vec3(-0.42f, 0.10f, -0.025f), glm::vec3(-0.18f, 0.28f, 0.025f));
    builder.AddBox(glm::vec3(-0.40f, -0.02f, 0.15f), glm::vec3(-0.12f, 0.04f, 0.32f));
    builder.AddBox(glm::vec3(-0.40f, -0.02f, -0.32f), glm::vec3(-0.12f, 0.04f, -0.15f));

    const glm::vec3 apex(0.62f, 0.0f, 0.0f);
    const glm::vec3 baseCenter(0.15f, 0.0f, 0.0f);
    const glm::vec3 corners[4] = {
        glm::vec3(0.15f, 0.14f, 0.18f),
        glm::vec3(0.15f, 0.14f, -0.18f),
        glm::vec3(0.15f, -0.14f, -0.18f),
        glm::vec3(0.15f, -0.14f, 0.18f),
    };
    for (int i = 0; i < 4; ++i) {
        const glm::vec3& a = corners[i];
        const glm::vec3& b = corners[(i + 1) % 4];
        const glm::vec3 center = (a + b + apex) / 3.0f;
        builder.AddTriangle(a, b, apex, center - baseCenter);
    }
    builder.AddQuad(corners[0], corners[1], corners[2], corners[3], glm::vec3(-1.0f, 0.0f, 0.0f));
    return builder.Finish();
}

} // namespace

SpaceBikeScene::SpaceBikeScene()
    : mConfig(DefaultSpaceBikeConfig()) {
}

SpaceBikeScene::SpaceBikeScene(SpaceBikeConfig config)
    : mConfig(std::move(config)) {
}

void SpaceBikeScene::Init(RenderSystem* render, SceneManager* scene, PhysicsSystem* physics,
    InputSystem* input, EventSystem* eventSys, GameplayState* state,
    AnimationSystem* anima, AudioSystem* audio) {
    Shutdown();
    InitBase(render);
    m_render = render;
    m_scene = scene;
    m_physics = physics;
    m_input = input;
    m_event = eventSys;
    mState = state;
    m_anima = anima;
    m_audio = audio;

    ValidateSpaceBikeConfig(mConfig);
    if (!m_render) throw std::runtime_error("SpaceBikeScene requires a renderer.");
    if (!m_scene) throw std::runtime_error("SpaceBikeScene requires a scene manager.");
    if (!m_physics) throw std::runtime_error("SpaceBikeScene requires a physics system.");

    if (mState) mState->renderOverrides.iblEnabled = false; // dark background, IBL off

    std::vector<glm::vec3> fixedCenters;
    fixedCenters.reserve(mConfig.bodies.size());
    for (const auto& body : mConfig.bodies) fixedCenters.push_back(body.position);
    const std::vector<glm::vec3> initialCenters = ResolveBodyCenters(mConfig, fixedCenters, 0.0);

    mController = SpaceBikeController{};
    mController.Initialize(mConfig, initialCenters);

    mBodyEntities.reserve(mConfig.bodies.size());
    mBodyIds.reserve(mConfig.bodies.size());
    mCurrentCenters.reserve(mConfig.bodies.size());
    mSnapshots.reserve(mConfig.bodies.size());
    mCenterScratch.centers.reserve(mConfig.bodies.size());
    mCenterScratch.resolved.reserve(mConfig.bodies.size());
    for (std::size_t i = 0; i < mConfig.bodies.size(); ++i) {
        const auto& body = mConfig.bodies[i];
        const glm::vec3& center = initialCenters[i];
        const uint32_t meshIndex = m_render->add_runtime_mesh(
            generate_uv_sphere(body.radius, 24, 36), MakeColorMaterial(body.color, 0.03f));
        const uint32_t materialIndex = m_render->get_runtime_mat_index();
        const JPH::BodyID bodyId = body.orbit.IsOrbiting()
            ? m_physics->create_kinematic_sphere_body(center, body.radius)
            : m_physics->create_static_sphere_body(center, body.radius);
        if (bodyId.IsInvalid())
            throw std::runtime_error("SpaceBike failed to create physics body for " + body.name);
        const flecs::entity entity = m_scene->create_dynamic_entity(body.name.c_str(), meshIndex,
            materialIndex, glm::translate(glm::mat4(1.0f), center), bodyId.GetIndexAndSequenceNumber());
        if (!entity.is_alive())
            throw std::runtime_error("SpaceBike failed to create entity for " + body.name);
        mBodyEntities.push_back(entity);
        mBodyIds.push_back(bodyId);
    }

    // A few colored buoys around planet A as speed references.
    {
        struct MarkerSpec { glm::vec3 direction; glm::vec3 color; };
        const MarkerSpec markers[] = {
            {glm::vec3(1.0f, 0.18f, 0.35f), glm::vec3(0.10f, 0.90f, 0.90f)},
            {glm::vec3(0.75f, -0.05f, 0.65f), glm::vec3(1.00f, 0.55f, 0.10f)},
            {glm::vec3(-0.20f, 0.15f, 0.97f), glm::vec3(0.90f, 0.20f, 0.90f)},
            {glm::vec3(-0.80f, 0.25f, -0.55f), glm::vec3(0.35f, 1.00f, 0.35f)},
        };
        const float markerRadius = 1.5f;
        const float markerDistance = mConfig.bodies[0].radius + markerRadius + 1.5f;
        const EngineMesh markerMesh = generate_uv_sphere(markerRadius, 12, 18);
        int markerIndex = 0;
        for (const auto& spec : markers) {
            const std::string name = std::format("SpaceMarker{}", ++markerIndex);
            const uint32_t meshIndex = m_render->add_runtime_mesh(
                markerMesh, MakeColorMaterial(spec.color, 0.30f));
            const uint32_t materialIndex = m_render->get_runtime_mat_index();
            const glm::vec3 position = initialCenters[0] +
                SafeNormalize(spec.direction, glm::vec3(1.0f, 0.0f, 0.0f)) * markerDistance;
            const glm::mat4 transform = glm::translate(glm::mat4(1.0f), position);
            flecs::entity entity = m_scene->get_world().entity(name.c_str())
                .set<LocalTransform>({transform})
                .set<WorldTransform>({transform})
                .set<MeshComponent>({meshIndex})
                .set<MaterialComponent>({materialIndex})
                .set<EntityStatus>({true, false});
            mMarkerEntities.push_back(entity);
        }
    }

    {
        const flecs::entity sun = m_scene->create_light_entity("SpaceSun", LightType::Directional,
            glm::vec3(1.0f, 0.96f, 0.90f), 2.6f, glm::mat4(1.0f), 0.0f,
            glm::vec3(0.35f, -1.0f, 0.25f));
        const flecs::entity fill = m_scene->create_light_entity("SpaceFill", LightType::Directional,
            glm::vec3(0.55f, 0.68f, 1.0f), 0.5f, glm::mat4(1.0f), 0.0f,
            glm::vec3(-0.45f, -0.20f, 0.85f));
        if (sun.is_alive()) mLightEntities.push_back(sun);
        if (fill.is_alive()) mLightEntities.push_back(fill);
    }

    {
        const uint32_t meshIndex = m_render->add_runtime_mesh(GenerateSpaceBikeMesh(),
            MakeColorMaterial(glm::vec3(0.90f, 0.95f, 1.0f), 0.08f));
        const uint32_t materialIndex = m_render->get_runtime_mat_index();
        mBikeBodyId = m_physics->create_vehicle_sphere_body(mController.SpawnPosition(),
            mConfig.vehicle.collisionRadius, mController.SpawnRotation());
        if (mBikeBodyId.IsInvalid())
            throw std::runtime_error("SpaceBike failed to create the vehicle body.");
        mBikeEntity = m_scene->create_dynamic_entity("SpaceBikeVehicle", meshIndex, materialIndex,
            TransformFromPose(mController.SpawnPosition(), mController.SpawnRotation()),
            mBikeBodyId.GetIndexAndSequenceNumber());
        if (!mBikeEntity.is_alive())
            throw std::runtime_error("SpaceBike failed to create the vehicle entity.");
    }

    if (mState) mState->camera.BeginCinematic();
    UpdateChaseCamera(mController.SpawnPosition(), mController.SpawnRotation(), 0.0f, true);

    mSimTime = 0.0;
    mTelemetryLogTimer = 0.0f;
    mLastLoggedState = DrivingState::Surface;
    mLastLoggedTarget = -2;
    mHasLogged = false;
    Log(std::format("[SpaceBike] initialized {} bodies, spawn=({:.2f}, {:.2f}, {:.2f})",
        mConfig.bodies.size(), mController.SpawnPosition().x, mController.SpawnPosition().y,
        mController.SpawnPosition().z));
}

VehicleInput SpaceBikeScene::SampleInput() const {
    VehicleInput input;
    if (!m_input || !mState || !mState->player.CanControl()) return input;
    if (!m_input->IsGameplayInputEnabled()) return input;

    input.forward = (m_input->IsGameplayActionHeld("MoveForward") ? 1.0f : 0.0f) -
        (m_input->IsGameplayActionHeld("MoveBackward") ? 1.0f : 0.0f);
    input.steer = (m_input->IsGameplayActionHeld("StrafeLeft") ? 1.0f : 0.0f) -
        (m_input->IsGameplayActionHeld("StrafeRight") ? 1.0f : 0.0f);
    input.vertical = (m_input->IsGameplayActionHeld("Jump") ? 1.0f : 0.0f) -
        (m_input->IsGameplayActionHeld("Slow") ? 1.0f : 0.0f);
    input.boost = m_input->IsGameplayActionHeld("Fast");
    input.mouseCaptured = m_input->IsMouseCaptured();
    if (input.mouseCaptured) input.mouseDelta = m_input->GetMouseDelta();
    return input;
}

void SpaceBikeScene::Update(float dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    if (!m_physics || !m_scene || mBikeBodyId.IsInvalid()) return;

    mSimTime += static_cast<double>(dt);
    JPH::BodyInterface& bodies = m_physics->get_body_interface();

    mCurrentCenters.resize(mBodyIds.size());
    for (std::size_t i = 0; i < mBodyIds.size(); ++i)
        mCurrentCenters[i] = FromRVec(bodies.GetPosition(mBodyIds[i]));
    const std::vector<glm::vec3>& nextCenters =
        ResolveBodyCentersInto(mConfig, mCurrentCenters, mSimTime, mCenterScratch);

    for (std::size_t i = 0; i < mBodyIds.size(); ++i) {
        if (!mConfig.bodies[i].orbit.IsOrbiting()) continue;
        if (!bodies.IsAdded(mBodyIds[i])) continue;
        const JPH::Quat rotation = bodies.GetRotation(mBodyIds[i]);
        bodies.MoveKinematic(mBodyIds[i],
            JPH::RVec3(nextCenters[i].x, nextCenters[i].y, nextCenters[i].z), rotation, dt);
    }

    mSnapshots.resize(mBodyIds.size());
    for (std::size_t i = 0; i < mBodyIds.size(); ++i)
        mSnapshots[i] = {mCurrentCenters[i], nextCenters[i], mConfig.bodies[i].radius};

    if (!bodies.IsAdded(mBikeBodyId)) return;
    const glm::vec3 position = FromRVec(bodies.GetPosition(mBikeBodyId));
    const glm::vec3 worldVelocity = toGlm(bodies.GetLinearVelocity(mBikeBodyId));

    const ControlOutput output = mController.Update(dt, SampleInput(), mSnapshots, position, worldVelocity);
    if (output.teleport) {
        bodies.SetPositionAndRotation(mBikeBodyId,
            JPH::RVec3(output.teleportPosition.x, output.teleportPosition.y, output.teleportPosition.z),
            toJolt(output.teleportRotation), JPH::EActivation::Activate);
        bodies.SetLinearVelocity(mBikeBodyId, JPH::Vec3::sZero());
        bodies.SetAngularVelocity(mBikeBodyId, JPH::Vec3::sZero());
    } else {
        bodies.SetRotation(mBikeBodyId, toJolt(output.orientation), JPH::EActivation::Activate);
        bodies.SetLinearVelocity(mBikeBodyId, toJolt(output.worldVelocity));
        bodies.SetAngularVelocity(mBikeBodyId, JPH::Vec3::sZero());
    }

    LogTelemetry(dt, output.teleport);
}

void SpaceBikeScene::RefreshPlayerMotion(float dt) {
    if (!m_physics || !m_scene || mBikeBodyId.IsInvalid()) return;
    JPH::BodyInterface& bodies = m_physics->get_body_interface();

    for (std::size_t i = 0; i < mBodyIds.size(); ++i) {
        if (!mConfig.bodies[i].orbit.IsOrbiting()) continue;
        if (i >= mBodyEntities.size() || !mBodyEntities[i].is_alive()) continue;
        if (!bodies.IsAdded(mBodyIds[i])) continue;
        const glm::vec3 center = FromRVec(bodies.GetPosition(mBodyIds[i]));
        m_scene->set_local_transform(mBodyEntities[i], glm::translate(glm::mat4(1.0f), center));
    }

    if (!bodies.IsAdded(mBikeBodyId)) return;
    const glm::vec3 position = FromRVec(bodies.GetPosition(mBikeBodyId));
    const glm::quat attitude = toGlm(bodies.GetRotation(mBikeBodyId));

    if (mBikeEntity.is_alive())
        m_scene->set_local_transform(mBikeEntity, TransformFromPose(position, attitude));

    if (mState) {
        const glm::vec3 forward = SafeNormalize(attitude * glm::vec3(1.0f, 0.0f, 0.0f),
            glm::vec3(1.0f, 0.0f, 0.0f));
        const float yaw = std::atan2(-forward.x, -forward.z);
        const SpaceBikeTelemetry& telemetry = mController.Telemetry();
        mState->player.PublishMotion(telemetry.relativeSpeed, yaw, 0.0f, 0.0f, position);
    }
    UpdateChaseCamera(position, attitude, dt, false);
}

void SpaceBikeScene::RefreshEditorCameraPreview() {
    if (!m_physics || mBikeBodyId.IsInvalid()) return;
    const JPH::BodyInterface& bodies = m_physics->get_body_interface();
    if (!bodies.IsAdded(mBikeBodyId)) return;
    const glm::vec3 position = FromRVec(bodies.GetPosition(mBikeBodyId));
    const glm::quat attitude = toGlm(bodies.GetRotation(mBikeBodyId));
    // Preview only: never advances simulation time, orbit targets, physics or controller state.
    UpdateChaseCamera(position, attitude, 0.0f, true);
}

void SpaceBikeScene::Shutdown() {
    if (m_scene) {
        for (auto& entity : mMarkerEntities) {
            if (entity.is_alive()) m_scene->DestroyEntity(entity);
        }
        for (auto& entity : mLightEntities) {
            if (entity.is_alive()) m_scene->DestroyEntity(entity);
        }
        if (mBikeEntity.is_alive()) m_scene->DestroyEntity(mBikeEntity);
        for (auto& entity : mBodyEntities) {
            if (entity.is_alive()) m_scene->DestroyEntity(entity);
        }
    }
    mBodyEntities.clear();
    mBodyIds.clear();
    mMarkerEntities.clear();
    mLightEntities.clear();
    mBikeEntity = flecs::entity::null();
    mBikeBodyId = JPH::BodyID();

    mController = SpaceBikeController{};
    mCameraState = {};
    mSimTime = 0.0;
    mTelemetryLogTimer = 0.0f;
    mLastLoggedState = DrivingState::Surface;
    mLastLoggedTarget = -2;
    mHasLogged = false;

    if (mState) {
        mState->renderOverrides.iblEnabled.reset();
        if (mState->camera.State().mode == CameraMode::Cinematic) mState->camera.EndCinematic();
    }

    m_render = nullptr;
    m_scene = nullptr;
    m_physics = nullptr;
    m_input = nullptr;
    m_event = nullptr;
    mState = nullptr;
    m_anima = nullptr;
    m_audio = nullptr;
}

void SpaceBikeScene::UpdateChaseCamera(const glm::vec3& position, const glm::quat& attitude,
    float dt, bool snap) {
    if (!mState) return;
    const glm::vec3 forward = SafeNormalize(attitude * glm::vec3(1.0f, 0.0f, 0.0f),
        glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 up = SafeNormalize(attitude * glm::vec3(0.0f, 1.0f, 0.0f),
        glm::vec3(0.0f, 1.0f, 0.0f));
    const CameraPose pose = ComputeChaseCameraPose(mCameraState, position, forward, up, dt, snap);
    if (mState->camera.State().mode != CameraMode::Cinematic) mState->camera.BeginCinematic();
    mState->camera.SetCinematicTransform(pose.cameraToWorld);
}

void SpaceBikeScene::LogTelemetry(float dt, bool teleported) {
    const SpaceBikeTelemetry& telemetry = mController.Telemetry();
    const bool changed = !mHasLogged || teleported ||
        telemetry.state != mLastLoggedState || telemetry.targetBody != mLastLoggedTarget;
    mTelemetryLogTimer += dt;
    if (!changed && mTelemetryLogTimer < 0.5f) return;
    mTelemetryLogTimer = 0.0f;
    mHasLogged = true;
    mLastLoggedState = telemetry.state;
    mLastLoggedTarget = telemetry.targetBody;
    const char* bodyName = (telemetry.targetBody >= 0 &&
        telemetry.targetBody < static_cast<int>(mConfig.bodies.size()))
        ? mConfig.bodies[telemetry.targetBody].name.c_str() : "none";
    Log(std::format("[SpaceBike] state={} target={} h={:.2f} relSpeed={:.2f} takeoffThreshold={:.2f}{}",
        DrivingStateName(telemetry.state), bodyName, telemetry.clearance,
        telemetry.relativeSpeed, telemetry.requiredLiftSpeed, teleported ? " (respawn)" : ""));
}

} // namespace engine::spacebike
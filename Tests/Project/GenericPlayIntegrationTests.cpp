#include "Runtime/Core/Application.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Scene/blank.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/Scene/EditorSceneAdapter.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Projects/Bikers/BikersProject.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include "Runtime/Input/InputSystem.hpp"
#include "Runtime/Physics/PhysicsSystem.hpp"
#include "Runtime/UserState/GameplayState.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace engine;
using Json = nlohmann::json;
namespace fs = std::filesystem;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string Utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

void EqualDocument(const Json& expected, const Json& actual, const std::string& path = "scene") {
    if (expected.is_number() && actual.is_number()) {
        const double a = expected.get<double>(), b = actual.get<double>();
        Require(std::abs(a - b) <= 1e-4 * std::max({1.0, std::abs(a), std::abs(b)}),
            path + " differs: " + expected.dump() + " vs " + actual.dump());
        return;
    }
    Require(expected.type() == actual.type(), path + " has a different JSON type");
    if (expected.is_object()) {
        Require(expected.size() == actual.size(), path + " has a different field count");
        for (auto it = expected.begin(); it != expected.end(); ++it) {
            Require(actual.contains(it.key()), path + " is missing " + it.key());
            EqualDocument(it.value(), actual.at(it.key()), path + "/" + it.key());
        }
    } else if (expected.is_array()) {
        Require(expected.size() == actual.size(), path + " has a different item count");
        for (std::size_t i = 0; i < expected.size(); ++i)
            EqualDocument(expected.at(i), actual.at(i), path + "/" + std::to_string(i));
    } else {
        Require(expected == actual, path + " differs: " + expected.dump() + " vs " + actual.dump());
    }
}

enum class Phase {
    Start, ResourceSubmitted, ResourceRetired, AwaitPlay, Simulating, AwaitPause, Paused, AwaitResume,
    AwaitRestart, AwaitRestartUpdate, AwaitStop, AwaitSecondPlay, AwaitFinalStop, Done
};

struct Context {
    RenderSystem* renderer = nullptr;
    SceneManager* authoring = nullptr;
    SceneManager* runtime = nullptr;
    GameplayState* gameplay = nullptr;
    Json authored;
    Json paused;
    Phase phase = Phase::Start;
    int phaseFrames = 0;
    int sceneInitializations = 0;
    int firstSimulationUpdates = 0;
    int countBeforeRestart = 0;
    int playCycles = 0;
    flecs::entity_t authoredMesh = 0;
    flecs::entity_t authoredCamera = 0;
    uint32_t authoredBody = JPH::BodyID::cInvalidBodyID;
    std::string dynamicIdentity;
    std::string staticBeaconIdentity;
    MaterialInstance beaconSource;
    MaterialInstance authoredMaterial;
    float initialDynamicY = 0.0f;
    glm::mat4 pausedCamera{1.0f};
    uint64_t assetUploads = 0;
    uint32_t assetCount = 0;
    std::vector<flecs::entity> temporaryParts;
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
};

// Exercise the production Application and blank scene without test-only engine
// entry points. The wrapper observes the first gameplay phase before physics.
class ObservedScene final : public GameScene {
public:
    explicit ObservedScene(Context& context) : mContext(context) {}

    void Init(RenderSystem* renderer, SceneManager* scene, PhysicsSystem* physics,
        InputSystem* input, EventSystem* events, GameplayState* state,
        AnimationSystem* animation, AudioSystem* audio) override {
        mBlank.Init(renderer, scene, physics, input, events, state, animation, audio);
        mScene = scene;
        mContext.gameplay = state;
        if (!mContext.authoring) mContext.authoring = scene;
        else mContext.runtime = scene;
        ++mContext.sceneInitializations;
    }

    void Update(float dt) override {
        if (mFirstUpdate) {
            Require(mScene != mContext.authoring, "Play reused the authoring SceneManager");
            EqualDocument(mContext.authored, CaptureSceneDocument(*mScene, *mContext.renderer));
            Require(mContext.renderer->GetGameCameraState().cameraFov == 63.0f,
                "Play did not apply the authored camera lens");
            ++mContext.firstSimulationUpdates;
            mFirstUpdate = false;
        }
        mBlank.Update(dt);
    }

    void Shutdown() override { mBlank.Shutdown(); }

private:
    Context& mContext;
    SceneManager* mScene = nullptr;
    blank mBlank;
    bool mFirstUpdate = true;
};

flecs::entity EntityByIdentity(SceneManager& scene, const std::string& id) {
    flecs::entity found = flecs::entity::null();
    scene.get_world().each([&](flecs::entity entity, const SceneEntityIdentity& identity) {
        if (identity.value == id) found = entity;
    });
    Require(IsEntityAlive(found), "A persisted entity identity was lost: " + id);
    return found;
}

void CheckBeaconMaterials(SceneManager& scene, const Context& context) {
    const auto edited = EntityByIdentity(scene, context.staticBeaconIdentity);
    const auto peer = EntityByIdentity(scene, context.dynamicIdentity);
    const auto& material = edited.get<MaterialComponent>();
    const auto& other = peer.get<MaterialComponent>();
    const auto& asset = edited.get<ModelAssetReference>().asset;
    Require(asset && asset == peer.get<ModelAssetReference>().asset && material.materialIndex == other.materialIndex,
        "The two beacons must share the same source material and GPU asset");
    Require(material.instance == context.authoredMaterial && !other.instance,
        "An entity material edit was lost or leaked into its sibling");
    const auto& source = scene.get_model().materials.at(material.materialIndex);
    const auto& shared = asset->model.materials.at(material.materialIndex - asset->firstMaterial);
    Require(MakeMaterialInstance(source, true) == context.beaconSource &&
        MakeMaterialInstance(shared, true) == context.beaconSource,
        "Editing an instance modified the shared glTF material");

    auto batches = scene.BuildRenderBatches({.updateFrustumStats = false});
    for (const auto entity : {edited, peer}) {
        const auto draw = std::find_if(batches.begin(), batches.end(),
            [&](const RenderBatch& batch) { return batch.entityId == entity.id(); });
        Require(draw != batches.end() && draw->materialIndex == material.materialIndex &&
            draw->materialInstance == entity.get<MaterialComponent>().instance,
            "The rigid draw must carry its own material instance without allocating another material slot");
    }
    auto portal = batches;
    MaterialTable table(scene.get_model().materials);
    table.Resolve(batches);
    table.Resolve(portal);
    Require(table.Slots().size() == 1 && table.Slots()[0].value == context.authoredMaterial,
        "Portal and main draws did not share the instance uniform");
    for (size_t i = 0; i < batches.size(); ++i) {
        const auto& batch = batches[i];
        Require(batch.materialIndex == portal[i].materialIndex, "Portal material index mismatch");
        if (batch.entityId == peer.id())
            Require(batch.materialIndex == other.materialIndex, "Sibling draw used the edited material");
        if (batch.entityId == edited.id()) {
            const auto& draw = table.Materials().at(batch.materialIndex);
            Require(batch.materialIndex != material.materialIndex && draw.metallicFactor == context.authoredMaterial.metallicFactor &&
                draw.roughnessFactor == context.authoredMaterial.roughnessFactor &&
                glm::vec3(draw.baseColorFactor) == glm::vec3(context.authoredMaterial.baseColorFactor) &&
                draw.baseColorFactor.a == source.baseColorFactor.a && draw.alphaBlend == source.alphaBlend,
                "Draw lost edited factors or changed alpha coverage");
        }
    }
}

std::vector<flecs::entity> ImportParts(SceneManager& scene, const flecs::entity& first) {
    const auto import = first.get<ModelPartSource>().instance;
    std::vector<flecs::entity> result;
    scene.get_world().each([&](flecs::entity entity, const ModelPartSource& source) {
        if (source.instance == import) result.push_back(entity);
    });
    return result;
}

void TestGeometryPage(RenderSystem& renderer, const fs::path& outputDirectory) {
    // Observe the real Vulkan copies for a texture-free asset while the
    // hidden editor is idle. Restore Volk's dispatch even on a failed import.
    static PFN_vkCmdCopyBuffer copy;
    static uint32_t copies;
    static VkDeviceSize bytes;
    struct ObserveCopies {
        ObserveCopies() {
            copies = 0;
            bytes = 0;
            copy = vkCmdCopyBuffer;
            vkCmdCopyBuffer = [](VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy* regions) {
                for (uint32_t i = 0; i < n; ++i) bytes += regions[i].size;
                ++copies;
                copy(cmd, src, dst, n, regions);
            };
        }
        ~ObserveCopies() { vkCmdCopyBuffer = copy; }
    };
    const auto fixture = outputDirectory / "geometry-page.fixture";
    std::ofstream(fixture) << "Decoded static mesh fixture";
    const auto initial = renderer.AllocatedGpuResourceBytes();
    const auto modelBytes = renderer.GetModelResourceStatistics().residentBytes;
    uint32_t first = 0;
    for (int cycle = 0; cycle < 2; ++cycle) {
        EngineModel model;
        model.materials.resize(2);
        constexpr uint32_t count = 64;
        for (uint32_t i = 0; i < count; ++i) {
            auto& mesh = model.meshes.emplace_back();
            mesh.materialIndex = (i + 1) % 2;
            mesh.positions = {{float(i), 0, 0}, {float(i + 1), 0, 0}, {float(i), 1, 0}};
            mesh.texcoords = {{0, 0}, {1, 0}, {0, 1}};
            mesh.normals.assign(3, glm::vec3(0, 0, 1));
            mesh.indices = {0, 1, 2};
        }
        if (cycle == 1) {
            auto& animated = model.meshes.back();
            animated.isSkinned = true;
            animated.jointIndices.assign(3, glm::uvec4(0));
            animated.jointWeights.assign(3, glm::vec4(1, 0, 0, 0));
        }
        {
            ObserveCopies observe;
            const auto asset = renderer.AcquireModelAsset(Utf8(fixture), &model);
            const size_t baseBytes = count * 3 * (2 * sizeof(glm::vec3) + sizeof(glm::vec2) + sizeof(uint32_t));
            const size_t skinBytes = cycle ? 3 * (sizeof(glm::uvec4) + sizeof(glm::vec4)) : 0;
            Require(copies == (cycle ? 6u : 4u) && bytes == baseBytes + skinBytes,
                "Pack four base streams and keep only the extra skin attributes separate");
            Require(asset->gpuBytes > 0 && renderer.AllocatedGpuResourceBytes() == initial + asset->gpuBytes &&
                renderer.GetModelResourceStatistics().residentBytes == modelBytes + asset->gpuBytes,
                "Geometry pages must be counted exactly once per allocation");
            if (!cycle) first = asset->firstMesh;
            Require(first == asset->firstMesh && asset->model.meshes.front().materialIndex == 1,
                "Packing changed mesh slots or source material ordering");
        }
        renderer.CollectModelResources(true);
        Require(renderer.AllocatedGpuResourceBytes() == initial &&
            renderer.GetModelResourceStatistics().residentBytes == modelBytes,
            "Retiring a geometry page retained one or more buffers");
    }
    std::puts("PASS 64 meshes share four GPU streams, preserve skin attributes and slot order and retire exactly once");

    // One shared dense mesh, repeated enough to qualify as a large static
    // asset. Thumbnail acquisition alone should never allocate proxies.
    const auto baseline = renderer.GetModelResourceStatistics();
    uint32_t proxySlot = 0;
    for (int cycle = 0; cycle < 2; ++cycle) {
        EngineModel city;
        city.materials.resize(1);
        auto& mesh = city.meshes.emplace_back();
        constexpr uint32_t n = 25;
        for (uint32_t y = 0; y < n; ++y) for (uint32_t x = 0; x < n; ++x) {
            mesh.positions.emplace_back(x / 12.f, y / 12.f, 0);
            mesh.normals.emplace_back(0, 0, 1);
            mesh.texcoords.emplace_back(x / 24.f, y / 24.f);
            const auto i = y * n + x;
            if (x && y) mesh.indices.insert(mesh.indices.end(), {i-n-1, i-n, i, i-n-1, i, i-1});
        }
        mesh.localAabbMax = {2, 2, 0};
        for (int i = 0; i < 512; ++i) city.scenes.push_back({0,
            glm::translate(glm::mat4(1), glm::vec3(i % 32 * 3, 0, i / 32 * 3)), "grid"});
        {
            const auto lease = renderer.AcquireModelAsset(Utf8(fixture), &city);
            const auto sourceBytes = lease->gpuBytes;
            Require(!lease->proxyMeshCount && renderer.EnsureHlod(lease) && lease->proxyMeshCount &&
                lease->model.meshes.size() == 1 && lease->gpuBytes == sourceBytes + lease->proxyGpuBytes,
                "Only a static import should build separate proxy geometry");
            if (!cycle) proxySlot = lease->firstProxyMesh;
            const auto resident = renderer.AllocatedGpuResourceBytes();
            const auto stats = renderer.GetModelResourceStatistics();
            Require(resident == initial + lease->gpuBytes && stats.hlodMeshes == baseline.hlodMeshes + lease->proxyMeshCount &&
                stats.hlodBytes == baseline.hlodBytes + lease->proxyGpuBytes && stats.hlodBytes > baseline.hlodBytes &&
                lease->firstProxyMesh == proxySlot, "Incorrect HLOD GPU accounting or slot reuse");
            const auto shared = renderer.AcquireModelAsset(Utf8(fixture));
            Require(shared == lease && renderer.EnsureHlod(shared) && renderer.AllocatedGpuResourceBytes() == resident,
                "Repeated imports must share the same HLOD geometry");
        }
        renderer.CollectModelResources(true);
        Require(renderer.AllocatedGpuResourceBytes() == initial &&
            renderer.GetModelResourceStatistics().hlodBytes == baseline.hlodBytes,
            "Retiring an asset retained its proxy buffers");
    }
    std::puts("PASS HLOD delayed construction, shared residency, mesh slots and retirement");
}

void TestModelResourceOwnership(Context& context) {
    auto& scene = *context.authoring;
    auto& renderer = *context.renderer;
    const auto initial = renderer.GetModelResourceStatistics();
    const auto initialBytes = renderer.AllocatedGpuResourceBytes();
    std::size_t slots = 0;
    for (int cycle = 0; cycle < 10; ++cycle) {
        renderer.SetModelPreview("Assets/Models/newspapaer.glb", glm::mat4(1));
        const auto preview = renderer.GetModelResourceStatistics();
        Require(preview.assets == initial.assets + 1 && preview.textures > initial.textures && preview.residentBytes > initial.residentBytes,
            "Preview did not acquire an actual GPU asset");
        const auto first = scene.LoadModel(&renderer, "Assets/Models/./newspapaer.glb", ModelPhysicsType::Static);
        const auto repeated = scene.LoadModel(&renderer, "Assets/Models/newspapaer.glb", ModelPhysicsType::Dynamic, -1);
        Require(first.get<MeshComponent>().meshIndex == repeated.get<MeshComponent>().meshIndex,
            "Repeated imports did not share stable mesh slots");
        Require(renderer.GetModelResourceStatistics().uploads == preview.uploads,
            "Preview and repeated import uploaded duplicate GPU assets");
        renderer.ClearModelPreview();
        renderer.CollectModelResources(true);
        Require(renderer.GetModelResourceStatistics().assets == preview.assets,
            "Cancelling preview released an asset still used by entities");
        const auto firstParts = ImportParts(scene, first);
        const auto repeatedParts = ImportParts(scene, repeated);
        Require(firstParts.size() > 1, "Resource regression needs a multi-part fixture");
        for (auto part : firstParts) scene.DestroyEntity(part);
        renderer.CollectModelResources(true);
        Require(renderer.GetModelResourceStatistics().assets == preview.assets,
            "Deleting one instance released another instance's resource");
        for (auto part : repeatedParts) scene.DestroyEntity(part);
        renderer.CollectModelResources(true);
        const auto after = renderer.GetModelResourceStatistics();
        Require(after.assets == initial.assets && after.pendingAssets == 0 && after.residentBytes == initial.residentBytes,
            "Last instance deletion retained a GPU model asset");
        Require(renderer.AllocatedGpuResourceBytes() == initialBytes,
            "VMA allocations did not return to baseline after model deletion");
        Require(scene.ModelImports().empty(), "Deleted import metadata remained live");
        if (cycle == 0) slots = renderer.ModelMeshSlotCount();
        else Require(renderer.ModelMeshSlotCount() == slots, "Repeated imports grew the mesh slot table");
    }
    renderer.SetModelPreview("Assets/Models/newspapaer.glb", glm::mat4(1));
    renderer.ClearModelPreview();
    renderer.CollectModelResources(true);
    Require(renderer.AllocatedGpuResourceBytes() == initialBytes, "Cancelled preview retained Vulkan allocations");

    const auto sponza = scene.LoadModel(&renderer, "Assets/Models/sponza.glb", ModelPhysicsType::Dynamic, -1);
    Require(renderer.GetModelResourceStatistics().textures == initial.textures + 69,
        "Sponza fixture did not allocate all expected textures");
    for (auto part : ImportParts(scene, sponza)) scene.DestroyEntity(part);
    renderer.CollectModelResources(true);
    Require(renderer.AllocatedGpuResourceBytes() == initialBytes,
        "Sponza's texture and mesh allocations did not return to baseline");
    std::puts("PASS actual small Sponza deletion releases all 69 textures and mesh allocations");

    // Keep a different asset alive while a vacant range is reclaimed/reused.
    const auto survivor = scene.LoadModel(&renderer, "Assets/Models/spring.glb", ModelPhysicsType::Dynamic, -1);
    const auto survivorParts = ImportParts(scene, survivor);
    const auto index = survivor.get<MeshComponent>().meshIndex;
    const auto temporary = scene.LoadModel(&renderer, "Assets/Models/newspapaer.glb", ModelPhysicsType::Dynamic, -1);
    for (auto part : ImportParts(scene, temporary)) scene.DestroyEntity(part);
    renderer.CollectModelResources(true);
    renderer.SetModelPreview("Assets/Models/newspapaer.glb", glm::mat4(1));
    Require(survivor.get<MeshComponent>().meshIndex == index, "Recycling a range changed a live entity's mesh index");
    renderer.ClearModelPreview();
    for (auto part : survivorParts) part.destruct(); // Flecs destruction must release leases too.
    renderer.CollectModelResources(true);
    Require(renderer.AllocatedGpuResourceBytes() == initialBytes, "Direct ECS destruction retained a GPU asset");
    std::puts("PASS 10 import/delete cycles return real VMA allocations to baseline; shared previews, instances and stable slots");
}

void SeedAuthoring(Context& context) {
    auto& scene = *context.authoring;
    auto& renderer = *context.renderer;
    auto sun = scene.get_world().lookup("MainSun");
    Require(IsEntityAlive(sun) && sun.has<LightComponent>(), "Empty editor does not expose a default directional entity");
    auto light = sun.get<LightComponent>();
    light.direction = NormalizeLightDirection({-1.0f, -0.6f, 0.2f});
    light.shadow.firstSplit = 6; light.shadow.secondSplit = 35; light.shadow.distance = 350;
    light.shadow.receiverBias = 0.001f; light.shadow.filterRadius = 3.2f; light.shadow.strength = 0.6f;
    light.shadow.constantBias = 2; light.shadow.slopeBias = 3;
    sun.set<LightComponent>(light);
    const auto listed = EditorSceneAdapter(&scene).ListEntities();
    Require(std::any_of(listed.begin(), listed.end(), [&](const auto& item) { return item.id == sun.id(); }),
        "Directional light is missing from the production entity list");
    const auto snapshot = fs::absolute("Intermediate/Diagnostics/generic-play-integration/light.snapshot.json");
    Require(EngineUi::SaveProject(&scene, &renderer, Utf8(snapshot)), "Native light snapshot save failed");
    sun.get_mut<LightComponent>().intensity = 9;
    sun.get_mut<LightComponent>().shadow.distance = 950;
    Require(EngineUi::LoadProject(&scene, &renderer, Utf8(snapshot)), "Native light snapshot load failed");
    Require(SerializeLight(sun.get<LightComponent>()) == SerializeLight(light), "Native light snapshot lost source or shadow settings");
    const auto illumination = scene.GetLightingData();
    Require(illumination.directional.entityId == sun.id() && !illumination.lights.empty() &&
        illumination.lights.front().position == illumination.directional.light.position,
        "Actual ECS collection gives illumination and shadows different sun directions");
    std::puts("PASS default directional entity, actual hierarchy listing and native source/shadow snapshot round trip");
    // The same source imported as Static and Dynamic must not reuse a Flecs
    // entity just because their independent generated-name counters coincide.
    scene.LoadModel(&renderer, "Assets/Models/newspapaer.glb", ModelPhysicsType::Static);
    const auto staticBeacon = scene.LoadModel(&renderer, "Assets/Models/Beacon.glb", ModelPhysicsType::Static,
        1.0f, glm::translate(glm::mat4(1.0f), {10.0f, 0.0f, 0.0f}));
    const auto first = scene.LoadModel(&renderer, "Assets/Models/tbike.glb", ModelPhysicsType::Static,
        1.0f, glm::translate(glm::mat4(1.0f), {-3.0f, 0.0f, 0.0f}));
    Require(IsEntityAlive(first), "First model import failed");
    const std::string firstImport = first.get<ModelPartSource>().instance;
    std::vector<flecs::entity> importedParts;
    scene.get_world().each([&](flecs::entity entity, const ModelPartSource& source) {
        if (source.instance == firstImport) importedParts.push_back(entity);
    });
    Require(importedParts.size() > 1, "The regression fixture must contain multiple imported meshes");
    scene.DestroyEntity(importedParts.back());

    const auto repeated = scene.LoadModel(&renderer, "Assets/Models/tbike.glb", ModelPhysicsType::Static,
        1.0f, glm::translate(glm::mat4(1.0f), {3.0f, 0.0f, 0.0f}));
    const auto dynamic = scene.LoadModel(&renderer, "Assets/Models/Beacon.glb", ModelPhysicsType::Dynamic,
        3.0f, glm::translate(glm::mat4(1.0f), {0.0f, 10.0f, 0.0f}));
    Require(IsEntityAlive(repeated) && IsEntityAlive(dynamic), "Repeated or dynamic model import failed");
    Require(IsEntityAlive(staticBeacon) && staticBeacon != dynamic && staticBeacon.has<StaticObject>() &&
        !staticBeacon.has<DynamicObject>(), "Mixed static/dynamic imports reused an existing entity");
    context.dynamicIdentity = dynamic.get<SceneEntityIdentity>().value;
    context.initialDynamicY = dynamic.get<LocalTransform>().matrix[3].y;
    context.staticBeaconIdentity = staticBeacon.get<SceneEntityIdentity>().value;
    auto material = staticBeacon.get<MaterialComponent>();
    context.beaconSource = MakeMaterialInstance(scene.get_model().materials.at(material.materialIndex), true);
    auto& edit = context.authoredMaterial;
    edit = context.beaconSource;
    edit.baseColorFactor = {0.75f, 0.25f, 0.5f, 1.0f};
    edit.metallicFactor = 0.25f;
    edit.roughnessFactor = 0.75f;
    edit.emissiveFactor = {0.25f, 0.125f, 0.0f};
    edit.properties.normalScale = 0.5f;
    edit.properties.occlusionStrength = 0.25f;
    edit.properties.emissiveStrength = 2.0f;
    edit.properties.ior = 1.75f;
    edit.properties.specularFactor = 0.625f;
    edit.properties.specularColorFactor = {0.5f, 1.0f, 0.75f};
    material.instance = edit;
    staticBeacon.set<MaterialComponent>(material);
    CheckBeaconMaterials(scene, context);

    const auto parent = scene.get_world().entity("AuthoredParent")
        .set<LocalTransform>({glm::mat4(1.0f)})
        .set<WorldTransform>({glm::mat4(1.0f)});
    repeated.child_of(parent);
    repeated.set<EntityStatus>({false, true});
    context.authoredMesh = repeated.id();
    context.authoredBody = repeated.get<PhysicsBody>().bodyID;

    scene.create_light_entity("AuthoredLight", LightType::Point, {0.2f, 0.6f, 0.9f}, 2.5f,
        glm::translate(glm::mat4(1.0f), {0.0f, 4.0f, 1.0f}), 14.0f,
        {0.0f, 0.0f, -1.0f}, 12.5f, 17.5f, parent);
    const auto camera = FindGameCameraEntity(scene.get_world());
    context.authoredCamera = camera.id();
    auto& component = camera.get_mut<GameCameraComponent>();
    component.settings.fov = 63.0f;
    component.settings.nearPlane = 0.15f;
    component.settings.farPlane = 400.0f;
    component.freeTransform = glm::inverse(glm::lookAt(glm::vec3(0.0f, 4.0f, 12.0f),
        glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
    component.settingsDirty = true;
    camera.modified<GameCameraComponent>();

    renderer.AddParticleGroup(32);
    auto& particles = *renderer.GetParticles().back();
    std::strcpy(particles.config.name, "AuthoredParticles");
    particles.config.emitterPos = {2.0f, 3.0f, 1.0f};
    particles.config.startColor = {0.2f, 0.4f, 1.0f, 0.8f};
    particles.config.endColor = {0.8f, 0.4f, 0.2f, 0.0f};
    particles.setEmitterShape(EmitterShape::Box);
    auto settings = renderer.GetRenderSettings();
    settings.bloomExposure = 1.35f;
    settings.bloom.threshold = 0.72f;
    settings.environment.tint = {0.7f, 0.8f, 0.9f};
    renderer.SetRenderSettings(settings);
    context.authored = CaptureSceneDocument(scene, renderer);
    ValidateSceneDocument(context.authored);
    context.assetUploads = renderer.GetModelResourceStatistics().uploads;
    context.assetCount = renderer.GetModelResourceStatistics().assets;
}

void CheckAuthoringRestored(Context& context) {
    EqualDocument(context.authored, CaptureSceneDocument(*context.authoring, *context.renderer));
    CheckBeaconMaterials(*context.authoring, context);
    const auto mesh = context.authoring->get_world().entity(context.authoredMesh);
    Require(IsEntityAlive(mesh), "Stop did not retain the original authoring entity handle");
    Require(mesh.get<PhysicsBody>().bodyID == context.authoredBody,
        "Stop rebuilt the original authoring physics body");
    Require(FindGameCameraEntity(context.authoring->get_world()).id() == context.authoredCamera,
        "Stop did not retain the original camera entity");
    Require(context.renderer->GetGameCameraState().cameraFov == 63.0f,
        "Stop leaked runtime lens edits into the authoring camera");
}

void DriveTransport(Context& context) {
    Require(std::chrono::steady_clock::now() - context.started < std::chrono::seconds(60),
        "Generic Play integration exceeded its frame timeout");
    auto& play = *context.renderer->GetEditorPlayController();
    Require(play.Error().empty(), "Play failed: " + play.Error());
    switch (context.phase) {
    case Phase::Start:
        Require(play.Available() && !play.IsPlaying(), "A new generic workspace is not runnable");
        EqualDocument(context.authored, CaptureSceneDocument(*context.authoring, *context.renderer));
        context.temporaryParts = ImportParts(*context.authoring, context.authoring->LoadModel(
            context.renderer, "Assets/Models/spring.glb", ModelPhysicsType::Dynamic, -1));
        context.phase = Phase::ResourceSubmitted;
        break;
    case Phase::ResourceSubmitted: {
        // This asset has now been included in a submitted production frame.
        const auto before = context.renderer->AllocatedGpuResourceBytes();
        for (auto part : context.temporaryParts) context.authoring->DestroyEntity(part);
        context.temporaryParts.clear();
        context.renderer->CollectModelResources();
        const auto resources = context.renderer->GetModelResourceStatistics();
        Require(resources.pendingAssets > 0 && resources.pendingBytes > 0,
            "Submitted model was not retained until frame completion");
        Require(context.renderer->AllocatedGpuResourceBytes() == before,
            "Pending GPU resources were destroyed before completion was observed");
        context.phase = Phase::ResourceRetired;
        context.phaseFrames = 0;
        break;
    }
    case Phase::ResourceRetired:
        if (context.renderer->GetModelResourceStatistics().pendingAssets != 0) {
            Require(++context.phaseFrames < 10, "GPU retirement did not complete after frame fences");
            break;
        }
        Require(context.renderer->GetModelResourceStatistics().assets == context.assetCount,
            "Rendered/deleted model remained in the live asset cache");
        context.assetUploads = context.renderer->GetModelResourceStatistics().uploads;
        std::puts("PASS submitted model deletion retires allocations after production frame fences");
        Require(play.RequestPlay(), "Play request rejected");
        context.phase = Phase::AwaitPlay;
        break;
    case Phase::AwaitPlay:
        Require(context.renderer->GetModelResourceStatistics().uploads == context.assetUploads,
            "Play duplicated authoring-world GPU assets");
        Require(play.IsSimulating() && context.firstSimulationUpdates == 1,
            "Play did not instantiate the authored scene before simulation");
        CheckBeaconMaterials(*context.runtime, context);
        context.phaseFrames = 0;
        context.phase = Phase::Simulating;
        break;
    case Phase::Simulating:
        if (++context.phaseFrames < 4) break;
        Require(EntityByIdentity(*context.runtime, context.dynamicIdentity).get<LocalTransform>().matrix[3].y <
            context.initialDynamicY - 0.0001f, "Generic Play did not simulate the imported dynamic body");
        Require(play.RequestPause(), "Pause request rejected");
        context.phase = Phase::AwaitPause;
        break;
    case Phase::AwaitPause:
        Require(play.IsPaused(), "Pause did not commit");
        context.paused = CaptureSceneDocument(*context.runtime, *context.renderer);
        context.pausedCamera = context.renderer->GetGameCameraState().camera2world;
        context.phaseFrames = 0;
        context.phase = Phase::Paused;
        break;
    case Phase::Paused:
        EqualDocument(context.paused, CaptureSceneDocument(*context.runtime, *context.renderer));
        Require(context.renderer->GetGameCameraState().camera2world == context.pausedCamera,
            "Paused runtime camera continued moving");
        if (++context.phaseFrames < 3) break;
        Require(play.RequestPause(), "Resume request rejected");
        context.phase = Phase::AwaitResume;
        break;
    case Phase::AwaitResume: {
        Require(play.IsSimulating(), "Resume did not commit");
        // Mutate disposable runtime authoring fields too. Restart must restore
        // the frozen Play document, rather than recapturing the live world.
        const auto camera = FindGameCameraEntity(context.runtime->get_world());
        camera.get_mut<GameCameraComponent>().settings.fov = 91.0f;
        camera.get_mut<GameCameraComponent>().settingsDirty = true;
        camera.modified<GameCameraComponent>();
        const auto runtimeBeacon = EntityByIdentity(*context.runtime, context.staticBeaconIdentity);
        runtimeBeacon.get_mut<MaterialComponent>().instance.reset();
        runtimeBeacon.modified<MaterialComponent>();
        CheckBeaconMaterials(*context.authoring, context);
        context.renderer->GetParticles().front()->config.emitterPos = {100.0f, 200.0f, 300.0f};
        // Restart restores authored entities while keeping live render adjustments.
        auto settings = context.renderer->GetRenderSettings();
        settings.bloomExposure = 1.75f;
        context.renderer->SetRenderSettings(settings);
        context.authored[kSceneRenderSettings]["bloomExposure"] = 1.75f;
        context.countBeforeRestart = context.sceneInitializations;
        Require(context.gameplay->gameFlow.Request(GameFlowCommand::Restart), "Restart request rejected");
        context.phase = Phase::AwaitRestart;
        break;
    }
    case Phase::AwaitRestart:
        Require(context.sceneInitializations == context.countBeforeRestart + 1,
            "Restart did not reconstruct the runtime scene");
        EqualDocument(context.authored, CaptureSceneDocument(*context.runtime, *context.renderer));
        CheckBeaconMaterials(*context.runtime, context);
        context.phase = Phase::AwaitRestartUpdate;
        break;
    case Phase::AwaitRestartUpdate:
        Require(context.firstSimulationUpdates == 2, "Restart did not resume the reconstructed scene");
        Require(play.RequestStop(), "Stop request rejected");
        context.phase = Phase::AwaitStop;
        break;
    case Phase::AwaitStop:
        Require(!play.IsPlaying(), "Stop did not commit");
        CheckAuthoringRestored(context);
        Require(play.RequestPlay(), "A second Play request failed");
        context.phase = Phase::AwaitSecondPlay;
        break;
    case Phase::AwaitSecondPlay:
        Require(context.renderer->GetModelResourceStatistics().uploads == context.assetUploads,
            "Restart or repeated Play uploaded shared assets again");
        Require(play.IsSimulating() && context.firstSimulationUpdates == context.playCycles + 3,
            "A second Play did not reconstruct the original authored scene");
        Require(play.RequestStop(), "Second Stop request rejected");
        context.phase = Phase::AwaitFinalStop;
        break;
    case Phase::AwaitFinalStop:
        Require(!play.IsPlaying(), "Second Stop did not commit");
        CheckAuthoringRestored(context);
        Require(context.renderer->GetModelResourceStatistics().assets == context.assetCount,
            "Repeated Play/Stop retained runtime-only GPU assets");
        if (++context.playCycles < 10) {
            Require(play.RequestPlay(), "Repeated Play request rejected");
            context.phase = Phase::AwaitSecondPlay;
            break;
        }
        std::puts("PASS 10 Play/Stop cycles share immutable GPU assets without additional uploads");
        context.phase = Phase::Done;
        glfwSetWindowShouldClose(context.renderer->GetGLFWWindow(), GLFW_TRUE);
        break;
    case Phase::Done:
        break;
    }
}

ApplicationOptions Options(Context& context, const fs::path& outputDirectory) {
    ApplicationOptions options;
    options.createScene = [&context]() { return std::make_unique<ObservedScene>(context); };
    options.editorAvailable = true;
    options.showEditorInitially = true;
    options.editingProject = true;
    options.playInEditorAvailable = true;
    options.genericScene = true;
    options.imguiIniPath = Utf8(outputDirectory / "integration-layout.ini");
    options.windowTitle = "Generic scene integration test (hidden)";
    options.configureRenderer = [&context](RenderSystem& renderer) { context.renderer = &renderer; };
    return options;
}

void TestPlayAndDocumentReopen(const fs::path& outputDirectory) {
    Context context;
    Json authored;
    RenderSettings savedSettings;
    const auto savedFile = outputDirectory / fs::u8path("通用场景回归.scene.json");
    {
        auto options = Options(context, outputDirectory);
        options.updateAudio = [&context](AudioSystem&, const PlayerState&, const FrameExecution&) {
            DriveTransport(context);
        };
        Application application(std::move(options));
        // Application creates a hidden GLFW window; do not call ShowMainWindow.
        TestGeometryPage(*context.renderer, outputDirectory);
        TestModelResourceOwnership(context);
        SeedAuthoring(context);
        context.started = std::chrono::steady_clock::now();
        application.Run();
        Require(context.phase == Phase::Done, "The integration app exited before completing transport checks");
        savedSettings = context.renderer->GetRenderSettings();
        Require(savedSettings.bloomExposure == 1.75f, "Stop lost the render settings edited in Play");
        authored = CaptureSceneDocument(*context.authoring, *context.renderer);
        std::ofstream saved(savedFile);
        saved << authored.dump(2);
        saved.close();
        Require(!saved.fail(), "Cannot write the integration scene document");
    }
    std::cout << "[PASS] imported meshes, deletion, hierarchy, camera, lights and particles survive Play\n"
        << "[PASS] physics advances, Pause freezes, Restart restores the Play document\n"
        << "[PASS] Stop retains original unsaved entities, physics handles and resources; second Play works\n";

    Context malformed;
    const auto brokenFile = outputDirectory / "malformed.scene.json";
    { std::ofstream broken(brokenFile); broken << "{\"schemaVersion\":1}"; }
    bool rejected = false;
    try {
        auto options = Options(malformed, outputDirectory);
        options.sceneSnapshotPath = Utf8(brokenFile);
        Application invalidApplication(std::move(options));
    } catch (const std::runtime_error& error) {
        rejected = std::string(error.what()).find("Scene document") != std::string::npos;
    }
    Require(rejected, "A malformed scene document was not rejected during construction");

    Context reopened;
    {
        auto options = Options(reopened, outputDirectory);
        options.sceneSnapshotPath = Utf8(savedFile);
        Application application(std::move(options));
        EqualDocument(authored, CaptureSceneDocument(*reopened.authoring, *reopened.renderer));
        CheckBeaconMaterials(*reopened.authoring, context);
        Require(reopened.renderer->GetGameCameraState().cameraFov == 63.0f,
            "Reopening did not restore authored camera settings");
        Require(reopened.renderer->GetRenderSettings() == savedSettings,
            "Reopening did not restore saved Render Settings from the generic scene document");
    }
    std::cout << "[PASS] malformed document construction cleans up; a fresh Application reloads a Unicode scene path\n";
    std::cout << "[PASS] generic scene Render Settings survive Play edits, Restart, Stop, save and reopen\n";
    std::cout << "[PASS] independent PBR material instances reach draw batches and survive Play, Restart, Stop and reopen\n";
}

struct NativeContext {
    RenderSystem* renderer = nullptr;
    SceneManager* authoring = nullptr;
    SceneManager* runtime = nullptr;
    GameplayState* gameplay = nullptr;
    int initialized = 0;
    int updates = 0;
    int phase = 0;
    int pausedFrames = 0;
    int updatesAtPause = 0;
    int originalEntities = 0;
    flecs::entity_t originalCompound = 0;
    uint32_t originalBody = JPH::BodyID::cInvalidBodyID;
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
};

class ObservedNativeScene final : public GameScene {
public:
    ObservedNativeScene(NativeContext& context, std::unique_ptr<GameScene> scene)
        : mContext(context), mScene(std::move(scene)) {}
    void Init(RenderSystem* renderer, SceneManager* scene, PhysicsSystem* physics,
        InputSystem* input, EventSystem* events, GameplayState* state,
        AnimationSystem* animation, AudioSystem* audio) override {
        mScene->Init(renderer, scene, physics, input, events, state, animation, audio);
        mPhysics = physics;
        mInput = input;
        if (!mContext.authoring) mContext.authoring = scene;
        else mContext.runtime = scene;
        mContext.gameplay = state;
        ++mContext.initialized;
    }
    void Update(float dt) override {
        if (++mContext.updates != 1) {
            mScene->Update(dt);
            return;
        }

        auto& state = *mContext.gameplay;
        const auto initialCamera = state.camera;
        Require(state.player.CanControl() && state.camera.RequestFollow(),
            "Bikers could not start the stability check with a live rider and follow camera");
        Require(state.camera.ToggleGameplayCamera() && state.camera.FreeFlightOwnsDriveInput(),
            "Bikers could not enter manual free camera");

        const auto bike = mContext.runtime->find_entity("Bike_0");
        Require(IsEntityAlive(bike) && bike.has<CompoundParent>(), "Bikers has no live chassis");
        const JPH::BodyID chassis(bike.get<CompoundParent>().bodyID);
        auto& bodies = mPhysics->GetJoltSystem()->GetBodyInterface();
        Require(bodies.IsAdded(chassis), "Bikers chassis is missing from physics");
        // Perturb roll immediately before the native update, so only the bike
        // controller can correct it before the next physics step.
        const auto rolled = bodies.GetRotation(chassis) * JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), 0.2f);
        bodies.SetRotation(chassis, rolled, JPH::EActivation::Activate);
        Require(std::abs(bodies.GetRotation(chassis).RotateAxisX().GetY()) > 0.1f,
            "Bikers chassis roll perturbation was not applied");
        const bool previousInputEnabled = mInput->IsGameplayInputEnabled();
        mInput->SetGameplayInputEnabled(false);
        mScene->Update(dt);
        mInput->SetGameplayInputEnabled(previousInputEnabled);
        Require(std::abs(bodies.GetRotation(chassis).RotateAxisX().GetY()) < 0.02f && state.player.CanControl(),
            "Bikers chassis lost balance when gameplay input was suppressed in free camera");
        Require(state.camera.ToggleGameplayCamera() && state.camera.State().mode == CameraMode::Follow,
            "Bikers could not exit manual free camera");
        state.camera = initialCamera;
        std::cout << "[PASS] Bikers chassis balances in manual free camera with gameplay input suppressed\n";
    }
    void RefreshPlayerMotion(float dt) override { mScene->RefreshPlayerMotion(dt); }
    void RefreshEditorCameraPreview() override { mScene->RefreshEditorCameraPreview(); }
    void UpdatePresentation(float dt) override { mScene->UpdatePresentation(dt); }
    void Shutdown() override { mScene->Shutdown(); }
private:
    NativeContext& mContext;
    std::unique_ptr<GameScene> mScene;
    PhysicsSystem* mPhysics = nullptr;
    InputSystem* mInput = nullptr;
};

void TestNativeBikersCompatibility(const fs::path& outputDirectory) {
    NativeContext context;
    std::string materialPath;
    MaterialInstance edited;
    const auto checkMaterial = [&](SceneManager& scene) {
        const auto entity = scene.get_world().lookup(materialPath.c_str());
        Require(IsEntityAlive(entity) && entity.has<MaterialComponent>() && entity.get<MaterialComponent>().instance == edited,
            "Native material instance was lost on " + materialPath);
    };
    RenderSettings savedSettings;
    savedSettings.path = RenderPath::Forward;
    savedSettings.vsyncEnabled = true;
    savedSettings.msaaSamples = 8;
    savedSettings.superResolution = SuperResolution::DlssQuality;
    savedSettings.taaEnabled = true;
    savedSettings.taaHistoryWeight = 0.72f;
    savedSettings.ssrEnabled = false;
    savedSettings.ssaoEnabled = false;
    savedSettings.ssgi = {true, true, 2.5f, 7.0f, 8, ScreenSpaceGiMethod::RayMarch, 3, 14, 2.0f};
    savedSettings.iblEnabled = false;
    savedSettings.environment = {2.0f, 0.6f, 0.3f, {0.5f, 0.6f, 0.7f}, 0.75f, -25.0f, true};
    savedSettings.bloomEnabled = false;
    savedSettings.bloom = {1.1f, 0.6f, 0.4f, 6.0f};
    savedSettings.bloomStrength = 0.8f;
    savedSettings.bloomExposure = 0.6f;
    savedSettings.toneMapping = {false, {2.0f, 0.2f, 2.5f, 0.5f, 0.1f}};
    savedSettings.particlesEnabled = false;
    savedSettings.frustumCullingEnabled = true;
    savedSettings.frustumCullingPadding = 2.0f;
    savedSettings.mosaicEnabled = true;
    const auto snapshot = outputDirectory / fs::u8path("渲染设置.snapshot.json");
    const auto descriptor = ProjectDescriptor::Load("Projects/Bikers/Bikers.steerproj");
    auto options = bikers::CreateOptions(descriptor, true);
    Require(!options.genericScene, "Native Bikers was routed through generic scene reconstruction");
    const auto factory = options.createScene;
    options.createScene = [&context, factory] { return std::make_unique<ObservedNativeScene>(context, factory()); };
    const auto configure = options.configureRenderer;
    options.configureRenderer = [&context, configure](RenderSystem& renderer) {
        configure(renderer);
        context.renderer = &renderer;
    };
    const auto initializeAudio = options.initializeAudio;
    options.initializeAudio = [initializeAudio](AudioSystem& audio) {
        initializeAudio(audio);
        audio.SetMasterVolume(0.0f);
    };
    // Test the shipped native factory without reading/writing a user's local
    // scene snapshot or dock layout from an existing Bikers editing session.
    options.sceneSnapshotPath.clear();
    options.imguiIniPath = Utf8(outputDirectory / "native-layout.ini");
    const auto updateAudio = options.updateAudio;
    options.updateAudio = [&context, &savedSettings, &checkMaterial, updateAudio](AudioSystem& audio, const PlayerState& player, const FrameExecution& frame) {
        updateAudio(audio, player, frame);
        Require(std::chrono::steady_clock::now() - context.started < std::chrono::seconds(90),
            "Native Bikers smoke test timed out");
        auto& play = *context.renderer->GetEditorPlayController();
        Require(play.Error().empty(), "Native Bikers Play failed: " + play.Error());
        if (context.phase == 0) {
            Require(context.originalEntities > 100 && context.updates == 0, "Native editor scene is missing or simulated early");
            Require(play.RequestPlay(), "Native Play request rejected");
            context.phase = 1;
        } else if (context.phase == 1) {
            Require(play.IsSimulating() && context.initialized == 2 && context.runtime != context.authoring,
                "Native Play did not use an isolated native scene factory");
            Require(context.runtime->get_entity_count() >= context.originalEntities,
                "Native Play lost authored native entities");
            checkMaterial(*context.runtime);
            if (context.updates < 3) return;
            Require(context.gameplay->gameFlow.Request(GameFlowCommand::Restart), "Native Restart request rejected");
            context.phase = 10;
        } else if (context.phase == 10) {
            Require(context.initialized == 3 && play.IsSimulating(), "Native Restart did not reconstruct its world");
            checkMaterial(*context.runtime);
            Require(context.runtime->get_entity_count() >= context.originalEntities, "Native Restart lost model entities");
            Require(play.RequestPause(), "Native Pause request rejected");
            context.phase = 2;
            context.updatesAtPause = context.updates;
        } else if (context.phase == 2) {
            Require(play.IsPaused() && context.updates == context.updatesAtPause,
                "Native scene continued updating while editor transport was paused");
            if (++context.pausedFrames < 2) return;
            context.renderer->SetRenderSettings(savedSettings);
            Require(play.RequestStop(), "Native Stop request rejected");
            context.phase = 3;
        } else if (context.phase == 3) {
            Require(!play.IsPlaying() && context.authoring->get_entity_count() == context.originalEntities,
                "Native Stop did not restore the authoring scene");
            const auto compound = context.authoring->get_world().entity(context.originalCompound);
            Require(IsEntityAlive(compound) && compound.get<CompoundParent>().bodyID == context.originalBody,
                "Native Stop did not retain the original compound body");
            context.phase = 4;
            glfwSetWindowShouldClose(context.renderer->GetGLFWWindow(), GLFW_TRUE);
        }
    };
    {
        Application application(std::move(options));
        context.originalEntities = context.authoring->get_entity_count();
        context.authoring->get_world().each([&](flecs::entity entity, const CompoundParent& compound) {
            if (!context.originalCompound) { context.originalCompound = entity.id(); context.originalBody = compound.bodyID; }
        });
        Require(context.originalCompound != 0, "Native Bikers factory has no compound vehicle body");
        context.authoring->get_world().each([&](flecs::entity e, const MaterialComponent& mat, const LocalTransform&) {
            if (!materialPath.empty() || !e.name().size() || !e.has<MeshComponent>()) return;
            const auto* source = context.renderer->GetSourceMaterial(mat.materialIndex);
            if (!source) return;
            materialPath = e.path().c_str();
            edited = MakeMaterialInstance(*source);
            edited.properties.ior = 1.85f;
            edited.properties.specularFactor = 0.375f;
        });
        Require(!materialPath.empty(), "No editable native mesh");
        auto entity = context.authoring->get_world().lookup(materialPath.c_str());
        entity.set<MaterialComponent>({entity.get<MaterialComponent>().materialIndex, edited});
        application.Run();
        Require(context.phase == 4, "Native Bikers smoke test exited before Stop");
        checkMaterial(*context.authoring);
        Require(context.renderer->GetRenderSettings() == savedSettings, "Native Stop lost the render settings edited in Play");
        Require(EngineUi::SaveProject(context.authoring, context.renderer, Utf8(snapshot)), "Native Render Settings snapshot save failed");
    }
    {
        auto reopened = bikers::CreateOptions(descriptor, true);
        NativeContext restored;
        reopened.createScene = [&restored, factory] { return std::make_unique<ObservedNativeScene>(restored, factory()); };
        reopened.sceneSnapshotPath = Utf8(snapshot);
        reopened.imguiIniPath = Utf8(outputDirectory / "native-layout.ini");
        RenderSystem* renderer = nullptr;
        const auto configureReopened = reopened.configureRenderer;
        reopened.configureRenderer = [&renderer, configureReopened](RenderSystem& r) {
            configureReopened(r);
            renderer = &r;
        };
        Application application(std::move(reopened));
        checkMaterial(*restored.authoring);
        Require(renderer->GetRenderSettings() == savedSettings,
            "Reopening Bikers did not restore all saved Render Settings from the native snapshot");
    }
    std::cout << "[PASS] Bikers Render Settings and material instance survive Play, Stop, snapshot save and reopen\n";
    std::cout << "[PASS] native Bikers factory, compound vehicle, simulation, Restart, Pause and original-world Stop remain compatible\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        Require(argc == 2, "Usage: GenericPlayIntegrationTests.exe <output-directory>");
        const auto outputDirectory = fs::absolute(fs::u8path(argv[1]));
        fs::create_directories(outputDirectory);
        TestPlayAndDocumentReopen(outputDirectory);
        TestNativeBikersCompatibility(outputDirectory);
        std::cout << "Generic Play integration checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}

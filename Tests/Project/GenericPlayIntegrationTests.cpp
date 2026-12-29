#include "Runtime/Core/Application.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Scene/blank.hpp"
#include "Runtime/Scene/SceneManager.hpp"
#include "Runtime/Scene/EditorSceneAdapter.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include "Runtime/Project/ProjectDescriptor.hpp"
#include "Runtime/Project/GenericProject.hpp"
#include "Runtime/Project/ProjectStorage.hpp"
#include "Applications/Editor/SceneWorkspace.hpp"
#include <imgui_internal.h>
#include "Projects/Bikers/BikersProject.hpp"
#include "Runtime/AudioSystem/AudioSystem.hpp"
#include "Runtime/Input/InputSystem.hpp"
#include "Runtime/Physics/PhysicsSystem.hpp"
#include "Runtime/UI/SceneNumericBaseline.hpp"
#include "Runtime/UserState/GameplayState.hpp"
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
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
    std::string walkerIdentity;
    float pausedAnimationTime = 0.f;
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
        else {
            mContext.runtime = scene;
            // This blank scene is initialized before document restoration. Count even
            // transient bodies, including any created for parts deleted in the editor.
            scene->get_world().observer().with<PhysicsBody>().event(flecs::OnAdd)
                .each([this](flecs::entity) { ++mBodyAdds; });
        }
        ++mContext.sceneInitializations;
    }

    void Update(float dt) override {
        if (mFirstUpdate) {
            Require(mScene != mContext.authoring, "Play reused the authoring SceneManager");
            EqualDocument(mContext.authored, CaptureSceneDocument(*mScene, *mContext.renderer));
            auto& world = mScene->get_world();
            auto& physics = *mScene->get_physics_system()->get_system();
            Require(mBodyAdds == world.count<PhysicsBody>() && mBodyAdds == physics.GetNumBodies(),
                "Document restoration created temporary or orphaned physics bodies");
            world.each([&](flecs::entity part, const ModelPartSource&, const EntityStatus& status, const WorldTransform& pose) {
                Require(part.has<PhysicsBody>() == status.has_physics, "Restored body ignored the part's physics flag");
                if (!status.has_physics) return;
                const JPH::BodyID id(part.get<PhysicsBody>().bodyID);
                const auto& bodies = physics.GetBodyInterface();
                Require(bodies.IsAdded(id), "Restored part is missing from broad phase");
                const auto p = bodies.GetPosition(id);
                Require(glm::distance(glm::vec3(p.GetX(), p.GetY(), p.GetZ()), glm::vec3(pose.matrix[3])) < 1e-3f,
                    "Restored body did not use the final world transform");
            });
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
    uint32_t mBodyAdds = 0;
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

void TestSceneNumericBaseline(Context& context, const fs::path& outputDirectory) {
    auto& scene = *context.authoring;
    auto& renderer = *context.renderer;
    const auto sun = scene.get_world().lookup("MainSun");
    const auto initialSettings = renderer.GetRenderSettings();
    const auto initialLight = sun.get<LightComponent>();
    const auto* initial = scene_numeric_baseline::Render();
    Require(initial && initial->taaHistoryWeight == initialSettings.taaHistoryWeight,
        "Opening the scene did not initialize its numeric checkpoint");

    auto settings = initialSettings;
    settings.taaEnabled = false;
    settings.taaHistoryWeight = 0.82f;
    renderer.SetRenderSettings(settings);
    auto light = initialLight;
    light.intensity = 3.5f;
    sun.set<LightComponent>(light);
    Require(EngineUi::SaveProject(&scene, &renderer, Utf8(outputDirectory / "numeric-checkpoint.snapshot.json")),
        "Cannot save the numeric checkpoint fixture");

    settings.taaHistoryWeight = 0.66f;
    renderer.SetRenderSettings(settings);
    light.intensity = 7.0f;
    sun.set<LightComponent>(light);
    Require(!EngineUi::SaveProject(&scene, &renderer, Utf8(outputDirectory)),
        "Saving a snapshot over a directory unexpectedly succeeded");
    const auto* savedRender = scene_numeric_baseline::Render();
    const auto* savedSun = scene_numeric_baseline::Entity(sun);
    Require(savedRender && savedRender->taaHistoryWeight == 0.82f &&
        savedSun && savedSun->light && savedSun->light->intensity == 3.5f,
        "The successful save did not preserve numeric values before they were displayed");

    flecs::world otherWorld;
    const auto unrelated = otherWorld.make_alive(sun.id()).set<LightComponent>(light);
    Require(!scene_numeric_baseline::Entity(unrelated),
        "An entity in another world inherited a checkpoint with the same entity ID");

    renderer.SetRenderSettings(initialSettings);
    sun.set<LightComponent>(initialLight);
    scene_numeric_baseline::Capture(&scene, &renderer);
    std::puts("PASS saved numeric values survive later edits and stay scoped to the authoring world");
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
    const auto disabled = scene.LoadModel(&renderer, "Assets/Models/newspapaer.glb", ModelPhysicsType::Static);
    Require(disabled.has<PhysicsBody>(), "Ordinary static imports must immediately create a collider");
    disabled.set<EntityStatus>({true, false});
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

    // Two imports share immutable resources, not playback data. Remove the
    // original owner on one before saving to exercise component promotion.
    auto walker = scene.LoadModel(&renderer, "Assets/Models/walkingCharacter.glb", ModelPhysicsType::Static);
    auto other = scene.LoadModel(&renderer, "Assets/Models/walkingCharacter.glb", ModelPhysicsType::Dynamic,
        1.f, glm::translate(glm::mat4(1), {2.f, 0.f, 0.f}));
    const auto firstRig = walker.get<SkinComponent>().instance;
    const auto otherRig = other.get<SkinComponent>().instance;
    Require(firstRig != otherRig && firstRig->asset == otherRig->asset, "Skeleton asset ownership");
    context.walkerIdentity = walker.get<SceneEntityIdentity>().value;
    auto& animator = firstRig->animator;
    animator.states = {{"Walk", 0, true, "speed", {{0.f, 0}, {1.f, 0}}}, {"Fast", 0, true}};
    animator.transitions = {{"Walk", "Fast", .2f, {{"speed", AnimatorCompare::Greater, .9f}}}};
    animator.parameters["speed"] = .4f;
    animator.events = {{0, .15f, "step"}};
    Require(animator.PlayState(firstRig->asset->clips, "Walk"), "Failed to set initial state");
    firstRig->preview.emplace(animator);
    firstRig->preview->speed = 3.f;
    firstRig->preview->currentTime = .75f;
    const int arm = otherRig->asset->FindNode("mixamorig:LeftArm");
    const int elbow = otherRig->asset->FindNode("mixamorig:LeftForeArm");
    const int hand = otherRig->asset->FindNode("mixamorig:LeftHand");
    otherRig->chains.push_back({arm, elbow, hand, {.3f, 1.f, .2f}, {0.f, 1.f, 0.f}, .5f});
    otherRig->constraints.push_back({elbow, glm::vec3(-60.f), glm::vec3(60.f)});
    otherRig->animator.Pause();
    scene.DestroyEntity(other);
    Require(scene.get_world().count<AnimatorComponent>() == 2 && scene.get_world().count<SkinComponent>() == 3,
        "Deleting a mesh must preserve the remaining animation player");

    const auto parentPose = glm::translate(glm::mat4(1.0f), {5.0f, 1.0f, 0.0f});
    const auto parent = scene.get_world().entity("AuthoredParent")
        .set<LocalTransform>({parentPose})
        .set<WorldTransform>({parentPose});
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
        {
            auto runtimeRig = EntityByIdentity(*context.runtime, context.walkerIdentity).get<SkinComponent>().instance;
            auto editorRig = EntityByIdentity(*context.authoring, context.walkerIdentity).get<SkinComponent>().instance;
            Require(runtimeRig != editorRig && runtimeRig->asset == editorRig->asset && !runtimeRig->preview &&
                runtimeRig->animator.currentTime > 0 && editorRig->animator.currentTime == 0 &&
                runtimeRig->animator.speed == 1.f && editorRig->preview && editorRig->preview->currentTime == .75f,
                "Play must advance only the runtime animator and ignore the editor preview");
        }
        Require(play.RequestPause(), "Pause request rejected");
        context.phase = Phase::AwaitPause;
        break;
    case Phase::AwaitPause:
        Require(play.IsPaused(), "Pause did not commit");
        context.paused = CaptureSceneDocument(*context.runtime, *context.renderer);
        context.pausedAnimationTime = EntityByIdentity(*context.runtime, context.walkerIdentity)
            .get<AnimatorComponent>().Controller().currentTime;
        context.pausedCamera = context.renderer->GetGameCameraState().camera2world;
        context.phaseFrames = 0;
        context.phase = Phase::Paused;
        break;
    case Phase::Paused:
        EqualDocument(context.paused, CaptureSceneDocument(*context.runtime, *context.renderer));
        Require(context.pausedAnimationTime == EntityByIdentity(*context.runtime, context.walkerIdentity)
            .get<AnimatorComponent>().Controller().currentTime, "Animator advanced while paused");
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
        TestSceneNumericBaseline(context, outputDirectory);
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
        Require(reopened.authoring->get_world().count<AnimatorComponent>() == 2 &&
            reopened.authoring->get_world().count<SkinComponent>() == 3, "Missing actors after re-opening");
        std::puts("PASS skinned imports, independent animators, IK, constraints, graph, preview and Play isolation");
        Require(reopened.renderer->GetGameCameraState().cameraFov == 63.0f,
            "Reopening did not restore authored camera settings");
        Require(reopened.renderer->GetRenderSettings() == savedSettings,
            "Reopening did not restore saved Render Settings from the generic scene document");
    }
    std::cout << "[PASS] malformed document construction cleans up; a fresh Application reloads a Unicode scene path\n";
    std::cout << "[PASS] generic scene Render Settings survive Play edits, Restart, Stop, save and reopen\n";
    std::cout << "[PASS] independent PBR material instances reach draw batches and survive Play, Restart, Stop and reopen\n";
}

// Drive the real File menu with ImGui input after the hidden editor has stopped
// simulating. Bind the host callbacks to a temporary package, never repo Assets.
void TestSceneMenu(Context& context, const ProjectDescriptor& project) {
    apps::SceneWorkspace workspace{project, "main"}, next;
    auto& renderer = *context.renderer;
    auto& actions = renderer.ProjectActions();
    workspace.Configure(actions, renderer, next, project.assetRoot);
    auto& io = ImGui::GetIO();
    UserState ui;
    ui.editor.showEngineUi = true;
    bool running = true;
    const auto frame = [&] {
        io.DisplaySize = ImVec2(1280, 800);
        io.DeltaTime = 1.0f / 60;
        ImGui::NewFrame();
        EngineUi::DrawMainMenuBar(&renderer, context.authoring, ui.editor, ui.render, ui.capabilities, running);
        ImGui::Render();
    };
    const auto activate = [&](ImGuiID id) {
        ImGui::ActivateItemByID(id);
        frame(); frame();
    };
    const auto window = [](const char* name) {
        auto* w = ImGui::FindWindowByName(name);
        Require(w && w->Active, std::string("Missing menu window: ") + name);
        return w;
    };
    const auto file = [&](const char* item) {
        activate(ImHashStr("File", 0, window("##MainMenuBar")->GetID("##MenuBar")));
        activate(window("###Menu_00")->GetID(item));
    };
    const auto button = [&](const char* label) {
        activate(window("###SaveBeforeProjectChange")->GetID(label));
    };
    const auto chooseMain = [&] {
        file("Open Scene");
        activate(ImHashStr("Main", 0, window("###Menu_01")->GetID("main")));
    };
    frame(); frame();
    file("Save Scene As...");
    io.AddInputCharactersUTF8("Main"); frame();
    button("Save");
    Require(!actions.error.empty() && workspace.editingScene == "main" && running, "Duplicate scene changed the current world");
    activate(window("###SaveBeforeProjectChange")->GetID("##SceneName"));
    io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); frame();
    io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); frame();
    io.AddInputCharactersUTF8("夜景"); frame();
    button("Save");
    Require(running && actions.error.empty() && actions.scenes.size() == 3 && actions.scenes.back().name == "夜景" &&
        actions.activeScene == actions.scenes.back().id, "Save Scene As did not bind a named copy: " + actions.error);
    const auto copyId = actions.activeScene;
    context.authoring->DestroyEntity(context.authoring->find_entity("MainSun"));
    io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_S, true); frame();
    io.AddKeyEvent(ImGuiKey_S, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); frame();
    Require(workspace.project->ReadScene(copyId)["entities"].size() == 1 &&
        workspace.project->ReadScene("main")["entities"].size() == 2, "Ctrl+S did not edit just the new copy");
    chooseMain(); button("Cancel");
    Require(running && !next.project && actions.activeScene == copyId, "Cancel switched scenes");
    file("Set as Startup Scene");
    Require(actions.startupScene == copyId && ProjectDescriptor::Load(project.filePath).startupScene == copyId,
        "Startup selection did not persist");
    chooseMain(); button("Discard");
    Require(!running && next.project && next.editingScene == "main" && next.project->startupScene == copyId,
        "Open Scene changed startup or queued the wrong scene");
    // Exercise a second transition independently, still using the edited copy.
    next = {};
    running = true;
    frame();
    file("New Scene...");
    io.AddInputCharactersUTF8("新关卡"); frame();
    button("Discard and Create");
    Require(!running && next.project && next.project->Scene(next.editingScene).name == "新关卡" &&
        next.project->ReadScene(next.editingScene)["entities"].size() == 2 &&
        next.project->ReadScene(copyId)["entities"].size() == 1, "New Scene did not create a separate default world");
    project_storage::SetStartupScene(*next.project, project.startupScene);

    // A recent entry from another package must go through the project switch
    // and keep the selected scene through the existing save/discard dialog.
    auto secondDocument = NewSceneDocument();
    secondDocument[kSceneRenderSettings]["bloomExposure"] = 2.25f;
    const auto recent = project_storage::Save(project.filePath.parent_path() / "RecentWorld.steerproj",
        project.assetRoot, NewSceneDocument());
    const auto recentWithLevels = project_storage::AddScene(recent, recent.assetRoot, "夜间关卡", secondDocument);
    const auto recentPath = ProjectPathText(recentWithLevels.filePath);
    const auto& selected = recentWithLevels.scenes.back();
    // A different broken level must not block the requested healthy scene.
    std::ofstream(recentWithLevels.Scene(recentWithLevels.startupScene).path) << "{";
    actions.listRecentProjects = [&] {
        EditorRecentProject entry{recentPath, recentWithLevels.name, recentWithLevels.startupScene};
        for (const auto& scene : recentWithLevels.scenes) entry.scenes.push_back({scene.id, scene.name});
        return std::vector{std::move(entry)};
    };
    int recentOpens = 0;
    actions.openProject = [&](const std::string& path, const std::string& sceneId) -> std::string {
        ++recentOpens;
        next = apps::SceneWorkspace::PrepareOpen(ProjectDescriptor::LoadMetadata(fs::u8path(path)), sceneId);
        return {};
    };
    const auto chooseRecentScene = [&] {
        file("Recent Open");
        activate(ImHashStr(recentWithLevels.name.c_str(), 0, window("###Menu_01")->GetID(recentPath.c_str())));
        activate(ImHashStr(selected.name.c_str(), 0, window("###Menu_02")->GetID(selected.id.c_str())));
    };
    next = {};
    running = true;
    frame();
    chooseRecentScene();
    Require(running && recentOpens == 0, "Recent Open bypassed the save/discard guard");
    button("Cancel");
    Require(running && recentOpens == 0 && !next.project, "Cancel switched to a recent project");
    chooseRecentScene();
    button("Discard");
    Require(!running && recentOpens == 1 && next.project && next.project->filePath == recentWithLevels.filePath &&
        next.editingScene == selected.id && next.project->startupScene == recent.startupScene,
        "Recent Open lost the selected non-startup scene or changed the startup scene");
    Require(next.project->ReadScene(next.editingScene)[kSceneRenderSettings]["bloomExposure"] == 2.25f,
        "Recent Open queued the wrong level document");
    renderer.SetEditorProjectActions({});
    std::cout << "[PASS] File menu duplicate retry, Unicode copy, Ctrl+S, Cancel, startup, Open Scene and New Scene\n";
    std::cout << "[PASS] Recent Open selects a non-startup level through the actual menu and save/discard guard\n";
}

void TestRenderSettingsPanel() {
    const std::unique_ptr<ImGuiContext, decltype(&ImGui::DestroyContext)> context(ImGui::CreateContext(), ImGui::DestroyContext);
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1100, 1900);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* atlas;
    int atlasWidth, atlasHeight;
    io.Fonts->GetTexDataAsRGBA32(&atlas, &atlasWidth, &atlasHeight);

    RenderSettings render;
    render.path = RenderPath::Deferred;
    render.ssgi.enabled = true;
    render.ddgi.enabled = true;
    EditorState editor;
    RenderCapabilities capabilities;
    capabilities.rayQueryEnabled = true;
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(600, 1900), ImGuiCond_Always);
        EngineUi::DrawRenderSettings(render, {}, editor, capabilities, {}, false);
        ImGui::Render();
        Require(context->ErrorCountCurrentFrame == 0, "Render Settings produced an ImGui stack error");
    };
    const auto activate = [&](ImGuiID id) {
        ImGui::ActivateItemByID(id);
        frame(); frame();
    };
    frame(); frame();
    auto* panel = ImGui::FindWindowByName("Render Settings###RenderSettings");
    Require(panel && panel->Active, "Render Settings did not open");
    ImGuiWindow* body = nullptr;
    const auto openPage = [&](const std::string& name) {
        activate(panel->GetID(("###Render" + name).c_str()));
        const auto id = panel->GetID(("##Render" + name + "Body").c_str());
        body = nullptr;
        for (auto* child : panel->DC.ChildWindows)
            if (child->ChildId == id && child->Active && !child->SkipItems) body = child;
        Require(body != nullptr, "Render Settings could not open page " + name);
    };
    const auto control = [&](const char* name) { activate(body->GetID(name)); };
    const auto method = [&](const char* name) {
        control("##GiMethod");
        const auto& popups = context->OpenPopupStack;
        Require(!popups.empty() && popups.back().Window, "GI method selector did not open");
        activate(popups.back().Window->GetID(name));
    };

    openPage("Gi");
    control("Enable GI");
    Require(!render.giEnabled && render.ssgi.enabled && render.ddgi.enabled && !UsesScreenSpaceGi(render),
        "Disabling GI lost its DDGI and SSGI fallback settings or left screen-space GI running");
    control("Environment / IBL");
    control("Image-based Lighting (IBL)");
    Require(!render.iblEnabled && !render.giEnabled, "IBL must remain editable when GI is disabled");
    openPage("Output");
    openPage("Gi");
    control("Enable GI");
    Require(render.giEnabled && render.ddgi.enabled && render.ssgi.enabled && !render.iblEnabled,
        "Re-enabling GI did not resume the saved DDGI and SSGI fallback settings");

    const auto screenMethod = [&](const char* label, ScreenSpaceGiMethod expected) {
        method(label);
        Require(render.ssgi.enabled && !render.ddgi.enabled && render.ssgi.method == expected,
            std::string("Selected the wrong GI method: ") + label);
    };
    screenMethod("Ray march", ScreenSpaceGiMethod::RayMarch);
    screenMethod("Visibility slices", ScreenSpaceGiMethod::VisibilitySlices);
    screenMethod("Radiance Cascades (RC)", ScreenSpaceGiMethod::RadianceCascades);
    method("DDGI");
    Require(render.ddgi.enabled && render.ssgi.enabled && render.ssgi.method == ScreenSpaceGiMethod::RadianceCascades,
        "DDGI selection did not retain the configured screen-space fallback");
    std::cout << "[PASS] Render Settings GI master, all four methods and independent IBL\n";

    const auto schedule = [&](int index, const char* label) {
        control("Probe scheduling");
        const auto& popups = context->OpenPopupStack;
        Require(!popups.empty() && popups.back().Window, "DDGI scheduler selector did not open");
        activate(ImHashStr(label, 0, popups.back().Window->GetID(index)));
    };
    Require(render.ddgi.schedule == DdgiSchedule::RoundRobin, "Changed DDGI schedule default");
    schedule(1, "Local priority");
    Require(!render.ddgi.skinnedOcclusion && !render.ddgi.skinnedBounce && !render.rayAlphaTest,
        "Dynamic indirect lighting should be opt-in");
    const auto originalRays = render.reflections;
    const auto originalShadows = render.contactShadows;
    control("Skinned indirect occlusion");
    control("Character bounce and sky");
    openPage("Rays");
    control("Shared RT alpha test");
    Require(render.ddgi.skinnedOcclusion && render.ddgi.skinnedBounce && render.rayAlphaTest &&
        render.reflections == originalRays && render.contactShadows == originalShadows,
        "DDGI skin or shared cutout checkbox changed another ray path");
    render.ddgi.skinnedRadius = 3.f;
    render.ddgi.skinnedResponse = .25f;
    openPage("Gi");
    control("Reset pose tuning");
    Require(render.ddgi.skinnedRadius == DdgiSettings{}.skinnedRadius &&
        render.ddgi.skinnedResponse == DdgiSettings{}.skinnedResponse && render.ddgi.skinnedBounce,
        "Pose reset lost the mode or did not restore the defaults");
    control("Skinned indirect occlusion");
    openPage("Rays");
    control("Shared RT alpha test");
    Require(!render.ddgi.skinnedOcclusion && render.ddgi.skinnedBounce && !render.rayAlphaTest,
        "Disabling dynamic GI lost the bounce preference");
    std::cout << "[PASS] Independent skinned DDGI and shared RT cutout settings\n";
    render.ddgi.localRadius = 2.f;
    render.ddgi.localBudget = .5f;
    openPage("Gi");
    control("Show local updates");
    Require(render.ddgi.ShowLocalUpdates() && !render.ddgi.showProbes, "Local DDGI preview failed to activate");
    control("Reset local scheduling");
    Require(render.ddgi.localRadius == 1.5f && render.ddgi.localBudget == .25f && !render.ddgi.showLocalUpdates &&
        render.ddgi.schedule == DdgiSchedule::LocalPriority, "Reset lost the active scheduler");
    control("Show local updates");
    schedule(0, "Round robin");
    Require(render.ddgi.schedule == DdgiSchedule::RoundRobin && !render.ddgi.showLocalUpdates &&
        render.ssgi.enabled && render.ddgi.enabled, "Switching back to cyclic scheduling changed GI");
    std::cout << "[PASS] DDGI scheduling selector, local preview and parameter reset\n";

    openPage("Lighting");
    const auto sunControl = [&](const char* label) {
        activate(ImHashStr(label,0,body->GetID("SunContact")));
    };
    const auto chooseShadow = [&](int index, const char* name) {
        sunControl("##SunShadowMode");
        const auto& popups = context->OpenPopupStack;
        Require(!popups.empty() && popups.back().Window, "Main shadow selector did not open");
        activate(ImHashStr(name,0,popups.back().Window->GetID(index)));
    };
    const auto reflections = render.reflections;
    Require(render.contactShadows.mode == DirectionalShadowMode::Cascades, "Changed legacy shadow default");
    chooseShadow(1,"CSM + RT contact shadows");
    auto& contacts = render.contactShadows;
    Require(contacts.mode == DirectionalShadowMode::Hybrid && contacts.halfResolution && contacts.skinned,
        "Could not enable sun contacts");
    sunControl("Half-resolution contacts");
    sunControl("Skinned contact casters");
    sunControl("Show contact mask");
    Require(!contacts.halfResolution && !contacts.skinned && contacts.showMask && render.reflections == reflections,
        "Contact controls changed reflections or did not update the preview");
    sunControl("Reset contacts");
    Require(contacts == ContactShadowSettings{.mode = DirectionalShadowMode::Hybrid},
        "Reset did not restore contact defaults");
    sunControl("Show contact mask");
    chooseShadow(0,"Cascaded shadow maps (CSM)");
    Require(contacts == ContactShadowSettings{}, "Returning to CSM left a diagnostic mask enabled");
    std::cout << "[PASS] Render Settings directional shadow selector, mask, skin, resolution and reset\n";
}

void TestMultipleProjectScenes(const fs::path& outputDirectory) {
    // Package only an empty asset root. Neither level references external assets,
    // so the hidden Application can use the normal test host's shaders and fonts.
    const auto root = outputDirectory / ("multi-scene-" + NewSceneIdentity());
    Require(fs::create_directory(root), "Cannot create a temporary multi-scene project");
    struct Cleanup {
        fs::path root;
        ~Cleanup() { std::error_code ignored; fs::remove_all(root, ignored); }
    } cleanup{root};
    const auto assets = root / "source/Assets";
    fs::create_directories(assets / "Shaders");
    auto first = NewSceneDocument();
    auto second = NewSceneDocument();
    first[kSceneRenderSettings]["bloomExposure"] = 0.75f;
    second[kSceneRenderSettings]["bloomExposure"] = 1.5f;
    const auto saved = project_storage::Save(root / "World.steerproj", assets, first);
    const auto levels = project_storage::AddScene(saved, saved.assetRoot, "第二关", second);
    project_storage::SetStartupScene(levels, levels.scenes.back().id);
    const auto project = ProjectDescriptor::Load(saved.filePath);
    Context context;
    {
        auto options = GenericProjectOptions(project, true, "main");
        options.createScene = [&] { return std::make_unique<ObservedScene>(context); };
        options.configureRenderer = [&](RenderSystem& renderer) { context.renderer = &renderer; };
        options.updateAudio = [&](AudioSystem&, const PlayerState&, const FrameExecution&) {
            auto& play = *context.renderer->GetEditorPlayController();
            Require(play.Error().empty(), "Multi-scene Play failed: " + play.Error());
            if (context.phase == Phase::Start) {
                context.authored = CaptureSceneDocument(*context.authoring, *context.renderer);
                Require(play.RequestPlay(), "Cannot play the non-startup level");
                context.phase = Phase::AwaitPlay;
            } else if (context.phase == Phase::AwaitPlay) {
                Require(play.IsSimulating() && context.firstSimulationUpdates == 1,
                    "Play did not simulate the selected scene");
                // Runtime changes must not affect the original editing world.
                context.runtime->DestroyEntity(context.runtime->find_entity("MainSun"));
                Require(play.RequestStop(), "Cannot stop the non-startup level");
                context.phase = Phase::AwaitStop;
            } else if (context.phase == Phase::AwaitStop) {
                Require(!play.IsPlaying(), "Stop did not return to the non-startup level");
                EqualDocument(context.authored, CaptureSceneDocument(*context.authoring, *context.renderer));
                context.phase = Phase::Done;
                glfwSetWindowShouldClose(context.renderer->GetGLFWWindow(), GLFW_TRUE);
            }
        };
        Application application(std::move(options));
        Require(context.renderer->GetRenderSettings().bloomExposure == 0.75f,
            "The editor loaded the startup level instead of the selected level");
        Require(IsEntityAlive(context.authoring->find_entity("MainSun")), "New scene has no sun");
        const auto camera = FindGameCameraEntity(context.authoring->get_world());
        Require(IsEntityAlive(camera), "New scene has no PlayerCamera");
        // ObservedScene checks this unsaved lens and the full authoring document
        // on the very first simulation tick, before any runtime edits.
        camera.get_mut<GameCameraComponent>().settings.fov = 63.0f;
        camera.get_mut<GameCameraComponent>().settingsDirty = true;
        camera.modified<GameCameraComponent>();
        application.Run();
        Require(context.phase == Phase::Done, "Multi-scene Play exited before Stop");
        TestSceneMenu(context, project);
    }
    {
        auto options = GenericProjectOptions(ProjectDescriptor::Load(project.filePath), false);
        RenderSystem* renderer = nullptr;
        bool simulated = false;
        options.configureRenderer = [&](RenderSystem& system) { renderer = &system; };
        options.updateAudio = [&](AudioSystem&, const PlayerState&, const FrameExecution& frame) {
            Require(frame.runSimulationSystems && renderer->GetRenderSettings().bloomExposure == 1.5f,
                "Standalone Demo did not simulate the saved startup scene");
            simulated = true;
            glfwSetWindowShouldClose(renderer->GetGLFWWindow(), GLFW_TRUE);
        };
        Application application(std::move(options));
        application.Run();
        Require(simulated, "Standalone Demo exited before loading the startup level");
    }
    std::cout << "[PASS] Editor Play/Stop isolates a selected non-startup scene and Demo runs the saved startup scene\n";
    TestRenderSettingsPanel();
}

struct NativeContext {
    RenderSystem* renderer = nullptr;
    SceneManager* authoring = nullptr;
    SceneManager* runtime = nullptr;
    GameplayState* gameplay = nullptr;
    int initialized = 0;
    int updates = 0;
    float simulatedSeconds = 0.0f;
    bool perturbChassis = true;
    GameScene* activeScene = nullptr;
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
        mContext.activeScene = mScene.get();
        ++mContext.initialized;
    }
    void Update(float dt) override {
        mContext.simulatedSeconds += dt;
        if (++mContext.updates != 1 || !mContext.perturbChassis) {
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

void CheckLevelOneTerrain(SceneManager& scene) {
    const auto root = scene.find_entity("Level1Terrain");
    Require(scene_hierarchy::IsGroup(root) && !IsEntityAlive(root.parent()), "Missing Level 1 terrain group");
    const auto hierarchy = EditorSceneAdapter(&scene).Hierarchy();
    const auto& children = hierarchy->children.at(root.id());
    Require(children.size() == 414, "Expected all 414 retained Level.glb parts under one parent");
    const auto& imports = scene.ModelImports();
    const auto terrain = std::find_if(imports.begin(), imports.end(), [](const ModelImportSource& source) {
        return fs::u8path(source.asset).filename() == "Level.glb";
    });
    Require(terrain != imports.end(), "Missing Level.glb import");
    auto& bodies = scene.get_physics_system()->get_body_interface();
    for (const auto id : children) {
        const auto part = scene.get_world().entity(id);
        Require(part.has<ModelPartSource>() && part.get<ModelPartSource>().instance == terrain->id,
            "A non-terrain entity was grouped with the course");
        if (!part.has<PhysicsBody>()) continue;
        const auto position = bodies.GetPosition(JPH::BodyID(part.get<PhysicsBody>().bodyID));
        const glm::vec3 actual(position.GetX(), position.GetY(), position.GetZ());
        Require(glm::distance(actual, glm::vec3(scene_hierarchy::World(part)[3])) < 0.002f,
            std::string("Terrain collider offset: ") + part.path().c_str());
    }
}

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
    // Forward keeps this preference even though it uses ordinary CSM.
    savedSettings.contactShadows.mode = DirectionalShadowMode::Hybrid;
    savedSettings.contactShadows.rayLength = .32f;
    savedSettings.contactShadows.skinned = false;
    savedSettings.ddgi.schedule = DdgiSchedule::LocalPriority;
    savedSettings.ddgi.localBudget = .35f;
    savedSettings.ddgi.localRadius = 2.25f;
    savedSettings.ddgi.skinnedOcclusion = true;
    savedSettings.ddgi.skinnedBounce = true;
    savedSettings.ddgi.skinnedRadius = 1.75f;
    savedSettings.ddgi.skinnedResponse = .82f;
    savedSettings.rayAlphaTest = true;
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
            CheckLevelOneTerrain(*context.runtime);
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
        CheckLevelOneTerrain(*context.authoring);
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
        const auto terrain = context.authoring->find_entity("Level1Terrain");
        EditorSceneAdapter editor(context.authoring);
        const auto moved = glm::translate(glm::mat4(1), glm::vec3(3, 0, -2));
        Require(editor.SetTransform(terrain.id(), glm::scale(moved, glm::vec3(1.25f))) &&
            editor.SetVisible(terrain.id(), false), "Could not edit the terrain as one group");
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
        CheckLevelOneTerrain(*restored.authoring);
        const auto root = restored.authoring->find_entity("Level1Terrain");
        const auto& local = root.get<LocalTransform>().matrix;
        Require(local[3] == glm::vec4(3, 0, -2, 1) && local[0][0] == 1.25f && !scene_hierarchy::Visible(root),
            "Reopening the snapshot lost terrain translation, scale or visibility");
        Require(renderer->GetRenderSettings() == savedSettings,
            "Reopening Bikers did not restore all saved Render Settings from the native snapshot");
    }
    std::cout << "[PASS] Bikers Render Settings and material instance survive Play, Stop, snapshot save and reopen\n";
    std::cout << "[PASS] native Bikers factory, compound vehicle, simulation, Restart, Pause and original-world Stop remain compatible\n";
}

void CheckLeedsPickups(NativeContext& context, flecs::entity bike) {
    auto& game = *context.gameplay;
    const auto& player = game.player.State();
    auto& scene = *context.runtime;
    const auto& bikeAsset = bike.get<ModelAssetReference>().asset;
    Require(bikeAsset && !bikeAsset->model.scenes.empty(), "No imported bike model");
    const float originalScale = glm::length(glm::vec3(bikeAsset->model.scenes.front().transform[0]));
    const float runtimeScale = glm::length(glm::vec3(bike.get<WorldTransform>().matrix[0]));
    Require(player.bikeScale == 0.75f && player.ExtremeSpeedThreshold() == 27.0f &&
        std::abs(runtimeScale - originalScale * player.bikeScale) < 0.001f,
        "Leeds mesh scale and portal speed threshold must agree");
    Require(scene.get_world().count<RiderBinding>() > 0, "Missing rider binding");
    Require(game.level.totalCollectibles == 6 && game.level.collectedItems == 0 &&
        !player.jumpEnabled && !player.hornEnabled && !player.radioEnabled, "Pickups triggered at spawn");

    // The observer wraps the GameScene. Exercise the native scene's own
    // trigger volumes with a probe following the asphalt under the spawn lane.
    const auto news = scene.find_entity("NewspaperPickup");
    Require(IsEntityAlive(news) && news.get<EntityStatus>().should_render, "Missing newspaper");
    auto& physics = *scene.get_physics_system()->get_system();
    const JPH::BodyID chassis(bike.get<CompoundParent>().bodyID);
    for (float z = 38; z <= 63; z += 0.5f) {
        const JPH::RRayCast ray{JPH::RVec3(0.8f, 1.5f, z), JPH::Vec3(0, -5, 0)};
        JPH::RayCastResult hit;
        Require(physics.GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, JPH::IgnoreSingleBodyFilter(chassis)),
            "No road under the Leeds pickups");
        context.activeScene->UpdateTriggers({0.8f, 1.5f - 5.0f * hit.mFraction + 0.45f, z});
    }
    Require(player.jumpEnabled && player.hornEnabled && player.radioEnabled && game.level.allCollected &&
        game.level.collectedItems == 6, "The spawn lane did not unlock all abilities and six tanks");
    for (const auto* part : {"SpringPickup", "HornPickup", "SatelliteMount", "gas_tank_pickup_0",
        "gas_tank_pickup_1", "gas_tank_pickup_2", "gas_tank_pickup_3", "gas_tank_pickup_4", "gas_tank_pickup_5"}) {
        const auto mounted = bike.lookup(part);
        Require(IsEntityAlive(mounted) && mounted.get<EntityStatus>().should_render && !mounted.has<PhysicsBody>(),
            std::string("Missing or colliding bike attachment: ") + part);
    }
    Require(news.get<EntityStatus>().should_render, "Straight-line riding unexpectedly opened the newspaper");
    context.activeScene->UpdateTriggers(glm::vec3(news.get<WorldTransform>().matrix[3]));
    Require(!news.get<EntityStatus>().should_render &&
        context.renderer->GetRuntimeUiController()->IsWidgetVisible("Assets/ui/UFONews.ui.json"),
        "The newspaper did not display its story");
    std::cout << "[PASS] Scaled Leeds bike, six tanks, spring, horn, radio and optional newspaper" << std::endl;
}

void TestStaticCollisionBlocks() {
    PhysicsSystem physics;
    physics.Init();
    SceneManager scene(&physics);
    scene.Init();
    EditorSceneAdapter editor(&scene);
    EngineModel model;
    model.materials.emplace_back();
    auto& mesh = model.meshes.emplace_back();
    mesh.positions = {{-1,0,-1}, {-1,0,1}, {1,0,1}, {1,0,-1}};
    mesh.indices = {0,1,2, 0,2,3};
    mesh.localAabbMin = {-1,0,-1};
    mesh.localAabbMax = {1,0,1};
    const auto pose = [](float x, float y) {
        return glm::translate(glm::mat4(1.f), glm::vec3(x,y,4.f));
    };
    model.scenes.push_back({0, pose(4,2), "Floor"});
    model.scenes.push_back({0, pose(4,6), "Roof"});
    model.scenes.push_back({0, pose(9,2), "Neighbor"});
    // Many copies of a single mesh, exceeding the old body limit. None are
    // in the first block, so the three foreground parts can be removed in turn.
    for (uint32_t i = 0; i < 65536; ++i)
        model.scenes.push_back({0, glm::translate(glm::mat4(1.f),
            glm::vec3(128.f + 2.f * (i % 256), 2.f, 2.f * (i / 256))), "Tile"});
    auto floor = scene.load_static_model(model, 0, 0, RenderLayer::Default);
    const auto count = physics.get_system()->GetNumBodies();
    Require(count < 1024 && scene.get_world().count<PhysicsBody>() == model.scenes.size(),
            "Large static import lost parts or created too many bodies");
    auto pick = [&](float x, float y) { return scene.raycast_entity({x,y,4.15f}, {0,-1,0}, 20.f); };
    auto roof = pick(4,10);
    auto neighbor = pick(9,10);
    Require(IsEntityAlive(roof) && IsEntityAlive(neighbor) && roof != floor && roof != neighbor &&
            neighbor != floor && pick(4,5) == floor, "Ray selection lost subshape identity");
    const auto id = floor.get<PhysicsBody>().bodyID;
    Require(roof.get<PhysicsBody>().bodyID == id && neighbor.get<PhysicsBody>().bodyID == id,
            "Local parts should share a block");
    auto hits = physics.cast_ray_all_except({4,10,4.15f}, {4,0,4.15f}, JPH::BodyID::cInvalidBodyID);
    Require(hits.size() == 2 && hits[0].entity != hits[1].entity &&
            (hits[0].entity == floor.id() || hits[1].entity == floor.id()) &&
            (hits[0].entity == roof.id() || hits[1].entity == roof.id()),
            "Occlusion must find both overlapping parts but not their neighbor");
    Require(physics.cast_ray_all_except({4,0,4.15f}, {4,10,4.15f}, JPH::BodyID::cInvalidBodyID).size() == 2,
            "Occlusion lost the backs of one-sided triangles");
    JPH::TransformedShape a, b;
    Require(editor.TryGetDebugShape(roof.id(), a) && editor.TryGetDebugShape(floor.id(), b) &&
            a.mShape == b.mShape && std::abs(a.GetWorldSpaceBounds().GetCenter().GetY() - 6.f) < .001f,
            "Expected per-part debug bounds and shared triangle mesh");
    Require(editor.SetTransform(roof.id(), glm::scale(pose(-42,5), glm::vec3(3,1,1))) &&
            pick(-39.5f,10) == roof && pick(4,10) == floor && pick(9,10) == neighbor,
            "A part edit moved or rescaled its siblings");
    auto group = scene.get_world().entity().set<LocalTransform>({glm::mat4(1.f)}).set<WorldTransform>({glm::mat4(1.f)});
    roof.child_of(group);
    neighbor.child_of(group);
    Require(editor.SetTransform(group.id(), glm::translate(glm::mat4(1.f), {4.f,0.f,0.f})) &&
            pick(-38,10) == roof && pick(13,10) == neighbor && pick(4,10) == floor,
            "Grouped edit did not propagate to each child collider");
    scene.DestroyEntity(group);
    Require(!IsEntityAlive(pick(-38,10)) && !IsEntityAlive(pick(13,10)) && pick(4,10) == floor &&
            physics.get_system()->GetNumBodies() == count, "Deleting siblings invalidated the remaining collider");
    auto sphere = physics.create_sphere_body({4,2.5f,4}, .5f);
    auto& bodies = physics.get_body_interface();
    bodies.DeactivateBody(sphere);
    scene.DestroyEntity(floor);
    Require(bodies.IsActive(sphere), "A sleeping prop stayed suspended when its support was deleted");
    bodies.RemoveBody(sphere);
    bodies.DestroyBody(sphere);
    Require(!IsEntityAlive(pick(4,10)) && physics.get_system()->GetNumBodies() == count - 1 &&
            !physics.is_static_block(id), "Last-part deletion left a body or mapping");
    // Emit at least one complete block before encountering the invalid transform.
    std::vector<StaticMeshInstance> invalid;
    for (uint64_t i = 1; i <= 129; ++i) invalid.push_back({i, &mesh, pose(4,2)});
    invalid.back().world = glm::mat4(0.f);
    bool rejected = false;
    try { physics.create_static_mesh_blocks(invalid); }
    catch (const std::runtime_error&) { rejected = true; }
    Require(rejected && physics.get_system()->GetNumBodies() == count - 1 && !IsEntityAlive(pick(4,10)),
            "Failed batch left an orphaned collider");
    std::cout << "[PASS] " << model.scenes.size() << " static parts in " << count
              << " bodies, mesh reuse, selection, occlusion, edits and deletion\n";
}

void TestBikersLevel2(const fs::path& outputDirectory) {
    // Use the shipped catalog and assets, but keep both scene files and ImGui
    // preferences in a scratch project, even if the editor writes on shutdown.
    const auto source = ProjectDescriptor::Load("Projects/Bikers/Bikers.steerproj");
    Require(source.startupScene == "level1" && source.Scene("level1").nativeSnapshot &&
        !source.Scene("level2").nativeSnapshot, "Expected a native first level and a document-backed second level");
    const auto root = outputDirectory / ("bikers-" + NewSceneIdentity());
    Require(fs::create_directory(root), "Cannot create a temporary Bikers project");
    struct Cleanup {
        fs::path root;
        ~Cleanup() { std::error_code ignored; fs::remove_all(root, ignored); }
    } cleanup{root};
    fs::create_directory(root / "Scenes");
    for (const auto& entry : source.scenes) {
        if (entry.nativeSnapshot && !fs::exists(entry.path)) continue;
        fs::copy_file(entry.path, root / "Scenes" / entry.path.filename());
    }
    const auto file = root / source.filePath.filename();
    auto catalog = Json::parse(std::ifstream(source.filePath));
    catalog["assetRoot"] = ProjectPathText(fs::relative(source.assetRoot, root));
    std::ofstream(file) << catalog;
    apps::SceneWorkspace first{ProjectDescriptor::Load(file), "level1"}, second, back;
    const auto editorOptions = [&](apps::SceneWorkspace& workspace, apps::SceneWorkspace& next, NativeContext& context) {
        auto options = bikers::CreateOptions(*workspace.project, true, workspace.editingScene);
        const auto configure = options.configureRenderer;
        options.configureRenderer = [&, configure](RenderSystem& renderer) {
            configure(renderer);
            context.renderer = &renderer;
            EditorProjectActions actions;
            workspace.Configure(actions, renderer, next, workspace.project->assetRoot,
                [](const ProjectDescriptor& project, const std::string& id) { bikers::CreateOptions(project, true, id); });
            renderer.SetEditorProjectActions(std::move(actions));
        };
        options.initializeAudio = [initialize = options.initializeAudio](AudioSystem& audio) {
            initialize(audio);
            audio.SetMasterVolume(0.0f);
        };
        return options;
    };
    {
        NativeContext context;
        Application application(editorOptions(first, second, context));
        auto& actions = context.renderer->ProjectActions();
        Require(actions.activeScene == "level1" && actions.startupScene == "level1" && actions.openScene &&
            std::any_of(actions.scenes.begin(), actions.scenes.end(), [](const auto& s) { return s.id == "level2"; }),
            "Bikers does not list Level 2 in the first level's scene menu");
        const auto error = actions.openScene("level2");
        Require(error.empty() && second.project && second.editingScene == "level2", "Cannot open Bikers Level 2: " + error);
    }
    std::cout << "[PASS] Bikers workspace selected Level 2 from Level 1" << std::endl;

    auto document = second.project->ReadScene("level2");
    // Older Leeds materials predate distance fading. Require the new writer
    // to emit exactly its legacy default while still comparing every field.
    for (auto& item : document.at("entities")) if (item.contains("materialInstance")) {
        auto& properties = item.at("materialInstance").at("properties");
        if (!properties.contains("fadeOutDistance")) properties["fadeOutDistance"] = 0.f;
    }
    const auto expectedSettings = ReadSceneRenderSettings(document);
    const auto& entities = document.at("entities");
    const auto sun = std::find_if(entities.begin(), entities.end(), [](const Json& e) { return e.at("name") == "MainSun"; });
    Require(expectedSettings && sun != entities.end() && sun->contains("light"), "Missing Leeds lighting or render settings");
    NativeContext context;
    context.perturbChassis = false;
    auto options = editorOptions(second, back, context);
    Require(options.genericScene && options.createRuntimeScene &&
        options.sceneSnapshotPath == ProjectPathText(second.project->Scene("level2").path),
        "Level 2 requires the selected scene document and a dedicated gameplay factory");
    const auto observe = [&](auto factory) {
        return [&context, factory] { return std::make_unique<ObservedNativeScene>(context, factory()); };
    };
    options.createScene = observe(options.createScene);
    options.createRuntimeScene = observe(options.createRuntimeScene);
    const auto checkScene = [&](SceneManager& scene, const std::string& stage) {
        const auto light = scene.find_entity("MainSun");
        Require(IsEntityAlive(light) && light.has<LightComponent>() && light.has<SceneEntityIdentity>() &&
            light.get<SceneEntityIdentity>().value == sun->at("id").get<std::string>(), stage + " replaced the Leeds sun");
        EqualDocument(sun->at("light"), SerializeLight(light.get<LightComponent>()), stage + "/MainSun");
        Require(context.renderer->GetRenderSettings() == *expectedSettings, stage + " changed Leeds render settings");
        const bool playing = stage == "Play" || stage == "Standalone";
        // The authored sun stays put. Only the two bike lights and six pickup lights are transient.
        Require(scene.get_world().count<LightComponent>() == (playing ? 9 : 1) &&
            IsEntityAlive(scene.find_entity("Bike_0::headlight")) == playing &&
            IsEntityAlive(scene.find_entity("SpringPickup")) == playing &&
            scene.get_world().count<PortalShardEmitter>() == (playing ? 1 : 0),
            stage + " has the wrong set of Bikers actors or lights");
        Require(scene.get_world().count<SceneEntityIdentity>() >= static_cast<int>(entities.size()),
            stage + " lost authored Leeds entities");
        const auto partCount = scene.get_world().count<PhysicsBody>();
        const auto bodyCount = scene.get_physics_system()->get_system()->GetNumBodies();
        Require(partCount > 50000 && bodyCount < partCount / 4, stage + " lost Leeds static collision batching");
        std::cout << "[PASS] " << stage << " Leeds: " << partCount << " PhysicsBody components, "
                  << bodyCount << " Jolt bodies including runtime actors" << std::endl;
    };
    Phase phase = Phase::Start;
    options.updateAudio = [&, update = options.updateAudio](AudioSystem& audio, const PlayerState& player, const FrameExecution& frame) {
        update(audio, player, frame);
        auto& play = *context.renderer->GetEditorPlayController();
        Require(play.Error().empty(), "Level 2 Play failed: " + play.Error());
        if (phase == Phase::Start) {
            checkScene(*context.authoring, "Editor");
            Require(context.initialized == 1 && !IsEntityAlive(context.authoring->find_entity("Bike_0")),
                "Level 2 spawned a runtime vehicle in the editor");
            context.originalEntities = context.authoring->get_entity_count();
            Require(play.RequestPlay(), "Cannot play Level 2");
            phase = Phase::AwaitPlay;
        } else if (phase == Phase::AwaitPlay) {
            Require(play.IsSimulating() && context.initialized == 2 && context.runtime != context.authoring &&
                frame.runSimulationSystems && context.gameplay->player.CanControl(), "Level 2 did not start isolated gameplay");
            if (context.simulatedSeconds < 0.75f) return;
            checkScene(*context.runtime, "Play");
            Require(!context.gameplay->renderOverrides.iblEnabled &&
                context.gameplay->camera.State().mode == CameraMode::Follow, "Unexpected IBL override or camera mode");
            const auto bike = context.runtime->find_entity("Bike_0");
            Require(IsEntityAlive(bike) && bike.has<CompoundParent>(), "Level 2 has no compound vehicle");
            const JPH::BodyID chassis(bike.get<CompoundParent>().bodyID);
            auto& physics = *context.runtime->get_physics_system()->get_system();
            auto& bodies = physics.GetBodyInterface();
            Require(bodies.IsAdded(chassis), "Level 2 chassis is missing from physics");
            const auto position = bodies.GetPosition(chassis);
            JPH::RayCastResult road;
            const JPH::RRayCast ray{position, JPH::Vec3(0, -1.8f, 0)};
            Require(physics.GetNarrowPhaseQuery().CastRay(ray, road, {}, {}, JPH::IgnoreSingleBodyFilter(chassis)) &&
                bodies.GetMotionType(road.mBodyID) == JPH::EMotionType::Static && std::abs(bodies.GetLinearVelocity(chassis).GetY()) < 1.0f &&
                bodies.GetRotation(chassis).RotateAxisY().GetY() > 0.9f, "Vehicle did not settle upright on the Leeds road");
            std::cout << "[PASS] Level 2 bike settled at (" << position.GetX() << ", " << position.GetY() << ", "
                << position.GetZ() << ") with ground clearance " << road.mFraction * 1.8f << " m" << std::endl;
            CheckLeedsPickups(context, bike);
            phase = Phase::Simulating;
        } else if (phase == Phase::Simulating) {
            Require(context.gameplay->level.allCollected && context.gameplay->player.CanControl(),
                "Pickup state did not survive a full simulation frame");
            Require(play.RequestStop(), "Cannot stop Level 2");
            phase = Phase::AwaitStop;
        } else if (phase == Phase::AwaitStop) {
            Require(!play.IsPlaying() && context.authoring->get_entity_count() == context.originalEntities &&
                !IsEntityAlive(context.authoring->find_entity("Bike_0")), "Stop did not restore the original Level 2 world");
            checkScene(*context.authoring, "Stop");
            phase = Phase::Done;
            glfwSetWindowShouldClose(context.renderer->GetGLFWWindow(), GLFW_TRUE);
        }
    };
    auto application = std::make_unique<Application>(std::move(options));
    application->Run();
    Require(phase == Phase::Done, "Level 2 exited before Stop");
    auto& actions = context.renderer->ProjectActions();
    const auto saved = CaptureSceneDocument(*context.authoring, *context.renderer);
    Require(actions.saveProject && actions.saveProject(actions.projectFile, saved).empty(),
        "Failed to save the editable Leeds document");
    const auto reopened = ProjectDescriptor::Load(file).ReadScene("level2");
    Require(ReadSceneRenderSettings(reopened) == expectedSettings && reopened.at("entities").size() == entities.size(),
        "Saving and reopening changed the Leeds settings or entity count");
    const auto& restored = reopened.at("entities");
    const auto savedSun = std::find_if(restored.begin(), restored.end(), [](const Json& e) { return e.at("name") == "MainSun"; });
    Require(savedSun != restored.end(), "Saving Level 2 removed the sun");
    EqualDocument(sun->at("light"), savedSun->at("light"), "Saved/MainSun");
    Require(Json::parse(std::ifstream(file)) == catalog, "Saving Level 2 rewrote the project catalog");
    EqualDocument(document, reopened, "Leeds round trip");
    Require(actions.activeScene == "level2" && actions.startupScene == "level1" && actions.openScene &&
        actions.openScene("level1").empty() && back.project && back.editingScene == "level1",
        "Cannot return from Level 2 to the original Bikers level");
    std::cout << "[PASS] Bikers Level 2 keeps MainSun and all render settings through Play and Stop, then returns to Level 1\n";
    application.reset();

    // Exercise the standalone host's direct scene selection against the saved document.
    context = NativeContext{};
    context.perturbChassis = false;
    auto standalone = bikers::CreateOptions(ProjectDescriptor::Load(file), false, "level2");
    standalone.createRuntimeScene = observe(standalone.createRuntimeScene);
    standalone.configureRenderer = [&, configure = standalone.configureRenderer](RenderSystem& renderer) {
        configure(renderer);
        context.renderer = &renderer;
    };
    standalone.initializeAudio = [initialize = standalone.initializeAudio](AudioSystem& audio) {
        initialize(audio);
        audio.SetMasterVolume(0.0f);
    };
    standalone.updateAudio = [&](AudioSystem&, const PlayerState&, const FrameExecution& frame) {
        Require(frame.runSimulationSystems && context.authoring && context.gameplay->player.CanControl() &&
            IsEntityAlive(context.authoring->find_entity("Bike_0")), "Standalone Level 2 did not start with a live rider");
        checkScene(*context.authoring, "Standalone");
        const auto& camera = context.gameplay->camera.State();
        const auto& lens = FindGameCameraEntity(context.authoring->get_world()).get<GameCameraComponent>().settings;
        Require(camera.mode == CameraMode::Follow && camera.nearPlane == lens.nearPlane &&
            camera.farPlane == lens.farPlane && camera.automaticFov == lens.automaticFov &&
            (lens.automaticFov || camera.targetFov == lens.fov), "Standalone camera lost the Leeds lens");
        glfwSetWindowShouldClose(context.renderer->GetGLFWWindow(), GLFW_TRUE);
    };
    Application demo(std::move(standalone));
    demo.Run();
    Require(context.updates > 0, "Standalone Level 2 did not simulate");
    std::cout << "[PASS] Standalone Bikers Level 2 restores the saved world, lighting and lens with a live rider\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string(argv[2]) == "--static-collision") {
            TestStaticCollisionBlocks();
            return 0;
        }
        const bool level2Only = argc == 3 && std::string(argv[2]) == "--bikers-level2";
        Require(argc == 2 || level2Only || (argc == 3 && std::string(argv[2]) == "--multi-scene"),
            "Usage: GenericPlayIntegrationTests.exe <output-directory> [--multi-scene | --bikers-level2 | --static-collision]");
        const auto outputDirectory = fs::absolute(fs::u8path(argv[1]));
        fs::create_directories(outputDirectory);
        if (argc == 2) TestPlayAndDocumentReopen(outputDirectory);
        if (level2Only) {
            TestStaticCollisionBlocks();
            TestBikersLevel2(outputDirectory);
        }
        else TestMultipleProjectScenes(outputDirectory);
        if (argc == 2) TestNativeBikersCompatibility(outputDirectory);
        std::cout << "Generic Play integration checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}

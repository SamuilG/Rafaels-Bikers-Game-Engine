#pragma once
#include <vector>
#include <span>
#include <future>
#include <optional>
#include "MaterialInstance.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <numbers>

// X11 defines macros that conflict with flecs
#ifdef Bool
#undef Bool
#endif
#ifdef None
#undef None
#endif

#include <flecs.h>
#include "../Core/System.h"
#include "model_loader/engine_model.hpp"
#include "../Renderer/RenderUtilities/light.hpp"
#include "../UserState/StateViews.hpp"
#include "../Renderer/RenderUtilities/frustum.hpp"
#include "../Renderer/RenderUtilities/DirectionalShadowCulling.hpp"
#include "SceneRenderSource.hpp"
#include "RenderBatch.hpp"
#include "GameCameraEntity.hpp"
#include "TransformPropagation.hpp"
#include "SceneLighting.hpp"
#include "SceneAssetIdentity.hpp"
#include "ModelAsset.hpp"
#include "HlodSelection.hpp"
#include "RigidSpatialIndex.hpp"
#include "CheckpointSurface.hpp"

// Forward declare EngineModel to avoid including engine_model.hpp here
// 1. Avoid circular dependency
// 2. Speed up compilation
// 3. Hide implementation details
//struct EngineModel;

namespace cfg
{
    constexpr char const* ModelPath = "Assets/Models/TScene.glb";
}

namespace engine {
    class PhysicsSystem; // forward declare PhysicsSystem
    struct StaticMeshInstance;
    class RenderSystem;

    struct CheckpointReplica {
        std::vector<RenderBatch> rigid;
        std::vector<RenderBatch> skinned;
        std::vector<glm::mat4> bones;
        glm::vec3 origin{0.0f};
        float radius = 1.0f;
        std::vector<CheckpointSurfaceParticle> surfaceParticles;
        std::future<std::vector<CheckpointSurfaceParticle>> pendingParticles;
        std::uint32_t waveSeed = 0;
        float bottomOffset = 0.0f; // Distance down from the captured centre to the lowest posed vertex.
        glm::vec3 crown{0.0f}; // Highest rider vertex relative to the frozen centre.
        glm::vec3 groundOffset{0.0f};
        glm::vec3 groundNormal{0.0f}; // No ground pulse when the placement ray misses.
    };

    enum class ModelPhysicsType {
        Static,   
        Dynamic,  
        Compound, 
        CustomC   
    };

    enum class RenderLayer {
        Default = 0,
        Emissive = 1,  
        Transparent = 2
    };

    // ���㼶��װΪ Flecs ���
    struct LayerComponent {
        RenderLayer layer = RenderLayer::Default;
    };
}

// Basic components definition (kept in header as they might be queried by other systems)
struct MeshComponent { uint32_t meshIndex; };
struct MaterialComponent {
    uint32_t materialIndex;
    std::optional<MaterialInstance> instance;
};

struct PhysicsBody {
    uint32_t bodyID;
};

struct CompoundParent {
    uint32_t bodyID;
    glm::mat4 localOffset;
};

// Tag components
struct StaticObject {};
struct DynamicObject {};

// Entity status component to control rendering and physics behavior
struct EntityStatus {
    bool should_render = true;
    bool has_physics = true;
};


// forward declare EngineModel to avoid including engine_model.hpp here
struct EngineMesh;

// generate a UV sphere mesh
struct EngineMesh generate_uv_sphere(float radius, uint32_t rings, uint32_t sectors);

// Forward declare flecs::world so it can be used as a pointer
namespace flecs { class world; }

struct OpacityComponent {
    float currentFade = 1.0f; // 1 closes the camera cutout, 0 opens it fully
    float targetFade = 1.0f;
};

template<> inline MeshComponent* flecs::entity_view::try_get_mut<MeshComponent>() const {
    return engine::MutableSceneComponent<MeshComponent>(*this);
}
template<> inline MaterialComponent* flecs::entity_view::try_get_mut<MaterialComponent>() const {
    return engine::MutableSceneComponent<MaterialComponent>(*this);
}
template<> inline EntityStatus* flecs::entity_view::try_get_mut<EntityStatus>() const {
    return engine::MutableSceneComponent<EntityStatus>(*this);
}
template<> inline engine::LayerComponent* flecs::entity_view::try_get_mut<engine::LayerComponent>() const {
    return engine::MutableSceneComponent<engine::LayerComponent>(*this);
}
template<> inline PhysicsBody* flecs::entity_view::try_get_mut<PhysicsBody>() const {
    return engine::MutableSceneComponent<PhysicsBody>(*this);
}
template<> inline CompoundParent* flecs::entity_view::try_get_mut<CompoundParent>() const {
    return engine::MutableSceneComponent<CompoundParent>(*this);
}
template<> inline OpacityComponent* flecs::entity_view::try_get_mut<OpacityComponent>() const {
    return engine::MutableSceneComponent<OpacityComponent>(*this);
}

// Binds a character entity to follow a bike entity (seat positioning + orientation)
struct RiderBinding {
    uint64_t  bikeEntityId = 0;
    glm::mat4 seatOffset = glm::mat4(1.0f); // character root in bike-local space
};

namespace engine { struct SkeletonInstance; }

struct SkinComponent {
    int skinIndex = -1; // local index into the skeleton resource
    std::vector<glm::mat4> boneMatrices; // independent procedural/manual draws
    std::shared_ptr<engine::SkeletonInstance> instance;
    const std::vector<glm::mat4>& Palette() const;
};


namespace engine {

    class SceneManager final : public System, public SceneRenderSource {

    private:
        SceneStateView* mState = nullptr; // �������ָ��

    public:
        SceneManager(PhysicsSystem* physics_system = nullptr);
        ~SceneManager() override;

        void Init() override;
        void Update(float dt) override;
        void Shutdown() override;

    public:
        // Core Model Loading API (returning flecs::entity handle and supporting RenderLayer)
        flecs::entity LoadModel(engine::RenderSystem* renderSystem, const char* path, ModelPhysicsType physicsType, float mass = 1.0f, const glm::mat4& initialTransform = glm::mat4(1.0f), RenderLayer layer = RenderLayer::Default);
        flecs::entity LoadModelData(engine::RenderSystem* renderSystem, const char* path, EngineModel model,
            ModelPhysicsType physicsType, float mass, const glm::mat4& initialTransform, RenderLayer layer);
        // Scene documents attach physics once, after restoring retained parts and their hierarchy.
        void LoadDocumentModel(RenderSystem* renderer, const char* path, ModelPhysicsType physicsType,
            float mass, const glm::mat4& initialTransform);

        const std::vector<ModelImportSource>& ModelImports() const { return mModelImports; }
        // Used only when restoring a document to retain its persisted import ID.
        void SetModelImportIdentity(std::string previous, const std::string& restored);
        void DestroyEntity(flecs::entity entity);
        void AttachStaticColliders(std::span<const StaticMeshInstance> parts);

        flecs::entity load_static_model(const EngineModel& model, uint32_t baseMeshIdx, uint32_t baseMatIdx, RenderLayer layer);
        flecs::entity load_dynamic_model(const EngineModel& model, float mass, uint32_t baseMeshIdx, uint32_t baseMatIdx, RenderLayer layer);
        flecs::entity load_compound_model(const EngineModel& model, float mass, uint32_t baseMeshIdx, uint32_t baseMatIdx, RenderLayer layer);
        flecs::entity load_C_model(const EngineModel& model, float mass, uint32_t baseMeshIdx, uint32_t baseMatIdx, RenderLayer layer);

        // Each call creates a new player, even when the underlying asset is cached.
        flecs::entity load_animated_model(const EngineModel& model, uint32_t baseMeshIdx,
            uint32_t baseMatIdx, std::shared_ptr<const ModelAsset> asset = {},
            const glm::mat4& placement = glm::mat4(1), RenderLayer layer = RenderLayer::Default);
        void RefreshTransforms() { mTransformSystem.run(0.f); }
        std::size_t SkippedSkinDraws() const { return mSkippedSkinDraws; }

        // Build render batches for skinned entities.
        std::vector<RenderBatch> get_skinned_batches(glm::mat4* boneBuffer, size_t maxBones, size_t& outBoneCount);
        CheckpointReplica CaptureCheckpointReplica(flecs::entity bike, std::uint32_t bodyId,
            const glm::vec3& position, float yaw);
        std::vector<::RenderBatch> BuildSkinnedBatches(glm::mat4* boneBuffer,
            std::size_t maxBones, std::size_t& outBoneCount) override;

        const EngineModel& get_model() const { return mModel; } // expose the cpu model to other systems (like Vulkan) to upload data to gpu

        // Main and portal views select from the same immutable mesh and bounds snapshot.
        std::vector<RenderBatch> get_render_batches(const Frustum* frustum = nullptr, float frustumPadding = 0.0f,
            bool updateFrustumStats = true);
        std::vector<::RenderBatch> BuildRenderBatches(const SceneRenderRequest& request) override;
        void CollectRigidRenderCandidates(std::vector<RenderBatch>& candidates, bool prepareBounds) const;
        // Valid until the next Prepare call or scene teardown. Portal and
        // shadow passes read the same unmodified source snapshot.
        const std::vector<RenderBatch>& PrepareRigidRenderCandidates();
        const RigidBatchChanges& RigidChanges() const { return mRigidSnapshot.changes; }
        size_t RigidRowsInspected() const { return mRigidSnapshot.inspected; }
        uint64_t StaticDrawRevision() const { return mStaticDrawRevision; }
        std::span<const uint8_t> StaticSlots() const { return mRigidSnapshot.staticSlots; }
        std::span<const uint8_t> FadingSlots() const { return mRigidSnapshot.fading; }
        const HlodFrame* SelectHlod(std::span<const RenderBatch> candidates, glm::vec3 eye,
            float focalPixels, float pixelError, std::span<const glm::vec3> portalEyes = {},
            bool preserveEmitters = false) {
            return mHlod.Select(candidates, eye, focalPixels, pixelError, portalEyes,
                IsPrepared(candidates) ? mRigidSnapshot.revision : 0, preserveEmitters);
        }
        std::vector<RenderBatch> SelectRigidRenderBatches(std::span<const RenderBatch> candidates,
            const SceneRenderRequest& request, std::vector<RenderBatch>* shadowCasters = nullptr,
            const HlodFrame* hlod = nullptr);
        void FillRigidRenderBatches(std::span<const RenderBatch> candidates, const SceneRenderRequest& request,
            std::vector<RenderBatch>& visible, std::vector<RenderBatch>* shadowCasters,
            const HlodFrame* hlod, const Frustum* shadowFrustum,
            std::span<const uint8_t> resident = {});

        // Borrow the prepared snapshot and its HLOD replacements for this frame.
        // Each cascade owns its spatial query and rechecks all material flags.
        void GatherDirectionalCasters(const DirectionalCasterVolume& volume, const HlodFrame* hlod,
            std::vector<const RenderBatch*>& out, size_t cascade = 0,
            class DirectionalShadowReceivers* receivers = nullptr, uint32_t* rejected = nullptr,
            SunCasterSelection* selection = nullptr);

        uint32_t get_last_frustum_culling_candidates() const { return mLastFrustumCullingCandidates; }
        uint32_t get_last_frustum_culling_visible() const { return mLastFrustumCullingVisible; }
        uint32_t LastFrustumCandidates() const override { return get_last_frustum_culling_candidates(); }
        uint32_t LastFrustumVisible() const override { return get_last_frustum_culling_visible(); }

        // dynamic entity backed by a runtime mesh + optional physics body
        flecs::entity create_dynamic_entity(const char* name, uint32_t meshIndex, uint32_t matIndex,
            const glm::mat4& transform, uint32_t physicsBodyID = ~0u);

        // 1. Find entity by name (Flecs supports entity naming)
        flecs::entity find_entity(const char* name);

        // 2. Update entity's local transform (position, rotation, scale)
        void set_local_transform(flecs::entity e, const glm::mat4& transform);

        // 3. Utility: Get Flecs world handle for low-level operations
        flecs::world& get_world() { return *m_world; }

        // 4. Utility: Get entity name from physics body ID
        std::string get_entity_name_from_body_id(uint32_t bodyID);

        //==========UI System======================
        // ��ȡ��ǰ������ʵ������������ڵ��Ժ�UI��ʾ��
        int get_entity_count() {
            if (!m_world) return 0;
            return m_world->count<MeshComponent>() + m_world->count<GameCameraComponent>() + m_world->count<LightComponent>();
        }

        // Raycast from origin in direction, return first hit entity ���߼�⣬���ص�һ�������е�ʵ��
        flecs::entity raycast_entity(const glm::vec3& origin, const glm::vec3& direction, float max_distance = 1000.0f);
        PhysicsSystem* get_physics_system() const { return m_physics_system; }

        void SetState(SceneStateView* state) { mState = state; }
        //==========UI System======================

        float speed = 0.0f;
        void print_all_entities();

        // �����ƹ�ϵͳʵ�� (���� parent ����)
        flecs::entity create_light_entity(
            const char* name,
            LightType type,
            glm::vec3 color,
            float intensity,
            const glm::mat4& transform,
            float range = 10.0f,
            glm::vec3 direction = glm::vec3(0.0f, 0.0f, -1.0f),
            float innerCutOff = 12.5f,
            float outerCutOff = 17.5f,
            flecs::entity parent = flecs::entity::null()
        );

        void get_light_data(std::vector<GpuLight>& outLights);
        SceneLightingData GetLightingData(uint64_t requiredSpotId = 0);
        DirectionalLightState GetDirectionalLight() override { return GetLightingData().directional; }
        void CollectLights(std::vector<GpuLight>& outLights) override { get_light_data(outLights); }

    private:
        flecs::world* m_world = nullptr;
        flecs::query<const LocalTransform, const PhysicsBody, const EntityStatus> mSimulatedBodies;
        TransformPropagation mTransformPropagation;
        flecs::system mTransformSystem;
        flecs::query<const WorldTransform, const MeshComponent, const MaterialComponent, const EntityStatus,
            const OpacityComponent*, const LayerComponent*, const CompoundParent*, const PhysicsBody*> mRigidRenderQuery;
        EngineModel mModel;
        // Stable across scene reloads, unique across imports in the same world.
        uint32_t mStaticEntityCounter = 0;
        uint32_t mDynamicEntityCounter = 0;
        uint32_t mCompoundEntityCounter = 0;
        uint32_t mCustomEntityCounter = 0;
        uint32_t mAnimatedEntityCounter = 0;
        size_t mSkippedSkinDraws = 0;
        std::vector<ModelImportSource> mModelImports;
        HlodSelection mHlod;
        uint64_t mStaticDrawRevision = 1;
        struct RigidSnapshot {
            struct Table {
                uint64_t id = 0;
                size_t first = 0, rows = 0, visible = 0;
                bool parentVisible = false;
                // Hidden entities have no batch but can become visible on a raw edit.
                std::vector<uint32_t> slots;
            };
            std::vector<Table> tables;
            size_t inspected = 0;
            RigidBatchChanges changes;
            std::vector<uint8_t> staticSlots, fading;
            std::vector<uint32_t> dynamicSlots;
            bool staticChanged = false;
            std::vector<RenderBatch> batches;
            RigidSpatialIndex index;
            struct ShadowQuery {
                DirectionalCasterVolume volume;
                RigidSpatialIndex::QueryCache cache;
                Frustum receiverSlice;
                RigidSpatialIndex::QueryCache receiverCache;
                uint64_t revision = 0, hlodGeneration = 0, generation = 0;
                const RenderBatch* base = nullptr;
                const RenderBatch* proxies = nullptr;
                std::shared_ptr<DirectionalShadowReceivers> staticReceivers;
                std::vector<const RenderBatch*> covered, pending;
            };
            std::array<ShadowQuery, 3> shadowQueries;
            uint64_t revision = 1;
            bool meshesChanged = true;
        } mRigidSnapshot;
        bool IsPrepared(std::span<const RenderBatch> candidates) const {
            return candidates.data() == mRigidSnapshot.batches.data() &&
                candidates.size() == mRigidSnapshot.batches.size();
        }
        void ExtractRigid(std::vector<RenderBatch>& candidates, bool prepareBounds, RigidSnapshot* cache) const;
        const ModelImportSource* mLoadingImport = nullptr;
        uint32_t mLoadingPart = 0;
        std::shared_ptr<const ModelAsset> mLoadingAsset;
        enum class BodyCreation { Immediate, Deferred };
        flecs::entity InstantiateModelAsset(RenderSystem*, const char*, std::shared_ptr<const ModelAsset>,
            ModelPhysicsType, float, const glm::mat4&, RenderLayer, BodyCreation = BodyCreation::Immediate);
        flecs::entity LoadStaticParts(const EngineModel&, uint32_t, uint32_t, RenderLayer, BodyCreation);
        flecs::entity LoadDynamicParts(const EngineModel&, float, uint32_t, uint32_t, RenderLayer, BodyCreation);
        void RecordModelPart(flecs::entity entity);
        PhysicsSystem* m_physics_system; // Optional dependency

        void cache_model_for_culling(const EngineModel& model, uint32_t baseMeshIdx, uint32_t baseMatIdx);
        RenderBounds RigidBounds(uint32_t meshIndex, const glm::mat4& transform) const;

        uint32_t mLastFrustumCullingCandidates = 0;
        uint32_t mLastFrustumCullingVisible = 0;
    };

} // namespace engine

#include "SceneManager.hpp"
#include "../Renderer/RenderUtilities/DirectionalShadowReceivers.hpp"
#include "SceneFrameUpdate.hpp"
#include "SceneHierarchy.hpp"
#include <flecs.h>
#include <algorithm>
#include <print>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "../Physics/PhysicsSystem.hpp"
#include "../Physics/PhysicsTransform.hpp"
#include "../Animation/AnimationSystem.hpp" // for RiderIKComponent + IKChainConfig
#include "../Renderer/RenderSystem.hpp"
#include "../Renderer/RenderUtilities/light.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtx/matrix_decompose.hpp> 

// =========================================================================
// 全局辅助函数
// =========================================================================
EngineMesh generate_uv_sphere(float radius, uint32_t rings, uint32_t sectors)
{
    EngineMesh mesh;
    const float pi = glm::pi<float>();

    for (uint32_t r = 0; r <= rings; ++r) {
        float const phi = pi * r / rings; // 0 .. pi
        for (uint32_t s = 0; s <= sectors; ++s) {
            float const theta = 2.f * pi * s / sectors; // 0 .. 2pi

            float x = std::sin(phi) * std::cos(theta);
            float y = std::cos(phi);
            float z = std::sin(phi) * std::sin(theta);

            mesh.positions.emplace_back(radius * x, radius * y, radius * z);
            mesh.normals.emplace_back(x, y, z);
            mesh.texcoords.emplace_back(
                static_cast<float>(s) / sectors,
                static_cast<float>(r) / rings);
        }
    }

    for (uint32_t r = 0; r < rings; ++r) {
        for (uint32_t s = 0; s < sectors; ++s) {
            uint32_t a = r * (sectors + 1) + s;
            uint32_t b = (r + 1) * (sectors + 1) + s;
            mesh.indices.push_back(a);     mesh.indices.push_back(b);     mesh.indices.push_back(a + 1);
            mesh.indices.push_back(b);     mesh.indices.push_back(b + 1); mesh.indices.push_back(a + 1);
        }
    }
    mesh.localAabbMin = glm::vec3(-radius);
    mesh.localAabbMax = glm::vec3(radius);

    return mesh;
}

namespace engine {

    namespace {
        glm::mat4 AuthoredWorldTransform(flecs::entity entity) {
            return scene_hierarchy::World(entity);
        }
        std::string Utf8Path(const std::filesystem::path& path) {
            const auto value = path.generic_u8string();
            return {reinterpret_cast<const char*>(value.data()), value.size()};
        }

        flecs::entity CreateModelPart(flecs::world& world, std::string base,
            const char* fallback, uint32_t& counter) {
            // GLB labels are literal names. Flecs paths reserve leading IDs (#),
            // scope separators (::), escape characters and template brackets.
            if (base.empty()) base = fallback;
            if (base.front() == '#') base.insert(base.begin(), '_');
            if (base.find("::") != std::string::npos)
                std::replace(base.begin(), base.end(), ':', '_');
            for (char& ch : base)
                if (ch == '\0' || ch == '\\' || ch == '<' || ch == '>') ch = '_';

            const auto scope = world.get_scope().id();
            std::string name;
            do {
                name = base + "_" + std::to_string(counter++);
            } while (ecs_lookup_child(world.c_ptr(), scope, name.c_str()));

            auto entity = world.entity();
            if (!IsEntityAlive(entity))
                throw std::runtime_error("Could not create model part: " + name);
            entity.set_name(name.c_str());
            return entity;
        }
    }

    SceneManager::SceneManager(PhysicsSystem* physics_system)
        : m_physics_system(physics_system) {
    }

    SceneManager::~SceneManager() {
        Shutdown();
    }

    void SceneManager::Init() 
    {
        mModel = {};
        mModelImports.clear();
        mLoadingImport = nullptr;
        mLoadingAsset.reset();
        mStaticEntityCounter = mDynamicEntityCounter = mCompoundEntityCounter = 0;
        mCustomEntityCounter = mAnimatedEntityCounter = 0;
        mSkippedSkinDraws = 0;
        m_world = new flecs::world();

        mRigidRenderQuery = m_world->query_builder<const WorldTransform, const MeshComponent, const MaterialComponent,
            const EntityStatus, const OpacityComponent*, const LayerComponent*,
            const CompoundParent*, const PhysicsBody*>().without<SkinComponent>().cached().detect_changes().build();

        // Static colliders participate in Jolt queries but never produce a simulated pose.
        mSimulatedBodies = m_world->query_builder<const LocalTransform, const PhysicsBody, const EntityStatus>()
            .without<StaticObject>().cached().build();
        mTransformSystem = mTransformPropagation.Install(*m_world);
        speed = 0.0f;
    }

    void SceneManager::Shutdown() {
        mHlod = {};
        ++mStaticDrawRevision;
        mRigidSnapshot = {};
        mRigidRenderQuery = {};
        mSimulatedBodies = {};
        mTransformPropagation = {};
        mTransformSystem = flecs::system{};
        if (m_world) {
            delete m_world;
            m_world = nullptr;
        }
        mModel = {};
        mModelImports.clear();
        mLoadingImport = nullptr;
    }

    void SceneManager::cache_model_for_culling(const EngineModel& model, uint32_t baseMeshIdx, uint32_t baseMatIdx) {
        mRigidSnapshot.meshesChanged = true;
        mModel.materials.resize(std::max(mModel.materials.size(), std::size_t(baseMatIdx) + model.materials.size()));
        mModel.meshes.resize(std::max(mModel.meshes.size(), std::size_t(baseMeshIdx) + model.meshes.size()));
        for (std::size_t i = 0; i < model.materials.size(); ++i) mModel.materials[baseMatIdx + i] = model.materials[i];
        for (std::size_t i = 0; i < model.meshes.size(); ++i) {
            mModel.meshes[baseMeshIdx + i] = model.meshes[i];
            mModel.meshes[baseMeshIdx + i].materialIndex += baseMatIdx;
        }
    }

    // =========================================================================
    // 模型加载 API
    // =========================================================================

    flecs::entity SceneManager::LoadModel(engine::RenderSystem* renderSystem, const char* path, ModelPhysicsType physicsType, float mass, const glm::mat4& initialTransform, RenderLayer layer)
    {
        return InstantiateModelAsset(renderSystem, path, renderSystem->AcquireModelAsset(path), physicsType, mass, initialTransform, layer);
    }

    flecs::entity SceneManager::LoadModelData(engine::RenderSystem* renderSystem, const char* path,
        EngineModel newModel, ModelPhysicsType physicsType, float mass, const glm::mat4& initialTransform, RenderLayer layer)
    {

        return InstantiateModelAsset(renderSystem, path, renderSystem->AcquireModelAsset(path, &newModel),
            physicsType, mass, initialTransform, layer);
    }

    void SceneManager::LoadDocumentModel(RenderSystem* renderer, const char* path, ModelPhysicsType physicsType,
        float mass, const glm::mat4& initialTransform) {
        if (physicsType != ModelPhysicsType::Static && physicsType != ModelPhysicsType::Dynamic)
            throw std::invalid_argument("Scene documents only support static and dynamic model parts.");
        InstantiateModelAsset(renderer, path, renderer->AcquireModelAsset(path), physicsType, mass,
            initialTransform, RenderLayer::Default, BodyCreation::Deferred);
    }

    flecs::entity SceneManager::InstantiateModelAsset(RenderSystem* renderSystem, const char* path,
        std::shared_ptr<const ModelAsset> asset, ModelPhysicsType physicsType, float mass,
        const glm::mat4& initialTransform, RenderLayer layer, BodyCreation bodies) {
        const bool animated = (physicsType == ModelPhysicsType::Static || physicsType == ModelPhysicsType::Dynamic)
            && asset->skeleton && std::any_of(asset->model.scenes.begin(), asset->model.scenes.end(),
                [](const EngineInstance& part) { return part.skinIndex >= 0; });
        if (!animated && physicsType == ModelPhysicsType::Static && layer == RenderLayer::Default)
            renderSystem->EnsureHlod(asset);
        EngineModel newModel;
        if (!animated) {
            newModel = asset->model;
            for (auto& instance : newModel.scenes) instance.transform = initialTransform * instance.transform;
        }
        const auto baseMeshIdx = asset->firstMesh;
        const auto baseMaterialIdx = asset->firstMaterial;
        mLoadingAsset = std::move(asset);
        mModelImports.push_back({ NewSceneIdentity(),
            Utf8Path(std::filesystem::absolute(std::filesystem::u8path(path)).lexically_normal()),
            static_cast<int>(physicsType), mass, initialTransform });
        mLoadingImport = &mModelImports.back();
        mLoadingPart = 0;
        flecs::entity result = flecs::entity::null();
        try {
            if (animated) {
                result = load_animated_model(mLoadingAsset->model, baseMeshIdx, baseMaterialIdx,
                    mLoadingAsset, initialTransform, layer);
            } else switch (physicsType) {
            case ModelPhysicsType::Compound:
                result = load_compound_model(newModel, mass, baseMeshIdx, baseMaterialIdx, layer); break;
            case ModelPhysicsType::CustomC:
                result = load_C_model(newModel, mass, baseMeshIdx, baseMaterialIdx, layer); break;
            case ModelPhysicsType::Static:
                result = LoadStaticParts(newModel, baseMeshIdx, baseMaterialIdx, layer, bodies); break;
            case ModelPhysicsType::Dynamic:
                result = LoadDynamicParts(newModel, mass, baseMeshIdx, baseMaterialIdx, layer, bodies); break;
            }
        }
        catch (...) {
            mLoadingImport = nullptr;
            mLoadingAsset.reset();
            throw;
        }
        mLoadingImport = nullptr;
        mLoadingAsset.reset();
        return result;
    }

    void SceneManager::RecordModelPart(flecs::entity entity) {
        if (mLoadingAsset) entity.set<ModelAssetReference>({mLoadingAsset});
        if (!mLoadingImport) return; // Native procedural import paths are not scene assets.
        entity.set<SceneEntityIdentity>({ NewSceneIdentity() });
        entity.set<ModelPartSource>({ mLoadingImport->id, mLoadingPart++,
            entity.get<MeshComponent>().meshIndex, entity.get<MaterialComponent>().materialIndex });
    }

    void SceneManager::SetModelImportIdentity(std::string previous, const std::string& restored) {
        for (auto& source : mModelImports) if (source.id == previous) source.id = restored;
        m_world->each([&](flecs::entity entity, ModelPartSource& source) {
            if (source.instance == previous) { source.instance = restored; entity.modified<ModelPartSource>(); }
        });
    }

    void SceneManager::DestroyEntity(flecs::entity entity) {
        if (!m_world || !entity.is_valid() || !entity.is_alive()) return;
        // Batch hierarchy deletion: scan remaining leases/imports once, rather
        // than once per primitive of a large imported model.
        std::unordered_map<const ModelAsset*, std::shared_ptr<const ModelAsset>> removedAssets;
        std::unordered_map<SkeletonInstance*, std::optional<RiderIKComponent>> orphaned;
        std::unordered_map<uint32_t, std::vector<StaticMeshEdit>> removals;
        const std::function<void(flecs::entity)> destroy = [&](flecs::entity current) {
            if (!current.is_valid() || !current.is_alive()) return;
            std::vector<flecs::entity> children;
            current.children([&](flecs::entity child) { children.push_back(child); });
            for (auto child : children) destroy(child);
            if (m_physics_system && current.has<PhysicsBody>() &&
                m_physics_system->is_static_block(current.get<PhysicsBody>().bodyID)) {
                removals[current.get<PhysicsBody>().bodyID].push_back({current.id(), std::nullopt});
            } else if (m_physics_system && m_physics_system->get_system() && current.has<PhysicsBody>()) {
                auto& bodies = m_physics_system->get_body_interface();
                const JPH::BodyID id(current.get<PhysicsBody>().bodyID);
                JPH::BodyLockRead lock(m_physics_system->get_system()->GetBodyLockInterface(), id);
                const bool exists = lock.Succeeded();
                lock.ReleaseLock();
                if (exists) {
                    if (bodies.IsAdded(id)) bodies.RemoveBody(id);
                    bodies.DestroyBody(id);
                }
                current.remove<PhysicsBody>();
            }
            if (current.has<ModelAssetReference>()) {
                const auto& asset = current.get<ModelAssetReference>().asset;
                if (asset) removedAssets.try_emplace(asset.get(), asset);
            }
            if (current.has<AnimatorComponent>()) {
                auto& rider = orphaned[current.get<AnimatorComponent>().instance.get()];
                if (current.has<RiderIKComponent>()) rider = current.get<RiderIKComponent>();
            }
            current.destruct();
        };
        destroy(entity);
        for (const auto& [body, edits] : removals) m_physics_system->edit_static_block(body, edits);
        if (!orphaned.empty()) {
            std::unordered_map<SkeletonInstance*, flecs::entity> survivors;
            m_world->each([&](flecs::entity part, const SkinComponent& skin) {
                if (!skin.instance || !orphaned.contains(skin.instance.get())) return;
                auto [it, inserted] = survivors.emplace(skin.instance.get(), part);
                if (!inserted && part.id() < it->second.id()) it->second = part;
            });
            for (const auto& [instance, part] : survivors) {
                part.set<AnimatorComponent>({part.get<SkinComponent>().instance});
                if (const auto& rider = orphaned.at(instance)) part.set<RiderIKComponent>(*rider);
            }
        }
        std::unordered_set<const ModelAsset*> referenced;
        m_world->each([&](const ModelAssetReference& reference) { referenced.insert(reference.asset.get()); });
        for (const auto& [pointer, asset] : removedAssets) if (!referenced.contains(pointer)) {
            for (std::size_t i = 0; i < asset->model.meshes.size(); ++i)
                mModel.meshes.at(asset->firstMesh + i) = EngineMesh{};
        }
        std::unordered_set<std::string> imports;
        m_world->each([&](const ModelPartSource& source) { imports.insert(source.instance); });
        std::erase_if(mModelImports, [&](const auto& source) { return !imports.contains(source.id); });
        mHlod.Prune([&](uint64_t id) { return m_world->is_alive(id); });
    }

    flecs::entity SceneManager::load_static_model(const EngineModel& model, uint32_t baseMeshIdx, uint32_t baseMatIdx, RenderLayer layer) {
        return LoadStaticParts(model, baseMeshIdx, baseMatIdx, layer, BodyCreation::Immediate);
    }

    void SceneManager::AttachStaticColliders(std::span<const StaticMeshInstance> parts) {
        if (!m_physics_system || parts.empty()) return;
        if (parts.size() >= PhysicsSystem::staticBlockThreshold) {
            const auto bodies = m_physics_system->create_static_mesh_blocks(parts);
            for (size_t i = 0; i < parts.size(); ++i)
                m_world->entity(parts[i].entity).set<PhysicsBody>({bodies[i].GetIndexAndSequenceNumber()});
            return;
        }
        for (const auto& part : parts) {
            auto entity = m_world->entity(part.entity);
            const auto id = m_physics_system->create_static_mesh_body(*part.mesh, part.world);
            if (id.IsInvalid()) throw std::runtime_error("Could not reconstruct static physics for " + std::string(entity.path().c_str()));
            entity.set<PhysicsBody>({id.GetIndexAndSequenceNumber()});
        }
    }

    flecs::entity SceneManager::LoadStaticParts(const EngineModel& model, uint32_t baseMeshIdx, uint32_t baseMatIdx,
        RenderLayer layer, BodyCreation bodies) {
        std::print("Loading static model with {} instances\n", model.scenes.size());
        cache_model_for_culling(model, baseMeshIdx, baseMatIdx);
        flecs::entity firstEntity = flecs::entity::null();
        const bool track = layer == RenderLayer::Default && mLoadingAsset && !mLoadingAsset->hlod.roots.empty();
        std::vector<uint64_t> parts;
        if (track) parts.reserve(model.scenes.size());
        const bool group = bodies == BodyCreation::Immediate && m_physics_system &&
                           model.scenes.size() >= PhysicsSystem::staticBlockThreshold;
        std::vector<StaticMeshInstance> colliders;
        if (group) colliders.reserve(model.scenes.size());

        for (const auto& instance : model.scenes) {
            auto e = CreateModelPart(*m_world, instance.name, "StaticObject", mStaticEntityCounter)
                .add<StaticObject>()
                .set<EntityStatus>({ true, true })
                .set<LayerComponent>({ layer })
                .set<LocalTransform>({ instance.transform })
                .set<WorldTransform>({ instance.transform })
                .set<MeshComponent>({ instance.meshIndex + baseMeshIdx });

            uint32_t matIdx = model.meshes[instance.meshIndex].materialIndex + baseMatIdx;
            e.set<MaterialComponent>({ matIdx });

            RecordModelPart(e);
            if (track) parts.push_back(e.id());

            if (group) {
                colliders.push_back({e.id(), &model.meshes[instance.meshIndex], instance.transform});
            } else if (bodies == BodyCreation::Immediate && m_physics_system) {
                JPH::BodyID bodyID = m_physics_system->create_static_mesh_body(model.meshes[instance.meshIndex], instance.transform);
                if (!bodyID.IsInvalid()) {
                    e.set<PhysicsBody>({ bodyID.GetIndexAndSequenceNumber() });
                }
            }

            if (!firstEntity.is_valid()) {
                firstEntity = e;
            }
        }
        if (group) AttachStaticColliders(colliders);
        if (track) mHlod.Add(mLoadingAsset, mLoadingImport->transform, std::move(parts));
        // Rebalance once after inserting the static meshes, before editor raycasts.
        if (bodies == BodyCreation::Immediate && m_physics_system && model.scenes.size() > 1)
            m_physics_system->optimize_broad_phase();
        return firstEntity;
    }

    flecs::entity SceneManager::load_dynamic_model(const EngineModel& model, float mass, uint32_t baseMeshIdx, uint32_t baseMatIdx, RenderLayer layer) {
        return LoadDynamicParts(model, mass, baseMeshIdx, baseMatIdx, layer, BodyCreation::Immediate);
    }

    flecs::entity SceneManager::LoadDynamicParts(const EngineModel& model, float mass, uint32_t baseMeshIdx, uint32_t baseMatIdx,
        RenderLayer layer, BodyCreation bodies) {
        cache_model_for_culling(model, baseMeshIdx, baseMatIdx);
        flecs::entity firstEntity = flecs::entity::null();

        for (const auto& instance : model.scenes) {
            auto e = CreateModelPart(*m_world, instance.name, "DynamicObject", mDynamicEntityCounter)
                .add<DynamicObject>()
                // 【核心修改 1】：如果 mass 是负数，说明我们不需要物理，关闭物理标记
                .set<EntityStatus>({ true, mass >= 0.0f })
                .set<LayerComponent>({ layer })
                .set<LocalTransform>({ instance.transform })
                .set<WorldTransform>({ instance.transform })
                .set<MeshComponent>({ instance.meshIndex + baseMeshIdx });

            uint32_t matIdx = model.meshes[instance.meshIndex].materialIndex + baseMatIdx;
            e.set<MaterialComponent>({ matIdx });

            RecordModelPart(e);

            // 【核心修改 2】：只有 mass >= 0 时，才生成物理刚体！
            if (bodies == BodyCreation::Immediate && m_physics_system && mass >= 0.0f) {
                JPH::BodyID bodyID = m_physics_system->create_dynamic_convex_body(model.meshes[instance.meshIndex], instance.transform, mass);
                if (!bodyID.IsInvalid()) {
                    e.set<PhysicsBody>({ bodyID.GetIndexAndSequenceNumber() });
                }
            }

            if (!firstEntity.is_valid()) {
                firstEntity = e;
            }
        }
        return firstEntity;
    }

    flecs::entity SceneManager::load_compound_model(const EngineModel& model, float mass, uint32_t baseMeshIdx, uint32_t baseMatIdx, RenderLayer layer) {
        std::print("Loading compound model with {} instances\n", model.scenes.size());
        cache_model_for_culling(model, baseMeshIdx, baseMatIdx);

        flecs::entity firstEntity = flecs::entity::null();
        JPH::BodyID compoundBodyID;
        glm::mat4 bodyWorldTransform = model.scenes.empty() ? glm::mat4(1.0f) : model.scenes[0].transform;

        if (m_physics_system && !model.scenes.empty()) {
            std::vector<EngineMesh> meshes;
            std::vector<glm::mat4> meshTransforms;
            for (const auto& instance : model.scenes) {
                meshes.push_back(model.meshes[instance.meshIndex]);
                meshTransforms.push_back(instance.transform);
            }
            compoundBodyID = m_physics_system->create_dynamic_compound_body(
                meshes, meshTransforms, bodyWorldTransform, mass);
        }

        glm::mat4 invBody = glm::inverse(bodyWorldTransform);

        for (const auto& instance : model.scenes) {
            glm::mat4 localOffset = invBody * instance.transform;

            auto e = CreateModelPart(*m_world, instance.name, "CompoundPart", mCompoundEntityCounter)
                .add<DynamicObject>()
                .set<EntityStatus>({ true, false })
                .set<LayerComponent>({ layer })
                .set<LocalTransform>({ instance.transform })
                .set<WorldTransform>({ instance.transform })
                .set<MeshComponent>({ instance.meshIndex + baseMeshIdx })
                .set<CompoundParent>({ compoundBodyID.GetIndexAndSequenceNumber(), localOffset });

            uint32_t matIdx = model.meshes[instance.meshIndex].materialIndex + baseMatIdx;
            e.set<MaterialComponent>({ matIdx });

            RecordModelPart(e);

            if (!firstEntity.is_valid()) {
                firstEntity = e;
            }
        }
        return firstEntity;
    }

    flecs::entity SceneManager::load_C_model(const EngineModel& model, float mass, uint32_t baseMeshIdx, uint32_t baseMatIdx, RenderLayer layer) {
        std::print("Loading C model with {} instances\n", model.scenes.size());
        flecs::entity firstEntity = flecs::entity::null();
        cache_model_for_culling(model, baseMeshIdx, baseMatIdx);

        glm::mat4 bodyWorldTransform = glm::mat4(1.0f);

        if (!model.scenes.empty()) {
            glm::vec3 scale, translation, skew;
            glm::quat rotation;
            glm::vec4 perspective;

            glm::decompose(model.scenes[0].transform, scale, rotation, translation, skew, perspective);
            rotation = glm::normalize(rotation);

            bodyWorldTransform = glm::translate(glm::mat4(1.0f), translation) * glm::mat4_cast(rotation);
        }

        JPH::BodyID compoundBodyID;
        if (m_physics_system && !model.scenes.empty()) {
            std::vector<EngineMesh> meshes;
            std::vector<glm::mat4> meshTransforms;
            for (const auto& instance : model.scenes) {
                meshes.push_back(model.meshes[instance.meshIndex]);
                meshTransforms.push_back(instance.transform);
            }
            compoundBodyID = m_physics_system->create_dynamic_compound_body(
                meshes, meshTransforms, bodyWorldTransform, mass);
        }

        glm::mat4 invBody = glm::inverse(bodyWorldTransform);

        for (const auto& instance : model.scenes) {
            glm::mat4 localOffset = invBody * instance.transform;

            auto e = CreateModelPart(*m_world, instance.name, "CPart", mCustomEntityCounter)
                .add<DynamicObject>()
                .set<EntityStatus>({ true, true })
                .set<LayerComponent>({ layer })
                .set<LocalTransform>({ instance.transform })
                .set<WorldTransform>({ instance.transform })
                .set<MeshComponent>({ instance.meshIndex + baseMeshIdx })
                .set<CompoundParent>({ compoundBodyID.GetIndexAndSequenceNumber(), localOffset });

            uint32_t matIdx = model.meshes[instance.meshIndex].materialIndex + baseMatIdx;
            e.set<MaterialComponent>({ matIdx });

            RecordModelPart(e);

            if (!firstEntity.is_valid()) {
                firstEntity = e;
            }
        }
        return firstEntity;
    }


    // =========================================================================
    // 实体与系统工具 API
    // =========================================================================

    flecs::entity SceneManager::find_entity(const char* name) {
        return m_world->lookup(name);
    }

    void SceneManager::set_local_transform(flecs::entity e, const glm::mat4& transform) {
        if (e.is_valid()) {
            e.set<LocalTransform>({ transform });
        }
    }

    std::string SceneManager::get_entity_name_from_body_id(uint32_t bodyID) {
        std::string result = "Unknown Entity";
        m_world->query<const PhysicsBody>()
            .each([&](flecs::entity e, const PhysicsBody& pb) {
            if (pb.bodyID == bodyID) {
                result = e.name() ? e.name() : "unnamed";
            }
                });
        return result;
    }

    flecs::entity SceneManager::create_dynamic_entity(
        const char* name, uint32_t meshIndex, uint32_t matIndex,
        const glm::mat4& transform, uint32_t physicsBodyID)
    {
        auto e = m_world->entity(name)
            .add<DynamicObject>()
            .set<EntityStatus>({ true, true })
            .set<LocalTransform>({ transform })
            .set<WorldTransform>({ transform })
            .set<MeshComponent>({ meshIndex })
            .set<MaterialComponent>({ matIndex });

        if (physicsBodyID != ~0u) {
            e.set<PhysicsBody>({ physicsBodyID });
        }

        return e;
    }

    flecs::entity SceneManager::raycast_entity(const glm::vec3& origin, const glm::vec3& direction, float max_distance)
    {
        if (!m_physics_system) return flecs::entity::null();

        uint64_t owner = 0;
        uint32_t hitBodyID = m_physics_system->cast_ray(origin, direction, max_distance, &owner);
        if (owner) return m_world->is_alive(owner) ? m_world->entity(owner) : flecs::entity::null();

        if (hitBodyID == JPH::BodyID::cInvalidBodyID) {
            return flecs::entity::null();
        }
        m_physics_system->get_body_interface().ActivateBody(JPH::BodyID(hitBodyID));

        flecs::entity hitEntity = flecs::entity::null();
        m_world->query<const PhysicsBody>().each([&](flecs::entity e, const PhysicsBody& pb) {
            if (pb.bodyID == hitBodyID) {
                hitEntity = e;
            }
            });

        return hitEntity;
    }

    flecs::entity SceneManager::load_animated_model(const EngineModel& model,
        uint32_t baseMeshIdx, uint32_t baseMatIdx, std::shared_ptr<const ModelAsset> asset,
        const glm::mat4& placement, RenderLayer layer)
    {
        auto skeleton = asset && asset->skeleton ? asset->skeleton : std::make_shared<SkeletonAsset>(model);
        auto player = std::make_shared<SkeletonInstance>(skeleton);
        cache_model_for_culling(model, baseMeshIdx, baseMatIdx);
        flecs::entity owner = flecs::entity::null();
        for (const auto& part : model.scenes) {
            // Skin matrices already include the complete glTF hierarchy. An
            // extra mesh-node transform would apply that transform twice.
            const auto transform = part.skinIndex >= 0 ? placement : placement * part.transform;
            auto e = CreateModelPart(*m_world, part.name, "AnimatedObject", mAnimatedEntityCounter)
                .add<DynamicObject>()
                .set<EntityStatus>({true, false})
                .set<LayerComponent>({layer})
                .set<LocalTransform>({transform})
                .set<WorldTransform>({transform})
                .set<MeshComponent>({baseMeshIdx + part.meshIndex})
                .set<MaterialComponent>({baseMatIdx + model.meshes.at(part.meshIndex).materialIndex});
            RecordModelPart(e);
            if (asset && !mLoadingAsset) e.set<ModelAssetReference>({asset});
            if (part.skinIndex < 0) continue;
            e.set<SkinComponent>({part.skinIndex, {}, player});
            if (!owner.is_valid()) {
                owner = e;
                owner.set<AnimatorComponent>({player});
            }
        }
        return owner;
    }

    std::vector<RenderBatch> SceneManager::get_skinned_batches(
        glm::mat4* boneBuffer, size_t maxBones, size_t& outBoneCount)
    {
        std::vector<RenderBatch> batches;
        size_t boneOffset = 0;
        if (boneBuffer) mSkippedSkinDraws = 0;
        std::unordered_map<const std::vector<glm::mat4>*, uint32_t> offsets;

        m_world->query<WorldTransform, MeshComponent, MaterialComponent, SkinComponent, const OpacityComponent*>()
            .each([&](flecs::entity e,
                WorldTransform& wt,
                MeshComponent& mc,
                MaterialComponent& matc,
                SkinComponent& sc,
                const OpacityComponent* op)
                {
                    if (!scene_hierarchy::Visible(e))
                        return;
                    const auto& palette = sc.Palette();
                    if (palette.empty()) return;
                    auto found = offsets.find(&palette);
                    if (found == offsets.end()) {
                        // Never submit a batch for a palette that did not fit.
                        // A later, smaller palette may still fit the remaining space.
                        if (boneBuffer && palette.size() > maxBones - boneOffset) {
                            ++mSkippedSkinDraws;
                            return;
                        }
                        found = offsets.emplace(&palette, static_cast<uint32_t>(boneOffset)).first;
                        if (boneBuffer)
                            std::memcpy(boneBuffer + boneOffset, palette.data(), palette.size() * sizeof(glm::mat4));
                        boneOffset += palette.size();
                    }

                    RenderBatch batch{};
                    batch.meshIndex = mc.meshIndex;
                    batch.materialIndex = matc.materialIndex;
                    batch.materialInstance = matc.instance;
                    batch.transform = wt.matrix;
                    batch.ditherFade = op ? op->currentFade : 1.0f;
                    batch.entityId = e.id();
                    batch.isSkinned = true;
                    batch.boneBaseIndex = found->second;
                    batch.boneCount = static_cast<uint32_t>(palette.size());
                    if (e.has<RiderBinding>()) {
                        batch.attachedEntityId = e.get<RiderBinding>().bikeEntityId;
                    }
                    batches.push_back(batch);
                });

        outBoneCount = boneOffset;
        return batches;
    }

    std::vector<::RenderBatch> SceneManager::BuildSkinnedBatches(
        glm::mat4* boneBuffer, std::size_t maxBones, std::size_t& outBoneCount) {
        return get_skinned_batches(boneBuffer, maxBones, outBoneCount);
    }

    CheckpointReplica SceneManager::CaptureCheckpointReplica(flecs::entity bike, std::uint32_t bodyId,
        const glm::vec3& position, float yaw) {
        CheckpointReplica replica;
        if (!IsEntityAlive(bike) || !bike.has<WorldTransform>() || bodyId == UINT32_MAX) return replica;
        replica.origin = position;
        auto bodyWorld = bike.get<WorldTransform>().matrix;
        if (bike.has<CompoundParent>())
            bodyWorld *= glm::inverse(bike.get<CompoundParent>().localOffset);
        const auto sourcePosition = glm::vec3(bodyWorld[3]);
        const auto forward = glm::vec2(-bodyWorld[2].x, -bodyWorld[2].z);
        const float sourceYaw = glm::dot(forward, forward) > 0.0001f ? std::atan2(-forward.x, -forward.y) : 0.0f;
        const glm::mat4 placement = glm::translate(glm::mat4(1.0f), position) *
            glm::rotate(glm::mat4(1.0f), yaw - sourceYaw, glm::vec3(0.0f, 1.0f, 0.0f)) *
            glm::translate(glm::mat4(1.0f), -sourcePosition);

        const auto freeze = [&](RenderBatch batch) {
            batch.transform = placement * batch.transform;
            batch.ditherFade = 1.0f;
            batch.entityId = 0;
            batch.compoundBodyID = UINT32_MAX;
            batch.attachedEntityId = 0;
            batch.castShadow = false;
            batch.mainViewOnly = true;
            return batch;
        };
        glm::vec3 boundsMin(std::numeric_limits<float>::max());
        glm::vec3 boundsMax(-std::numeric_limits<float>::max());
        const auto includeBounds = [&](const glm::vec3& min, const glm::vec3& max) {
            boundsMin = glm::min(boundsMin, min);
            boundsMax = glm::max(boundsMax, max);
        };
        const auto includeMeshBounds = [&](const EngineMesh& mesh, const glm::mat4& transform) {
            glm::vec3 min, max;
            TransformAabb(mesh.localAabbMin, mesh.localAabbMax, transform, min, max);
            includeBounds(min, max);
        };
        std::vector<CheckpointSurfaceTriangle> surface;
        const auto addMeshTriangles = [&](const EngineMesh& mesh, uint32_t materialIndex, const auto& positionAt) {
            const auto uvAt = [&](uint32_t index) {
                return index < mesh.texcoords.size() ? mesh.texcoords[index] : glm::vec2(0.0f);
            };
            for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
                const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
                if (a >= mesh.positions.size() || b >= mesh.positions.size() || c >= mesh.positions.size()) continue;
                surface.push_back({positionAt(a), positionAt(b), positionAt(c), uvAt(a), uvAt(b), uvAt(c), materialIndex});
            }
        };
        std::vector<RenderBatch> sources;
        sources.reserve(mLastFrustumCullingCandidates);
        CollectRigidRenderCandidates(sources, false);
        for (const auto& batch : sources) {
            if (batch.compoundBodyID != bodyId && !scene_hierarchy::IsDescendant(m_world->entity(batch.entityId), bike))
                continue;
            const auto frozen = freeze(batch);
            if (frozen.meshIndex < mModel.meshes.size()) {
                const auto& mesh = mModel.meshes[frozen.meshIndex];
                includeMeshBounds(mesh, frozen.transform);
                addMeshTriangles(mesh, frozen.materialIndex, [&](uint32_t vertex) {
                    return glm::vec3(frozen.transform * glm::vec4(mesh.positions[vertex], 1.0f));
                });
            }
            replica.rigid.push_back(frozen);
        }
        glm::vec3 riderTop(0.0f, -std::numeric_limits<float>::max(), 0.0f);
        size_t unusedBoneCount = 0;
        std::unordered_map<uint32_t, uint32_t> frozenOffsets;
        for (const auto& batch : get_skinned_batches(nullptr, 0, unusedBoneCount)) {
            if (batch.attachedEntityId != bike.id()) continue;
            const auto& bones = m_world->entity(batch.entityId).get<SkinComponent>().Palette();
            auto frozen = freeze(batch);
            const auto [offset, first] = frozenOffsets.emplace(batch.boneBaseIndex, static_cast<uint32_t>(replica.bones.size()));
            frozen.boneBaseIndex = offset->second;
            if (first) replica.bones.insert(replica.bones.end(), bones.begin(), bones.end());
            replica.skinned.push_back(frozen);
            if (frozen.meshIndex >= mModel.meshes.size()) continue;
            const auto& mesh = mModel.meshes[frozen.meshIndex];
            if (mesh.positions.size() != mesh.jointIndices.size() || mesh.positions.size() != mesh.jointWeights.size()) {
                includeMeshBounds(mesh, frozen.transform);
                continue;
            }
            // Compute the frozen rider's bounds in the same posed space that the shaders use.
            std::vector<glm::vec3> posedPositions;
            posedPositions.reserve(mesh.positions.size());
            for (size_t vertex = 0; vertex < mesh.positions.size(); ++vertex) {
                const glm::vec4 local(mesh.positions[vertex], 1.0f);
                const auto& joints = mesh.jointIndices[vertex];
                const auto& weights = mesh.jointWeights[vertex];
                glm::vec4 posed(0.0f);
                for (int i = 0; i < 4; ++i)
                    if (joints[i] < bones.size()) posed += (bones[joints[i]] * local) * weights[i];
                // Quantized skin weights may sum to less than one. Project to a
                // point before using the pose for world-space distances.
                const auto world = glm::vec3(frozen.transform * (posed.w > 1e-6f ? posed / posed.w : local));
                includeBounds(world, world);
                if (world.y > riderTop.y) riderTop = world;
                posedPositions.push_back(world);
            }
            addMeshTriangles(mesh, frozen.materialIndex, [&](uint32_t vertex) { return posedPositions[vertex]; });
        }
        if (glm::all(glm::lessThanEqual(boundsMin, boundsMax))) {
            replica.origin = (boundsMin + boundsMax) * 0.5f;
            replica.radius = std::max(glm::length(boundsMax - boundsMin) * 0.5f, 0.5f);
            // A rotated wheel's transformed bounding box can extend below the road.
            float lowest = replica.origin.y;
            for (const auto& face : surface)
                lowest = std::min({lowest, face.a.y, face.b.y, face.c.y});
            replica.bottomOffset = replica.origin.y - (surface.empty() ? boundsMin.y : lowest);
            replica.crown = riderTop.y >= boundsMin.y ? riderTop - replica.origin
                : glm::vec3(0.0f, boundsMax.y - replica.origin.y, 0.0f);
            // Geometry and pose are frozen now. Only the particle projection
            // needs the distance field, and it can use this owned snapshot
            // while the first frame of the checkpoint wave is displayed.
            if (!surface.empty())
                replica.pendingParticles = std::async(std::launch::async, BuildCheckpointSurfaceParticles,
                    std::move(surface), replica.origin, replica.radius, 0u);
        }
        return replica;
    }

    // =========================================================================
    // 灯光与渲染数据提取
    // =========================================================================
    flecs::entity SceneManager::create_light_entity(
        const char* name, LightType type, glm::vec3 color, float intensity,
        const glm::mat4& transform, float range, glm::vec3 direction,
        float innerCutOff, float outerCutOff, flecs::entity parent)
    {
        // 【修改】：使用结构体明确赋值，防止成员增加导致初始化错位
        LightComponent lc{};
        lc.color = color;
        lc.intensity = intensity;
        lc.type = type;
        lc.range = range;
        lc.specularMultiplier = 1.0f; // 默认所有灯光都产生正常高光
        lc.direction = direction;
        lc.innerCutOff = innerCutOff;
        lc.outerCutOff = outerCutOff;

        glm::mat4 authoredTransform = transform;
        if (type == LightType::Directional && std::abs(transform[3][3]) < 0.0001f) {
            // Migrate native callers that formerly stored a toward-light vector
            // in the translation column of a non-affine transform.
            lc.direction = -NormalizeLightDirection(glm::vec3(transform[3]));
            authoredTransform[3] = glm::vec4(0, 0, 0, 1);
        }
        lc.direction = NormalizeLightDirection(lc.direction);
        lc.primaryDirectional = type == LightType::Directional && std::string(name) == "MainSun";
        if (type != LightType::Directional) lc.range = std::max(range, 0.001f);

        auto e = m_world->entity(name)
            .set<EntityStatus>({ true, false })
            .set<LocalTransform>({ authoredTransform })
            .set<WorldTransform>({ authoredTransform })
            .set<LightComponent>(lc); // 传入打包好的组件

        if (parent.is_valid()) {
            e.child_of(parent);
        }

        return e;
    }
    void SceneManager::get_light_data(std::vector<GpuLight>& outLights) {
        outLights = GetLightingData().lights;
    }
    SceneLightingData SceneManager::GetLightingData(uint64_t requiredSpotId) {
        std::vector<SceneLightCandidate> candidates;
        m_world->query<const WorldTransform, const LightComponent, const EntityStatus>()
            .each([&](flecs::entity entity, const WorldTransform& wt, const LightComponent& light, const EntityStatus& status) {
                candidates.push_back({entity.id(), entity.name().c_str() ? entity.name().c_str() : "", wt.matrix, light, scene_hierarchy::Visible(entity)});
                if (entity.has<LocalShadowExclusion>())
                    candidates.back().exclusion = entity.get<LocalShadowExclusion>();
            });
        return BuildSceneLighting(std::move(candidates), requiredSpotId);
    }

    RenderBounds SceneManager::RigidBounds(uint32_t meshIndex, const glm::mat4& transform) const {
        if (meshIndex >= mModel.meshes.size()) return {};
        const auto& mesh = mModel.meshes[meshIndex];
        return MakeRenderBounds(mesh.localAabbMin, mesh.localAabbMax, transform);
    }

    void SceneManager::CollectRigidRenderCandidates(std::vector<RenderBatch>& candidates,
        bool prepareBounds) const {
        candidates.clear();
        ExtractRigid(candidates, prepareBounds, nullptr);
    }

    const std::vector<RenderBatch>& SceneManager::PrepareRigidRenderCandidates() {
        auto& changes = mRigidSnapshot.changes;
        ++changes.sequence;
        changes.layoutChanged = mRigidSnapshot.meshesChanged;
        changes.materialsChanged = false;
        changes.moved.clear();
        mRigidSnapshot.inspected = 0;
        mRigidSnapshot.dynamicSlots.clear();
        ExtractRigid(mRigidSnapshot.batches, true, &mRigidSnapshot);
        if (mRigidSnapshot.staticChanged) ++mStaticDrawRevision;
        return mRigidSnapshot.batches;
    }

    void SceneManager::ExtractRigid(std::vector<RenderBatch>& candidates, bool prepareBounds, RigidSnapshot* cache) const {
        size_t count = 0;
        size_t reassigned = 0;
        bool hlodChanged = false, staticChanged = false;
        auto& exposed = m_world->get_mut<SceneMutableAccess>().rigid;
        if (cache) exposed.Resolve(m_world->c_ptr());
        const auto update = [&](size_t slot, flecs::entity_t id, bool staticTable, const WorldTransform& transform,
            const MeshComponent& mesh, const MaterialComponent& material, float fade, bool casts, uint32_t bodyId) {
            if (slot == candidates.size()) candidates.emplace_back();
            if (cache && !staticTable) cache->dynamicSlots.push_back(static_cast<uint32_t>(slot));
            auto& batch = candidates[slot];
            const bool moved = !cache || cache->meshesChanged || batch.entityId != id ||
                batch.meshIndex != mesh.meshIndex || batch.transform != transform.matrix;
            const bool retagged = cache && (slot >= cache->staticSlots.size() || cache->staticSlots[slot] != staticTable);
            const bool materialChanged = batch.materialIndex != material.materialIndex || batch.materialInstance != material.instance;
            if (!moved && !materialChanged && !retagged && batch.ditherFade == fade &&
                batch.castShadow == casts && batch.compoundBodyID == bodyId) return;
            if (cache) {
                if (slot == cache->staticSlots.size()) {
                    cache->staticSlots.emplace_back();
                    cache->fading.emplace_back();
                }
                cache->staticSlots[slot] = staticTable;
                cache->fading[slot] = fade != 1.f;
                // Reuse the comparisons above for all rigid instances, including
                // animated props that don't invalidate the static draw cache.
                auto& changes = cache->changes;
                changes.layoutChanged |= batch.entityId != id || batch.meshIndex != mesh.meshIndex ||
                    batch.materialIndex != material.materialIndex;
                // The DDGI surface table also classifies stationary emitters.
                changes.materialsChanged |= materialChanged || retagged || batch.castShadow != casts ||
                    batch.compoundBodyID != bodyId;
                if (moved && !changes.layoutChanged) changes.moved.push_back(static_cast<uint32_t>(slot));
                // Fade and HLOD changes affect only this frame's selection.
                staticChanged |= retagged || (staticTable && (moved || materialChanged));
                hlodChanged |= retagged;
            }

            reassigned += batch.entityId != id;
            hlodChanged |= staticTable;
            batch.meshIndex = mesh.meshIndex;
            batch.materialIndex = material.materialIndex;
            batch.materialInstance = material.instance;
            batch.isStatic = staticTable;
            batch.transform = transform.matrix;
            batch.ditherFade = fade;
            batch.entityId = id;
            batch.castShadow = casts;
            batch.compoundBodyID = bodyId;
            if (prepareBounds && moved) {
                batch.bounds = RigidBounds(batch.meshIndex, batch.transform);
                if (cache) cache->index.Invalidate(slot);
            }
        };
        size_t index = 0;
        mRigidRenderQuery.run([&](flecs::iter& it) {
            while (it.next()) {
                if (!it.count()) continue;
                const auto rows = size_t(it.count());
                const auto tableId = it.table().id();
                const bool staticTable = it.table().has<StaticObject>();
                // A parent may change without changing any column in this table.
                const bool parentVisible = scene_hierarchy::Visible(it.entity(0).parent());
                // Leave the monitor untouched during a separate linear extraction.
                if (!cache) it.skip();
                if (cache && cache->tables.size() == index) cache->tables.emplace_back();
                auto* previous = cache ? &cache->tables[index++] : nullptr;
                const size_t first = count;
                const auto watched = exposed.ForTable(tableId);
                bool reuse = previous && staticTable && !it.changed() && !cache->meshesChanged &&
                    previous->id == tableId && previous->first == first && previous->rows == rows &&
                    previous->parentVisible == parentVisible;
                if (reuse && (watched.empty() || !parentVisible)) {
                    count += previous->visible;
                    continue;
                }
                if (previous && !reuse) {
                    previous->id = tableId;
                    previous->first = first;
                    previous->rows = rows;
                    previous->visible = 0;
                    previous->parentVisible = parentVisible;
                    previous->slots.resize(staticTable && parentVisible ? rows : 0);
                }
                if (!parentVisible) continue;
                const auto statuses = it.field<const EntityStatus>(3);
                if (reuse) {
                    // Rebuild the table only if the packed batch offsets can shift.
                    for (const auto row : watched) {
                        if (statuses[row.index].should_render != (previous->slots[row.index] != UINT32_MAX)) {
                            reuse = false;
                            break;
                        }
                    }
                }
                const auto ids = it.entities();
                const auto poses = it.field<const WorldTransform>(0);
                const auto meshes = it.field<const MeshComponent>(1);
                const auto materials = it.field<const MaterialComponent>(2);
                const auto* fades = it.is_set(4) ? &it.field<const OpacityComponent>(4)[0] : nullptr;
                const auto* layers = it.is_set(5) ? &it.field<const LayerComponent>(5)[0] : nullptr;
                const auto* compounds = it.is_set(6) ? &it.field<const CompoundParent>(6)[0] : nullptr;
                const auto* bodies = it.is_set(7) ? &it.field<const PhysicsBody>(7)[0] : nullptr;
                const auto visit = [&](size_t row, size_t slot) {
                    update(slot, ids[row], staticTable, poses[row], meshes[row], materials[row],
                        fades ? fades[row].currentFade : 1.0f,
                        !layers || layers[row].layer != RenderLayer::Emissive,
                        compounds ? compounds[row].bodyID : bodies ? bodies[row].bodyID : UINT32_MAX);
                };
                if (reuse) {
                    for (const auto row : watched) {
                        const auto slot = previous->slots[row.index];
                        if (slot != UINT32_MAX) visit(row.index, slot);
                    }
                    count += previous->visible;
                } else {
                    for (size_t row = 0; row < rows; ++row) {
                        const bool visible = statuses[row].should_render;
                        if (previous && staticTable)
                            previous->slots[row] = visible ? static_cast<uint32_t>(count) : UINT32_MAX;
                        if (visible) visit(row, count++);
                    }
                }
                if (previous) {
                    previous->visible = count - first;
                    cache->inspected += reuse ? watched.size() : rows;
                }
            }
        });
        const bool reordered = reassigned || candidates.size() != count;
        candidates.resize(count);
        if (cache) {
            // A pickup can reshuffle dynamic rows even when the count is
            // unchanged. Check for removed static slots before trimming.
            const bool dynamicOnly = count <= cache->staticSlots.size() && !staticChanged && !hlodChanged &&
                std::none_of(cache->staticSlots.begin() + count, cache->staticSlots.end(),
                    [](uint8_t value) { return value != 0; });
            cache->tables.resize(index);
            cache->staticSlots.resize(count);
            cache->fading.resize(count);
            cache->staticChanged = staticChanged || (reordered && !dynamicOnly) || cache->meshesChanged;
            // Ray queries still need the new instance order and count.
            cache->changes.layoutChanged |= reordered;
            if (cache->staticChanged || hlodChanged) ++cache->revision;
            cache->meshesChanged = false;
            cache->index.Update(candidates, reassigned);
        }
    }

    std::vector<RenderBatch> SceneManager::SelectRigidRenderBatches(
        std::span<const RenderBatch> candidates, const SceneRenderRequest& request,
        std::vector<RenderBatch>* shadowCasters, const HlodFrame* hlod) {
        std::vector<RenderBatch> visible;
        FillRigidRenderBatches(candidates, request, visible, shadowCasters, hlod, nullptr);
        return visible;
    }

    void SceneManager::GatherDirectionalCasters(const DirectionalCasterVolume& volume,
        const HlodFrame* hlod, std::vector<const RenderBatch*>& out, size_t cascade,
        DirectionalShadowReceivers* receivers, uint32_t* rejected, SunCasterSelection* selection) {
        out.clear();
        auto& query = mRigidSnapshot.shadowQueries.at(cascade);
        if (query.volume != volume) {
            query.volume = volume;
            query.cache.revision = 0;
            query.revision = 0;
        }
        const auto intersects = [&](const RenderBounds& bounds) { return volume.Intersects(bounds); };
        const auto replaced = hlod ? std::span<const uint8_t>(hlod->replaced) : std::span<const uint8_t>{};
        const auto& batches = mRigidSnapshot.batches;
        const auto* proxies = hlod ? hlod->proxies.data() : nullptr;
        const uint64_t cut = hlod ? hlod->generation : 0;
        if (receivers && !receivers->Active()) receivers = nullptr;
        // Only the tracked HLOD cut has a reliable generation. Preserve the
        // linear source order for callers without a split draw list.
        const bool reuse = selection && (!hlod || cut) && query.revision == mRigidSnapshot.revision &&
            query.hlodGeneration == cut && query.base == batches.data() && query.proxies == proxies &&
            (receivers ? query.staticReceivers && query.staticReceivers->SameGrid(*receivers) : !query.staticReceivers);
        auto* coverage = receivers;
        if (selection && !reuse) {
            query.covered.clear();
            query.pending.clear();
            if (receivers) {
                if (!query.staticReceivers) query.staticReceivers = std::make_shared<DirectionalShadowReceivers>(*receivers);
                else *query.staticReceivers = *receivers;
                coverage = query.staticReceivers.get();
                coverage->ClearSurfaces();
            } else query.staticReceivers.reset();
        }
        // Include non-casting surfaces and GPU-resident objects. The CPU
        // opaque draw list alone omits both potential receivers and blockers.
        if (!reuse && coverage) {
            if (query.receiverSlice != coverage->FrustumBounds()) {
                query.receiverSlice = coverage->FrustumBounds();
                query.receiverCache.revision = 0;
            }
            if (batches.size() >= 2048) {
                mRigidSnapshot.index.VisitReceiverClusters(query.receiverSlice,
                    [&](const RenderBounds& bounds) { coverage->AddVisible(bounds); });
            } else {
                mRigidSnapshot.index.VisitIf(replaced, [&](const RenderBounds& bounds) {
                    return IntersectsBounds(query.receiverSlice, bounds, 0.05f);
                }, [&](size_t slot) {
                    if (!selection || batches[slot].isStatic) coverage->AddVisible(batches[slot].bounds);
                }, &query.receiverCache);
            }
            if (hlod) for (const auto& proxy : hlod->proxies) coverage->Add(proxy.bounds);
        }
        const auto append = [&](const RenderBatch& batch) {
            if (!batch.castShadow) return;
            if (!receivers || receivers->Intersects(batch.bounds)) out.push_back(&batch);
            else if (rejected) ++*rejected;
        };
        if (!reuse) {
            const auto classify = [&](const RenderBatch& batch) {
                if (!selection) return append(batch);
                if (!batch.castShadow) return;
                const bool hit = !coverage || coverage->Intersects(batch.bounds);
                (hit ? query.covered : query.pending).push_back(&batch);
            };
            mRigidSnapshot.index.VisitIf(replaced, intersects, [&](size_t slot) {
                if (!selection || batches[slot].isStatic) classify(batches[slot]);
            }, &query.cache, [&](const RenderBounds& bounds) { return volume.Contains(bounds); });
            if (hlod) for (const auto& proxy : hlod->proxies)
                if (intersects(proxy.bounds)) classify(proxy);
            if (!selection) return;
            query.revision = mRigidSnapshot.revision;
            query.hlodGeneration = cut;
            query.base = batches.data();
            query.proxies = proxies;
            ++query.generation;
        }
        out.assign(query.covered.begin(), query.covered.end());
        *selection = {query.generation, out.size()};
        // A moving receiver may need a static caster absent from the static
        // cut. Draw those extra shadows in the overlay for just this frame.
        const auto active = [&](uint32_t slot) { return replaced.empty() || !replaced[slot]; };
        if (receivers) {
            receivers->Merge(*query.staticReceivers);
            for (const auto slot : mRigidSnapshot.dynamicSlots)
                if (active(slot)) receivers->Add(batches[slot].bounds);
        }
        // Most movers are already inside a building or terrain receiver
        // footprint. Revisit rejected casters only if coverage expanded.
        if (!query.pending.empty() && receivers && receivers->SameCoverage(*query.staticReceivers)) {
            if (rejected) *rejected += static_cast<uint32_t>(query.pending.size());
        } else for (const auto* batch : query.pending) append(*batch);
        for (const auto slot : mRigidSnapshot.dynamicSlots)
            if (active(slot) && intersects(batches[slot].bounds)) append(batches[slot]);
    }

    void SceneManager::FillRigidRenderBatches(std::span<const RenderBatch> candidates,
        const SceneRenderRequest& request, std::vector<RenderBatch>& visible,
        std::vector<RenderBatch>* shadowCasters, const HlodFrame* hlod, const Frustum* shadowFrustum,
        std::span<const uint8_t> resident) {
        const auto count = hlod ? candidates.size() - hlod->parts + hlod->proxies.size() : candidates.size();
        const bool indexed = IsPrepared(candidates) && candidates.size() >= 128;
        const std::span<const uint8_t> replaced = hlod ? std::span<const uint8_t>(hlod->replaced) : std::span<const uint8_t>{};
        if (!IsPrepared(candidates) || resident.size() != candidates.size()) resident = {};
        uint32_t onGpu = 0;
        const auto gather = [&](std::vector<RenderBatch>& out, const Frustum* frustum, float padding, bool shadow) {
            out.clear();
            if (!frustum || !out.capacity()) out.reserve(count);
            const auto append = [&](const RenderBatch& batch) {
                if (!shadow || batch.castShadow) out.push_back(batch);
            };
            const auto selected = [&](size_t slot) {
                if (!shadow && !resident.empty() && resident[slot] && !mRigidSnapshot.fading[slot]) ++onGpu;
                else append(candidates[slot]);
            };
            const auto test = [&](const RenderBatch& batch) {
                return !frustum || IntersectsBounds(*frustum, batch.bounds, padding);
            };
            if (indexed && frustum) {
                mRigidSnapshot.index.Visit(replaced, *frustum, padding, selected);
            } else {
                for (size_t i = 0; i < candidates.size(); ++i)
                    if ((replaced.empty() || !replaced[i]) && test(candidates[i])) selected(i);
            }
            if (hlod) for (const auto& proxy : hlod->proxies) if (test(proxy)) append(proxy);
        };
        gather(visible, request.frustum, request.frustumPadding, false);
        // A camera-culled object can still shadow a receiver. The spotlight
        // has its own frustum and the same padding as the final raster pass.
        if (shadowCasters) gather(*shadowCasters, shadowFrustum, 0.05f, true);
        if (request.updateFrustumStats) {
            mLastFrustumCullingCandidates = static_cast<uint32_t>(count);
            mLastFrustumCullingVisible = static_cast<uint32_t>(visible.size()) + onGpu;
        }
    }

    std::vector<RenderBatch> SceneManager::get_render_batches(const Frustum* frustum, float frustumPadding,
        bool updateFrustumStats) {
        std::vector<RenderBatch> candidates;
        CollectRigidRenderCandidates(candidates, frustum != nullptr);
        return SelectRigidRenderBatches(candidates, {frustum, frustumPadding, updateFrustumStats});
    }

    std::vector<::RenderBatch> SceneManager::BuildRenderBatches(const SceneRenderRequest& request) {
        return get_render_batches(request.frustum, request.frustumPadding, request.updateFrustumStats);
    }


    // =========================================================================
    // 每帧更新 (Physics Sync, Animations, etc)
    // =========================================================================

    void SceneManager::Update(float dt) {
        // Keep transform propagation alive for editor changes while simulation is paused.
        if (m_physics_system && (!mState || mState->frame.runSimulationSystems)) {
            JPH::BodyInterface& bodyInterface = m_physics_system->get_body_interface();

            // 1. 同步普通刚体位置
            std::unordered_map<flecs::entity_t, glm::mat4> simulatedWorld;
            mSimulatedBodies.each([&](flecs::entity e, const LocalTransform&, const PhysicsBody& pb, const EntityStatus& status) {
                if (!status.has_physics) return;
                JPH::BodyID bodyID(pb.bodyID);

                if (bodyInterface.IsActive(bodyID)) {
                    JPH::Vec3 pos = bodyInterface.GetPosition(bodyID);
                    JPH::Quat rot = bodyInterface.GetRotation(bodyID);

                    glm::mat4 translation = glm::translate(glm::mat4(1.0f), toGlm(pos));
                    glm::mat4 rotation = glm::mat4_cast(toGlm(rot));

                    if (const auto pose = DecomposePhysicsTransform(AuthoredWorldTransform(e)))
                        simulatedWorld.emplace(e.id(), translation * rotation * glm::scale(glm::mat4(1.0f), pose->scale));
                }
            });
            // Jolt supplies world poses. Convert them back to parent-local poses
            // only after all simulated parents have been sampled this frame.
            std::function<glm::mat4(flecs::entity)> resolvedPhysicsWorld = [&](flecs::entity entity) {
                if (!entity.is_valid() || !entity.is_alive() || !entity.has<LocalTransform>()) return glm::mat4(1.0f);
                if (auto found = simulatedWorld.find(entity.id()); found != simulatedWorld.end()) return found->second;
                return resolvedPhysicsWorld(entity.parent()) * entity.get<LocalTransform>().matrix;
            };
            for (const auto& [id, transform] : simulatedWorld) {
                auto entity = m_world->entity(id);
                entity.set<LocalTransform>({glm::inverse(resolvedPhysicsWorld(entity.parent())) * transform});
            }

            // 2. 同步复杂车辆动画逻辑
            m_world->query<LocalTransform, const CompoundParent>()
                .each([&](flecs::entity e, LocalTransform& lt, const CompoundParent& cp) {
                JPH::BodyID bodyID(cp.bodyID);
                if (bodyInterface.IsActive(bodyID)) {
                    JPH::Vec3 pos = bodyInterface.GetPosition(bodyID);
                    JPH::Quat rot = bodyInterface.GetRotation(bodyID);

                    glm::mat4 bodyWorld = glm::translate(glm::mat4(1.0f), toGlm(pos))
                        * glm::mat4_cast(toGlm(rot));

                    glm::mat4 finalOffset = cp.localOffset;
                    const char* name = e.name();

                    if (name != nullptr) {
                        if (strstr(name, "steer.001_2") || strstr(name, "frontwheel.001_3")) {
                            float steerAngle = mState ? mState->player.State().bikeSteerAngle : 0.0f;
                            glm::mat4 steerRot = glm::rotate(glm::mat4(1.0f), steerAngle, glm::vec3(0.0f, 1.0f, 0.0f));
                            finalOffset = finalOffset * steerRot;
                        }

                        if (strstr(name, "frontwheel.001_3") || strstr(name, "Rear wheel_1") || strstr(name, "Pedal.002_7") || strstr(name, "WholePedal_6")) {
                            float currentSpeed = mState ? mState->player.State().ReferenceSpeed() : 0.0f;
                            speed += 0.001f * currentSpeed;
                            glm::mat4 selfRot = glm::rotate(glm::mat4(1.0f), speed, glm::vec3(1.0f, 0.0f, 0.0f));
                            finalOffset = finalOffset * selfRot;
                        }
                    }
                    lt.matrix = bodyWorld * finalOffset;
                }
                    });

            // =========================================================
       // Pass 2: child-part inheritance
       // handle_left/right follow steer.001_2; pedal_left/right follow WholePedal_6
       // Formula: childWorld = parentWorld * inv(parentLocalOff) * childLocalOff
       // =========================================================
            {
                auto inherit_from_parent = [&](const char* parentName,
                    std::initializer_list<const char*> childNames)
                    {
                        flecs::entity parentEnt = find_entity(parentName);
                        if (!parentEnt.is_valid() ||
                            !parentEnt.has<LocalTransform>() ||
                            !parentEnt.has<CompoundParent>()) return;

                        const glm::mat4  parentWorld = parentEnt.get<LocalTransform>().matrix;
                        const glm::mat4  parentLocalOff = parentEnt.get<CompoundParent>().localOffset;
                        const glm::mat4  invParentOff = glm::inverse(parentLocalOff);

                        m_world->query<LocalTransform, const CompoundParent>()
                            .each([&](flecs::entity e, LocalTransform& lt, const CompoundParent& cp) {
                            const char* n = e.name();
                            if (!n) return;
                            for (const char* child : childNames) {
                                if (strstr(n, child)) {
                                    lt.matrix = parentWorld * invParentOff * cp.localOffset;
                                    break;
                                }
                            }
                                });
                    };

                inherit_from_parent("steer.001_2", { "handle_left_4", "handle_right_5" });
                inherit_from_parent("WholePedal_6", { "pedal_left_8",  "pedal_right_9" });
            }
            // =========================================================

            // 3. 第三人称相机遮挡透视 (X-Ray) 逻辑
            if (mState && mState->camera.State().thirdPersonMode) {
                const CameraState& cameraState = mState->camera.State();
                glm::vec3 cameraPos = glm::vec3(cameraState.camera2world[3]);
                const float response = std::clamp(cameraState.occlusionFadeSpeed * dt, 0.0f, 1.0f);

                m_world->defer_begin();
                m_world->query<OpacityComponent>().each([&](flecs::entity e, OpacityComponent& op) {
                    op.currentFade = std::lerp(op.currentFade, op.targetFade, response);
                    if (std::abs(op.currentFade - op.targetFade) < 0.01f) op.currentFade = op.targetFade;
                    op.targetFade = 1.0f;
                    if (op.currentFade == 1.0f) {
                        e.remove<OpacityComponent>();
                    }
                    });
                m_world->defer_end();

                if (cameraState.occlusionFadeEnabled &&
                    !cameraState.portalCameraActive && !mState->player.State().isExtremeSpeed) {
                    flecs::entity bikeEntity = find_entity("Bike_0");
                    if (bikeEntity.is_valid() && bikeEntity.has<WorldTransform>()) {
                        uint32_t bikeBodyID = JPH::BodyID::cInvalidBodyID;
                        if (bikeEntity.has<CompoundParent>()) {
                            bikeBodyID = bikeEntity.get<CompoundParent>().bodyID;
                        }
                        else if (bikeEntity.has<PhysicsBody>()) {
                            bikeBodyID = bikeEntity.get<PhysicsBody>().bodyID;
                        }

                        if (bikeBodyID != JPH::BodyID::cInvalidBodyID) {
                            const glm::vec3 bikePos = cameraState.OcclusionTarget(mState->player.State().position, mState->player.State().bikeScale);

                            // A single ray may cross multiple pieces of one static block.
                            // Resolve them directly instead of fading every member of the body.
                            const auto hits = m_physics_system->cast_ray_all_except(cameraPos, bikePos, bikeBodyID);
                            std::unordered_set<uint32_t> standalone;
                            const auto openCutout = [](flecs::entity e) {
                                if (!e.has<OpacityComponent>()) e.set<OpacityComponent>({1.0f, 0.0f});
                                else e.get_mut<OpacityComponent>().targetFade = 0.0f;
                            };
                            m_world->defer_begin();
                            for (const auto& hit : hits) {
                                if (!hit.entity) standalone.insert(hit.bodyID);
                                else if (m_world->is_alive(hit.entity)) openCutout(m_world->entity(hit.entity));
                            }
                            if (!standalone.empty()) {
                                m_world->query<const PhysicsBody>().each([&](flecs::entity e, const PhysicsBody& pb) {
                                    if (standalone.contains(pb.bodyID)) openCutout(e);
                                });
                                m_world->query<const CompoundParent>().each([&](flecs::entity e, const CompoundParent& cp) {
                                    if (standalone.contains(cp.bodyID)) openCutout(e);
                                });
                            }
                            m_world->defer_end();
                        }
                    }
                }
            }
        }
        m_world->query<LocalTransform, const RiderBinding>()
            .each([&](flecs::entity /*e*/, LocalTransform& lt, const RiderBinding& rb) {
            flecs::entity bikeEnt = m_world->entity(rb.bikeEntityId);
            // Use LocalTransform (updated above from physics) so there is no 1-frame lag
            if (bikeEnt.is_valid() && bikeEnt.has<LocalTransform>()) {
                lt.matrix = bikeEnt.get<LocalTransform>().matrix * rb.seatOffset;
            }
                });

        // =========================================================
        // RiderIK: update world-space IK targets from bike/part transforms
        // =========================================================
        m_world->query<RiderIKComponent>()
            .each([&](flecs::entity /*e*/, RiderIKComponent& rik) {
            flecs::entity bikeEnt = m_world->entity(rik.bikeEntityId);
            if (!bikeEnt.is_valid() || !bikeEnt.has<LocalTransform>()) return;
            const glm::mat4& bikeWorld = bikeEnt.get<LocalTransform>().matrix;

            for (auto& chain : rik.chains) {
                // Pole always relative to bike
                chain.worldPole = glm::vec3(bikeWorld * glm::vec4(chain.localBikePole, 1.0f));

                // Target: prefer specific bike-part entity (steer, pedal…)
                if (chain.targetEntityId != 0) {
                    flecs::entity partEnt = m_world->entity(chain.targetEntityId);
                    if (partEnt.is_valid() && partEnt.has<LocalTransform>()) {
                        // Use the part's live LocalTransform (already has steer/crank rotation baked in)
                        const glm::mat4& partWorld = partEnt.get<LocalTransform>().matrix;
                        chain.worldTarget = glm::vec3(partWorld * glm::vec4(chain.localTargetOffset, 1.0f));
                        continue;
                    }
                }
                // Fallback: use bike-local offset
                chain.worldTarget = glm::vec3(bikeWorld * glm::vec4(chain.localBikeTarget, 1.0f));
            }
                });
        if (mState) UpdateSceneWorld(*m_world, mTransformSystem, mState->frame, dt);
        else m_world->progress(dt);
    }

    void SceneManager::print_all_entities() {
        std::print("\n--- [Entity List] ---\n");

        m_world->each([&](flecs::entity e, EntityStatus& status) {
            const char* name = e.name() ? e.name() : "unnamed";
            std::string typeStr = "Unknown";

            if (e.has<MeshComponent>()) {
                typeStr = "Mesh [" + std::to_string(e.get<MeshComponent>().meshIndex) + "]";
            }
            else if (e.has<LightComponent>()) {
                auto& lc = e.get<LightComponent>();
                if (lc.type == LightType::Directional) typeStr = "DirLight";
                else if (lc.type == LightType::Spot) typeStr = "SpotLight";
                else typeStr = "PointLight";
            }

            std::string bodyIdStr = "None";
            if (e.has<PhysicsBody>()) {
                bodyIdStr = std::to_string(e.get<PhysicsBody>().bodyID);
            }
            else if (e.has<CompoundParent>()) {
                bodyIdStr = std::to_string(e.get<CompoundParent>().bodyID) + " (Sub)";
            }

            std::print("Entity: {:<18} | Type: {:<12} | Render: {} | Physics: {} | BodyID: {}\n",
                name, typeStr,
                status.should_render ? "ON" : "OFF",
                status.has_physics ? "ON" : "OFF",
                bodyIdStr);
            });
        std::print("--------------------------------------\n\n");
    }

} // namespace engine

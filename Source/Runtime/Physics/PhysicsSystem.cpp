#include "PhysicsSystem.hpp"
#include "PhysicsTransform.hpp"
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include "../Event/EventSystem.hpp"
#include "../Event/Event.hpp"
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <array>
#include <atomic>
#include <future>
#include <map>
#include <stdexcept>
#include <unordered_set>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <glm/gtx/matrix_decompose.hpp>

#include <iostream>
#include <cstdarg>
#include <thread>
#include <algorithm>

#include <Jolt/Physics/Body/BodyFilter.h>
// callback for traces
static void TraceImpl(const char *inFMT, ...)
{
	va_list list;
	va_start(list, inFMT);
	char buffer[1024];
	vsnprintf(buffer, sizeof(buffer), inFMT, list);
	va_end(list);

	std::cout << buffer << std::endl;

}

#ifdef JPH_ENABLE_ASSERTS
// callback for asserts
static bool AssertFailedImpl(const char *inExpression, const char *inMessage, const char *inFile, uint32_t inLine)
{
	std::cout << inFile << ":" << inLine << ": (" << inExpression << ") " << (inMessage != nullptr? inMessage : "") << std::endl;
	// breakpoint
	return true;
}
#endif // JPH_ENABLE_ASSERTS

namespace BroadPhaseLayers
{
	static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
	static constexpr JPH::BroadPhaseLayer MOVING(1);
	static constexpr JPH::uint NUM_LAYERS(2);
};

namespace engine {

namespace { unsigned gPhysicsWorldCount = 0; }

class PhysicsSystem::BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface
{
public:
	BPLayerInterfaceImpl()
	{
		mObjectToBroadPhase[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
		mObjectToBroadPhase[Layers::MOVING] = BroadPhaseLayers::MOVING;
	}

	virtual JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }
	virtual JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
	{
		JPH_ASSERT(inLayer < Layers::NUM_LAYERS);
		return mObjectToBroadPhase[inLayer];
	}
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLE)
	virtual const char *GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
	{
		switch ((JPH::BroadPhaseLayer::Type)inLayer)
		{
		case (JPH::BroadPhaseLayer::Type)BroadPhaseLayers::NON_MOVING:	return "NON_MOVING";
		case (JPH::BroadPhaseLayer::Type)BroadPhaseLayers::MOVING:		return "MOVING";
		default:														JPH_ASSERT(false); return "INVALID";
		}
	}
#endif // JPH_EXTERNAL_PROFILE || JPH_PROFILE_ENABLE
private:
	JPH::BroadPhaseLayer					mObjectToBroadPhase[Layers::NUM_LAYERS];
};

class PhysicsSystem::ObjectVsBroadPhaseLayerFilterImpl : public JPH::ObjectVsBroadPhaseLayerFilter
{
public:
	virtual bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
	{
		switch (inLayer1)
		{
		case Layers::NON_MOVING:
			return inLayer2 == BroadPhaseLayers::MOVING;
		case Layers::MOVING:
			return true;
		default:
			JPH_ASSERT(false);
			return false;
		}
	}
};

class PhysicsSystem::ObjectLayerPairFilterImpl : public JPH::ObjectLayerPairFilter
{
public:
	virtual bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override
	{
		switch (inObject1)
		{
		case Layers::NON_MOVING:
			return inObject2 == Layers::MOVING; // non moving only collides with moving
		case Layers::MOVING:
			return true; // moving collides with everything
		default:
			JPH_ASSERT(false);
			return false;
		}
	}
};

class PhysicsSystem::ContactListenerImpl final : public JPH::ContactListener
{
public:
	ContactListenerImpl(PhysicsSystem* sys) : m_sys(sys) {}

	virtual JPH::ValidateResult OnContactValidate(const JPH::Body& inBody1, const JPH::Body& inBody2, JPH::RVec3Arg inBaseOffset, const JPH::CollideShapeResult& inCollisionResult) override
	{
		return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
	}

	virtual void OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings) override
	{
		// only broadcast intersection events if the game attached an active EventSystem
		if (m_sys->m_eventSystem) {
			std::string nameA = std::to_string(inBody1.GetID().GetIndexAndSequenceNumber());
			std::string nameB = std::to_string(inBody2.GetID().GetIndexAndSequenceNumber());

			// Compute approach speed along the contact normal (m/s)
			// relVel = velA - velB; positive dot = separating, negative = approaching
			JPH::Vec3 relVel = inBody1.GetLinearVelocity() - inBody2.GetLinearVelocity();
			JPH::Vec3 jNormal = inManifold.mWorldSpaceNormal;
			float dot = relVel.Dot(jNormal);
			float impactSpeed = dot < 0.0f ? -dot : dot;

			glm::vec3 contactNormal(jNormal.GetX(), jNormal.GetY(), jNormal.GetZ());
			glm::vec3 contactPoint(0.0f);
			bool hasContactPoint = false;
			const size_t contactCount = std::min(
				inManifold.mRelativeContactPointsOn1.size(),
				inManifold.mRelativeContactPointsOn2.size());
			if (contactCount > 0) {
				for (size_t i = 0; i < contactCount; ++i) {
					const JPH::RVec3 pointOn1 = inManifold.GetWorldSpaceContactPointOn1(static_cast<JPH::uint>(i));
					const JPH::RVec3 pointOn2 = inManifold.GetWorldSpaceContactPointOn2(static_cast<JPH::uint>(i));
					contactPoint += glm::vec3(
						static_cast<float>((pointOn1.GetX() + pointOn2.GetX()) * 0.5),
						static_cast<float>((pointOn1.GetY() + pointOn2.GetY()) * 0.5),
						static_cast<float>((pointOn1.GetZ() + pointOn2.GetZ()) * 0.5));
				}
				contactPoint /= static_cast<float>(contactCount);
				hasContactPoint = true;
			}

			auto event = std::make_unique<CollisionEvent>(
				nameA, nameB, impactSpeed, contactNormal, contactPoint, hasContactPoint);
			m_sys->m_eventSystem->QueueEvent(std::move(event));
		}
	}
private:
	PhysicsSystem* m_sys;
};

PhysicsSystem::PhysicsSystem()
{
}

PhysicsSystem::~PhysicsSystem()
{
	Shutdown();
}

void PhysicsSystem::Init()
{
	if (mOwnsJoltRegistration) return;
	// Editor and play worlds coexist. Jolt's global factory outlives both.
	if (gPhysicsWorldCount == 0) {
		JPH::RegisterDefaultAllocator();
		JPH::Trace = TraceImpl;
		JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = AssertFailedImpl;)
		JPH::Factory::sInstance = new JPH::Factory();
		JPH::RegisterTypes();
	}
	++gPhysicsWorldCount;
	mOwnsJoltRegistration = true;

	m_tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(10 * 1024 * 1024);
	m_jobSystem = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, std::thread::hardware_concurrency() - 1);

	// Includes static blocks, standalone meshes and all runtime actors.
	const JPH::uint cMaxBodies = 65536;
	const JPH::uint cNumBodyMutexes = 0;
	const JPH::uint cMaxBodyPairs = 10240;
	const JPH::uint cMaxContactConstraints = 10240;

	m_bpLayerInterface = std::make_unique<BPLayerInterfaceImpl>();
	m_objectVsBroadphaseFilter = std::make_unique<ObjectVsBroadPhaseLayerFilterImpl>();
	m_objectVsObjectFilter = std::make_unique<ObjectLayerPairFilterImpl>();

	m_physicsSystem = std::make_unique<JPH::PhysicsSystem>();
	m_physicsSystem->Init(cMaxBodies, cNumBodyMutexes, cMaxBodyPairs, cMaxContactConstraints, *m_bpLayerInterface, *m_objectVsBroadphaseFilter, *m_objectVsObjectFilter);
	
	// register the contact listener to listen to collisions
	m_contactListener = std::make_unique<ContactListenerImpl>(this);
	m_physicsSystem->SetContactListener(m_contactListener.get());

	//create_bicycle(8388679);
}

void PhysicsSystem::optimize_broad_phase()
{
	if (m_physicsSystem) {
		m_physicsSystem->OptimizeBroadPhase();
	}
}




void PhysicsSystem::Update(float dt)
{
	if (!m_physicsSystem) {
		return;
	}

	const int cCollisionSteps = 1;
	// Step the system
	m_physicsSystem->Update(dt, cCollisionSteps, m_tempAllocator.get(), m_jobSystem.get());
}
void PhysicsSystem::Shutdown()
{
	mStaticBlocks.clear();
	m_physicsSystem.reset();
	m_contactListener.reset();
	m_jobSystem.reset();
	m_tempAllocator.reset();
	m_bpLayerInterface.reset();
	m_objectVsBroadphaseFilter.reset();
	m_objectVsObjectFilter.reset();
	if (mOwnsJoltRegistration) {
		mOwnsJoltRegistration = false;
		if (--gPhysicsWorldCount == 0) {
			JPH::UnregisterTypes();
			delete JPH::Factory::sInstance;
			JPH::Factory::sInstance = nullptr;
		}
	}
}

JPH::BodyID PhysicsSystem::create_sphere_body(const glm::vec3& position, float radius)
{
	JPH::BodyInterface& bodyInterface = m_physicsSystem->GetBodyInterface();

	JPH::SphereShapeSettings sphereSettings(radius);
	sphereSettings.mDensity = 1000.f; // kg/m³

	JPH::ShapeRefC shape = sphereSettings.Create().Get();

	JPH::BodyCreationSettings bodySettings(
		shape,
		JPH::RVec3(position.x, position.y, position.z),
		JPH::Quat::sIdentity(),
		JPH::EMotionType::Dynamic,
		Layers::MOVING
	);
	bodySettings.mGravityFactor = 1.0f;

	JPH::Body* body = bodyInterface.CreateBody(bodySettings);
	JPH::BodyID bodyID = body->GetID();
	bodyInterface.AddBody(bodyID, JPH::EActivation::Activate);

	// ensure broad phase is optimised after adding the body
	m_physicsSystem->OptimizeBroadPhase();

	return bodyID;
}

void PhysicsSystem::create_ground_plane(float y)
{
	JPH::BodyInterface& bodyInterface = m_physicsSystem->GetBodyInterface();

	// 200 x 0.1 x 200 metre flat box centred at (0, y-0.05, 0)
	JPH::BoxShapeSettings groundSettings(JPH::Vec3(100.f, 0.05f, 100.f));
	JPH::ShapeRefC groundShape = groundSettings.Create().Get();

	JPH::BodyCreationSettings groundBodySettings(
		groundShape,
		JPH::RVec3(0.f, y - 0.05f, 0.f),
		JPH::Quat::sIdentity(),
		JPH::EMotionType::Static,
		Layers::NON_MOVING
	);

	JPH::Body* groundBody = bodyInterface.CreateBody(groundBodySettings);
	bodyInterface.AddBody(groundBody->GetID(), JPH::EActivation::DontActivate);

	m_physicsSystem->OptimizeBroadPhase();
}

namespace {
JPH::ShapeRefC CookStaticMesh(const EngineMesh& mesh) {
    if (mesh.positions.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) return {};
    JPH::VertexList vertices;
    vertices.reserve(mesh.positions.size());
    for (const auto& pos : mesh.positions) vertices.emplace_back(pos.x, pos.y, pos.z);
    JPH::IndexedTriangleList triangles;
    triangles.reserve(mesh.indices.size() / 3);
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto* v = &mesh.indices[i];
        if (std::max({v[0], v[1], v[2]}) >= vertices.size()) return {};
        triangles.emplace_back(v[0], v[1], v[2]);
    }
    JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles));
    const auto result = settings.Create();
    if (result.HasError()) {
        std::cout << "Error creating MeshShape: " << result.GetError() << std::endl;
        return {};
    }
    return result.Get();
}

using StaticMeshCache = std::unordered_map<const EngineMesh*, JPH::ShapeRefC>;

StaticMeshCache CookStaticMeshes(std::span<const StaticMeshInstance> instances) {
    StaticMeshCache meshes;
    size_t indices = 0;
    for (const auto& part : instances) {
        if (!part.mesh || !part.entity) throw std::runtime_error("Invalid static collision instance.");
        if (meshes.try_emplace(part.mesh).second) indices += part.mesh->indices.size();
    }
    // Only parallelize independent, immutable mesh inputs. Workers never touch
    // a world or Flecs. Build the largest BVHs first, with bounded scratch use.
    if (meshes.size() < 2 || indices < 300000) {
        for (auto& [mesh, shape] : meshes) shape = CookStaticMesh(*mesh);
        return meshes;
    }
    std::vector<StaticMeshCache::value_type*> jobs;
    jobs.reserve(meshes.size());
    for (auto& entry : meshes) jobs.push_back(&entry);
    std::sort(jobs.begin(), jobs.end(), [](auto* a, auto* b) {
        return a->first->indices.size() > b->first->indices.size();
    });
    std::atomic<size_t> next{0};
    const auto cook = [&] {
        for (;;) {
            const size_t index = next.fetch_add(1, std::memory_order_relaxed);
            if (index >= jobs.size()) break;
            auto& [mesh, shape] = *jobs[index];
            shape = CookStaticMesh(*mesh);
        }
    };
    std::vector<std::future<void>> workers;
    const auto count = std::min<size_t>({jobs.size(), std::thread::hardware_concurrency(), 4});
    for (size_t n = 1; n < count; ++n) workers.push_back(std::async(cook));
    cook();
    for (auto& worker : workers) worker.get();
    return meshes;
}

JPH::ShapeRefC ScaleStaticMesh(JPH::ShapeRefC shape, const glm::vec3& scale) {
    if (!shape) return {};
    if (shape->GetSubType() == JPH::EShapeSubType::Scaled)
        shape = static_cast<const JPH::ScaledShape*>(shape.GetPtr())->GetInnerShape();
    if (scale == glm::vec3(1.f)) return shape;
    const auto result = JPH::ScaledShapeSettings(shape, toJolt(scale)).Create();
    if (result.HasError()) return {};
    return result.Get();
}

JPH::BodyID AddStaticMesh(JPH::BodyInterface& bodies, const JPH::Shape* shape,
                          JPH::Vec3 position, JPH::Quat rotation) {
    if (!shape) return {};
    JPH::BodyCreationSettings settings(shape, position, rotation, JPH::EMotionType::Static, Layers::NON_MOVING);
    return bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
}
}

JPH::BodyID PhysicsSystem::create_static_mesh_body(const EngineMesh& mesh, const glm::mat4& transform)
{
    const auto pose = DecomposePhysicsTransform(transform);
    if (!pose) return {};
    return AddStaticMesh(get_body_interface(), ScaleStaticMesh(CookStaticMesh(mesh), pose->scale),
                         toJolt(pose->position), toJolt(pose->rotation));
}

bool PhysicsSystem::StaticBlock::build() {
    if (parts.size() == 1) {
        shape = parts.front().shape;
        origin = parts.front().position;
        rotation = parts.front().rotation;
        return true;
    }
    // Some GLBs bake world coordinates into vertices. Keep the hierarchy near
    // the actual geometry, not the (often shared) authoring pivot.
    const auto& first = parts.front();
    origin = first.position + first.rotation * first.shape->GetLocalBounds().GetCenter();
    rotation = JPH::Quat::sIdentity();
    JPH::StaticCompoundShapeSettings settings;
    for (const auto& part : parts)
        settings.AddShape(part.position - origin, part.rotation, part.shape);
    const auto result = settings.Create();
    if (result.HasError()) return false;
    shape = result.Get();
    return true;
}

std::vector<JPH::BodyID> PhysicsSystem::create_static_mesh_blocks(std::span<const StaticMeshInstance> instances) {
    // Batch-local keys point into a stable source mesh array. No cache survives
    // import, and the retained Jolt shapes are independent of asset lifetimes.
    constexpr float cellSize = 32.f;
    constexpr size_t maxParts = 128;
    using Cell = std::array<double, 3>;
    std::map<Cell, std::vector<size_t>> cells;
    const auto meshes = CookStaticMeshes(instances);
    std::vector<StaticPart> parts;
    parts.reserve(instances.size());
    std::vector<JPH::BodyID> ids(instances.size());
    std::vector<uint32_t> created;
    created.reserve(instances.size()); // Register every new body before any further allocation.
    auto& bodies = get_body_interface();

    const auto emit = [&](auto& self, std::span<const size_t> indices) -> void {
        StaticBlock block;
        block.parts.reserve(indices.size());
        for (auto i : indices) block.parts.push_back(parts[i]);
        // A complex mesh may leave too few bits for the compound child index.
        // Split the block rather than dropping collision or truncating a hit ID.
        if (!block.build()) {
            const auto half = indices.size() / 2;
            self(self, indices.first(half));
            self(self, indices.subspan(half));
            return;
        }
        auto id = AddStaticMesh(bodies, block.shape, block.origin, block.rotation);
        if (id.IsInvalid()) throw std::runtime_error("Static collision exceeded the physics world body capacity.");
        const auto key = id.GetIndexAndSequenceNumber();
        created.push_back(key);
        mStaticBlocks.emplace(key, std::move(block));
        for (auto i : indices) ids[i] = id;
    };

    try {
        for (size_t i = 0; i < instances.size(); ++i) {
            const auto& in = instances[i];
            const auto pose = DecomposePhysicsTransform(in.world);
            if (!pose) throw std::runtime_error("Invalid transform for entity " + std::to_string(in.entity));
            auto shape = ScaleStaticMesh(meshes.at(in.mesh), pose->scale);
            if (!shape) throw std::runtime_error("Invalid collision mesh for entity " + std::to_string(in.entity));
            auto& part = parts.emplace_back(StaticPart{in.entity, shape, toJolt(pose->position), toJolt(pose->rotation)});
            const auto bounds = shape->GetWorldSpaceBounds(
                JPH::Mat44::sRotationTranslation(part.rotation, part.position), JPH::Vec3::sOne());
            if (bounds.GetSize().ReduceMax() > cellSize * 2) {
                // Keep long roads and terrain independent to avoid stretching small blocks.
                emit(emit, std::span<const size_t>(&i, 1));
                continue;
            }
            const auto center = bounds.GetCenter();
            auto& cell = cells[{std::floor(center.GetX() / cellSize), std::floor(center.GetY() / cellSize),
                                std::floor(center.GetZ() / cellSize)}];
            cell.push_back(i);
            if (cell.size() == maxParts) {
                emit(emit, cell);
                cell.clear();
            }
        }
        for (const auto& [key, cell] : cells) if (!cell.empty()) emit(emit, cell);
    } catch (...) {
        for (const auto key : created) {
            const JPH::BodyID id(key);
            bodies.RemoveBody(id);
            bodies.DestroyBody(id);
            mStaticBlocks.erase(key);
        }
        throw;
    }
    return ids;
}

void PhysicsSystem::edit_static_block(uint32_t id, std::span<const StaticMeshEdit> edits) {
    auto& current = mStaticBlocks.at(id);
    auto updated = current;
    for (const auto& edit : edits) {
        auto it = std::find_if(updated.parts.begin(), updated.parts.end(),
            [&](const StaticPart& part) { return part.entity == edit.entity; });
        if (it == updated.parts.end()) throw std::logic_error("Static collision owner missing from its block.");
        if (!edit.world) {
            updated.parts.erase(it);
            continue;
        }
        const auto pose = DecomposePhysicsTransform(*edit.world);
        if (!pose) throw std::invalid_argument("Invalid static collision transform.");
        it->shape = ScaleStaticMesh(it->shape, pose->scale);
        if (!it->shape) throw std::invalid_argument("Invalid static collision scale.");
        it->position = toJolt(pose->position);
        it->rotation = toJolt(pose->rotation);
    }
    auto& bodies = get_body_interface();
    const JPH::BodyID body(id);
    const auto wakeNeighbors = [&]() {
        auto bounds = bodies.GetTransformedShape(body).GetWorldSpaceBounds();
        bounds.ExpandBy(JPH::Vec3::sReplicate(0.05f));
        bodies.ActivateBodiesInAABox(bounds, m_physicsSystem->GetDefaultBroadPhaseLayerFilter(Layers::NON_MOVING),
                                     m_physicsSystem->GetDefaultLayerFilter(Layers::NON_MOVING));
    };
    // Sleeping props must respond if their support is removed or shifted.
    wakeNeighbors();
    if (updated.parts.empty()) {
        bodies.RemoveBody(body);
        bodies.DestroyBody(body);
        mStaticBlocks.erase(id);
        return;
    }
    if (!updated.build()) throw std::runtime_error("Cannot rebuild static collision block.");
    bodies.SetShape(body, updated.shape, false, JPH::EActivation::DontActivate);
    bodies.SetPositionAndRotation(body, updated.origin, updated.rotation, JPH::EActivation::DontActivate);
    current = std::move(updated);
    wakeNeighbors();
}

bool PhysicsSystem::get_static_part_shape(uint32_t id, uint64_t entity, JPH::TransformedShape& result) const {
    const auto it = mStaticBlocks.find(id);
    if (it == mStaticBlocks.end()) return false;
    for (const auto& part : it->second.parts) {
        if (part.entity != entity) continue;
        result = JPH::TransformedShape(part.position + part.rotation * part.shape->GetCenterOfMass(),
                                       part.rotation, part.shape, JPH::BodyID(id));
        return true;
    }
    return false;
}

uint64_t PhysicsSystem::static_part_owner(uint32_t id, JPH::SubShapeID subShape) const {
    const auto it = mStaticBlocks.find(id);
    if (it == mStaticBlocks.end()) return 0;
    const auto& block = it->second;
    if (block.parts.size() == 1) return block.parts.front().entity;
    const auto* compound = static_cast<const JPH::StaticCompoundShape*>(block.shape.GetPtr());
    JPH::SubShapeID remainder;
    return block.parts[compound->GetSubShapeIndexFromID(subShape, remainder)].entity;
}

std::vector<PhysicsRayHit> PhysicsSystem::cast_ray_all_except(
    const glm::vec3& start, const glm::vec3& end, uint32_t ignoreID) {
    std::vector<PhysicsRayHit> hits;
    if (!m_physicsSystem) return hits;
    const JPH::RRayCast ray(toJolt(start), toJolt(end - start));
    JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
    JPH::IgnoreSingleBodyFilter ignore{JPH::BodyID(ignoreID)};
    JPH::RayCastSettings settings;
    // Match the two-sided triangle test of the previous closest-hit query.
    settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
    m_physicsSystem->GetNarrowPhaseQuery().CastRay(ray, settings, collector, {}, {}, ignore);
    // One wall can intersect multiple triangles. Only report each source part once.
    std::unordered_set<uint64_t> owners;
    std::unordered_set<uint32_t> bodies;
    for (const auto& hit : collector.mHits) {
        const auto id = hit.mBodyID.GetIndexAndSequenceNumber();
        const auto owner = static_part_owner(id, hit.mSubShapeID2);
        if (owner ? owners.insert(owner).second : bodies.insert(id).second)
            hits.push_back({id, owner});
    }
    return hits;
}

JPH::BodyID PhysicsSystem::create_dynamic_convex_body(const EngineMesh& mesh, const glm::mat4& transform, float mass)
{
	JPH::BodyInterface& bodyInterface = m_physicsSystem->GetBodyInterface();

	// Extract position, rotation, scale from transform
    const auto pose = DecomposePhysicsTransform(transform);
    if (!pose) return JPH::BodyID();
    const auto scale = pose->scale;
    const auto rotation = pose->rotation;
    const auto translation = pose->position;
	// 1. Build Vertex List (applying scale directly)
	JPH::Array<JPH::Vec3> points;
	points.resize(mesh.positions.size());
	for (size_t i = 0; i < mesh.positions.size(); ++i) {
		const auto& pos = mesh.positions[i];
		points[i] = JPH::Vec3(pos.x * scale.x, pos.y * scale.y, pos.z * scale.z);
	}

	// 2. Create ConvexHullShapeSettings
	JPH::ConvexHullShapeSettings shapeSettings(points);
	shapeSettings.mDensity = mass > 0.0f ? 1000.0f : 1.0f; // Simplified density proxy
	
	JPH::ShapeSettings::ShapeResult shapeResult = shapeSettings.Create();
	if (shapeResult.HasError()) {
		std::cout << "Error creating ConvexHullShape: " << shapeResult.GetError() << std::endl;
		return JPH::BodyID(); 
	}
	JPH::ShapeRefC shape = shapeResult.Get();

	JPH::BodyCreationSettings bodySettings(
		shape,
		JPH::RVec3(translation.x, translation.y, translation.z),
		toJolt(rotation),
		JPH::EMotionType::Dynamic,
		Layers::MOVING
	);
	
	// Enable Continuous Collision Detection (CCD) to prevent tunneling at high speeds
	bodySettings.mMotionQuality = JPH::EMotionQuality::LinearCast;

	JPH::Body* body = bodyInterface.CreateBody(bodySettings);
	if (!body) {
		std::cout << "Error creating dynamic convex body." << std::endl;
		return JPH::BodyID();
	}

	bodyInterface.AddBody(body->GetID(), JPH::EActivation::Activate);
	return body->GetID();
}

JPH::BodyID PhysicsSystem::create_dynamic_compound_body(
	const std::vector<EngineMesh>& meshes,
	const std::vector<glm::mat4>& meshTransforms,
	const glm::mat4& transform,
	float mass)
{
	JPH::BodyInterface& bodyInterface = m_physicsSystem->GetBodyInterface();



	// Extract position, rotation, scale from world transform
	glm::vec3 scale;
	glm::quat rotation;
	glm::vec3 translation;
	glm::vec3 skew;
	glm::vec4 perspective;
	glm::decompose(transform, scale, rotation, translation, skew, perspective);
	rotation = glm::normalize(rotation);
	// 1. Build one ConvexHull per mesh, add to compound
	JPH::StaticCompoundShapeSettings compoundSettings;
	int partCount = 0;

	for (size_t i = 0; i < meshes.size(); ++i) {
		const auto& mesh = meshes[i];

		glm::vec3 partScale, partTranslation, partSkew;
		glm::quat partRotation;
		glm::vec4 partPersp;
		glm::decompose(meshTransforms[i], partScale, partRotation,
			partTranslation, partSkew, partPersp);
		partRotation = glm::normalize(partRotation);


		glm::vec3 finalScale = scale * partScale;

		JPH::Array<JPH::Vec3> points;
		points.resize(mesh.positions.size());
		for (size_t v = 0; v < mesh.positions.size(); ++v) {
			const auto& pos = mesh.positions[v];
			points[v] = JPH::Vec3(pos.x * finalScale.x,
				pos.y * finalScale.y,
				pos.z * finalScale.z);
		}
		if (points.empty()) continue;

		JPH::ConvexHullShapeSettings hullSettings(points);
		JPH::ShapeSettings::ShapeResult hullResult = hullSettings.Create();
		if (hullResult.HasError()) {
			std::cout << "Error: " << hullResult.GetError() << std::endl;
			continue;
		}


		JPH::Vec3 partOffset(
			(partTranslation.x - translation.x) * scale.x,
			(partTranslation.y - translation.y) * scale.y,
			(partTranslation.z - translation.z) * scale.z
		);

		compoundSettings.AddShape(partOffset, toJolt(partRotation), hullResult.Get());
		partCount++;
	}

	if (partCount == 0) {
		std::cout << "Error: no valid convex hulls for compound body." << std::endl;
		return JPH::BodyID();
	}

	// 2. Create compound shape
	JPH::ShapeSettings::ShapeResult compoundResult = compoundSettings.Create();
	if (compoundResult.HasError()) {
		std::cout << "Error creating CompoundShape: " << compoundResult.GetError() << std::endl;
		return JPH::BodyID();
	}
	JPH::ShapeRefC compoundShape = compoundResult.Get();


	// 3. Create body 
	JPH::BodyCreationSettings bodySettings(
		compoundShape,
		JPH::RVec3(translation.x, translation.y, translation.z),
		toJolt(rotation),
		JPH::EMotionType::Dynamic,
		Layers::MOVING
	);
	bodySettings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
	bodySettings.mMassPropertiesOverride.mMass = mass;
	bodySettings.mMotionQuality = JPH::EMotionQuality::LinearCast;
	bodySettings.mLinearDamping = 1.0f;    
	bodySettings.mAngularDamping = 10.0f;  

	//TODO: TEST BIKE NOT ROTATION
	//bodySettings.mAllowedDOFs =
	//	JPH::EAllowedDOFs::TranslationX |
	//	JPH::EAllowedDOFs::TranslationY |
	//	JPH::EAllowedDOFs::TranslationZ;

	JPH::Body* body = bodyInterface.CreateBody(bodySettings);
	if (!body) {
		std::cout << "Error creating dynamic compound body." << std::endl;
		return JPH::BodyID();
	}

	bodyInterface.AddBody(body->GetID(), JPH::EActivation::Activate);
	std::cout << "[Compound] Created body with " << partCount << " sub-shapes." << std::endl;


	return body->GetID();
}


// 实现带有忽略逻辑的射线
uint32_t PhysicsSystem::cast_ray_ignore(const glm::vec3& start, const glm::vec3& end, uint32_t ignoreBodyIDRaw)
{
	if (!m_physicsSystem) return JPH::BodyID::cInvalidBodyID;

	JPH::RVec3 joltStart(start.x, start.y, start.z);
	JPH::Vec3 joltDir(end.x - start.x, end.y - start.y, end.z - start.z);
	JPH::RRayCast ray(joltStart, joltDir);

	JPH::RayCastResult hitResult;

	JPH::IgnoreSingleBodyFilter ignoreFilter{ JPH::BodyID(ignoreBodyIDRaw) };

	bool isHit = m_physicsSystem->GetNarrowPhaseQuery().CastRay(
		ray,
		hitResult,
		JPH::BroadPhaseLayerFilter(),
		JPH::ObjectLayerFilter(),
		ignoreFilter 
	);

	if (isHit) {
		return hitResult.mBodyID.GetIndexAndSequenceNumber();
	}

	return JPH::BodyID::cInvalidBodyID;
}
uint32_t PhysicsSystem::cast_ray_ignore_multiple(const glm::vec3& start, const glm::vec3& end, const std::vector<uint32_t>& ignoreIDs)
{
	if (!m_physicsSystem) return JPH::BodyID::cInvalidBodyID;

	JPH::RVec3 joltStart(start.x, start.y, start.z);
	JPH::Vec3 joltDir(end.x - start.x, end.y - start.y, end.z - start.z);
	JPH::RRayCast ray(joltStart, joltDir);
	JPH::RayCastResult hitResult;

	class MultiIgnoreFilter : public JPH::BodyFilter {
		const std::vector<uint32_t>& m_ignores;
	public:
		MultiIgnoreFilter(const std::vector<uint32_t>& ignores) : m_ignores(ignores) {}
		virtual bool ShouldCollide(const JPH::BodyID& inBodyID) const override {
			uint32_t rawID = inBodyID.GetIndexAndSequenceNumber();
			for (uint32_t id : m_ignores) {
				if (rawID == id) return false;
			}
			return true;
		}
	};

	MultiIgnoreFilter filter(ignoreIDs);

	bool isHit = m_physicsSystem->GetNarrowPhaseQuery().CastRay(
		ray, hitResult,
		JPH::BroadPhaseLayerFilter(), JPH::ObjectLayerFilter(), filter
	);

	if (isHit) return hitResult.mBodyID.GetIndexAndSequenceNumber();
	return JPH::BodyID::cInvalidBodyID;
}
//=============================UI System Interactions=============================
uint32_t PhysicsSystem::cast_ray(const glm::vec3& origin, const glm::vec3& direction, float max_distance, uint64_t* entity)
{
	if (entity) *entity = 0;
	if (!m_physicsSystem) return JPH::BodyID::cInvalidBodyID;

	//Jolt射线 (起点 和 方向向量)
	//jolt statrt point and direction vector
	JPH::RVec3 joltOrigin(origin.x, origin.y, origin.z);
	//射线长度
	//ray length
	JPH::Vec3 joltDir(direction.x * max_distance, direction.y * max_distance, direction.z * max_distance);
	JPH::RRayCast ray(joltOrigin, joltDir);

	JPH::RayCastResult hitResult;//for storing the result of the raycast

	// 执行射线检测
	// starts the raycast and stores the result in hitResult
	// GetNarrowPhaseQuery() 会进行精确的物理形状检测
	bool isHit = m_physicsSystem->GetNarrowPhaseQuery().CastRay(
		ray,
		hitResult,
		JPH::BroadPhaseLayerFilter(),
		JPH::ObjectLayerFilter(),
		JPH::BodyFilter()
	);

	if (isHit) {
		// 返回击中的 BodyID 的原始数值
		if (entity) *entity = static_part_owner(hitResult.mBodyID.GetIndexAndSequenceNumber(), hitResult.mSubShapeID2);
		return hitResult.mBodyID.GetIndexAndSequenceNumber();
	}

	// 没击中则返回 Jolt 定义的无效 ID
	//return Jolt's defined invalid ID if no hit
	return JPH::BodyID::cInvalidBodyID;
}

bool PhysicsSystem::cast_ray_hit_point(const glm::vec3& origin, const glm::vec3& direction, float max_distance, glm::vec3& outHitPoint, uint32_t* outBodyID)
{
	if (!m_physicsSystem) return false;

	JPH::RVec3 joltOrigin(origin.x, origin.y, origin.z);
	JPH::Vec3 joltDir(direction.x * max_distance, direction.y * max_distance, direction.z * max_distance);
	JPH::RRayCast ray(joltOrigin, joltDir);
	JPH::RayCastResult hitResult;

	bool isHit = m_physicsSystem->GetNarrowPhaseQuery().CastRay(
		ray,
		hitResult,
		JPH::BroadPhaseLayerFilter(),
		JPH::ObjectLayerFilter(),
		JPH::BodyFilter()
	);

	if (!isHit) {
		return false;
	}

	outHitPoint = origin + direction * (max_distance * hitResult.mFraction);
	if (outBodyID) {
		*outBodyID = hitResult.mBodyID.GetIndexAndSequenceNumber();
	}
	return true;
}









void PhysicsSystem::set_body_transform(uint32_t bodyID, const glm::mat4& transform)
{
	if (!m_physicsSystem || bodyID == JPH::BodyID::cInvalidBodyID) return;

	JPH::BodyInterface& bodyInterface = m_physicsSystem->GetBodyInterface();
	JPH::BodyID joltBodyID(bodyID);

    const auto pose = DecomposePhysicsTransform(transform);
    if (!pose) return;
    const auto translation = pose->position;
    const auto rotation = pose->rotation;

	// 判断物体状态
	//Determine object state. Static objects must use DontActivate
	JPH::EActivation activation = (bodyInterface.GetMotionType(joltBodyID) == JPH::EMotionType::Static)
		? JPH::EActivation::DontActivate
		: JPH::EActivation::Activate;

	// 将最新的渲染位置同步给刚体
	//Sync the latest render position to the Jolt body
	bodyInterface.SetPositionAndRotation(
		joltBodyID,
		JPH::RVec3(translation.x, translation.y, translation.z),
		toJolt(rotation),
		activation
	);
}
void PhysicsSystem::set_body_scale(uint32_t bodyID, const glm::vec3& newScale, const glm::vec3& pos, const glm::quat& rot) {
	if (!m_physicsSystem || bodyID == JPH::BodyID::cInvalidBodyID) return;

	JPH::BodyInterface& bodyInterface = m_physicsSystem->GetBodyInterface();
	JPH::BodyID joltBodyID(bodyID);

	// 获取当前形状
	// Get the current shape
	JPH::ShapeRefC currentShape = bodyInterface.GetShape(joltBodyID);
	JPH::ShapeRefC baseShape = currentShape;

	if (currentShape->GetSubType() == JPH::EShapeSubType::Scaled) {
		const JPH::ScaledShape* scaledShape = static_cast<const JPH::ScaledShape*>(currentShape.GetPtr());
		baseShape = scaledShape->GetInnerShape();
	}

	// 基于原始 baseShape 创建新的缩放
	// Create a new scaled shape based on the original baseShape
	JPH::ScaledShapeSettings settings(baseShape, JPH::Vec3(newScale.x, newScale.y, newScale.z));
	auto result = settings.Create();

	if (result.IsValid()) {
		JPH::EActivation activation = (bodyInterface.GetMotionType(joltBodyID) == JPH::EMotionType::Static)
			? JPH::EActivation::DontActivate
			: JPH::EActivation::Activate;

		bodyInterface.RemoveBody(joltBodyID);
		bodyInterface.SetShape(joltBodyID, result.Get(), true, JPH::EActivation::DontActivate);

		// 重新加入物理世界时，使用正确的激活状态
		// Re-add to the physics world with the correct activation state
		bodyInterface.AddBody(joltBodyID, activation);

		bodyInterface.SetPositionAndRotation(joltBodyID,
			JPH::RVec3(pos.x, pos.y, pos.z), toJolt(rot), activation);

		m_physicsSystem->OptimizeBroadPhase();
	}
}

// 将以下代码添加到 PhysicsSystem.cpp 末尾

void PhysicsSystem::set_body_damping(uint32_t bodyID, float linearDamping, float angularDamping)
{
	if (!m_physicsSystem || bodyID == JPH::BodyID::cInvalidBodyID) return;

	// 使用写锁安全地获取并修改刚体属性
	JPH::BodyLockWrite lock(m_physicsSystem->GetBodyLockInterface(), JPH::BodyID(bodyID));
	if (lock.Succeeded())
	{
		JPH::Body& body = lock.GetBody();
		if (body.IsDynamic())
		{
			body.GetMotionProperties()->SetLinearDamping(linearDamping);
			body.GetMotionProperties()->SetAngularDamping(angularDamping);
		}
	}
}

void PhysicsSystem::apply_impulse(uint32_t bodyID, const glm::vec3& impulse, const glm::vec3& point)
{
	if (!m_physicsSystem || bodyID == JPH::BodyID::cInvalidBodyID) return;

	JPH::BodyInterface& bodyInterface = m_physicsSystem->GetBodyInterface();
	bodyInterface.AddImpulse(
		JPH::BodyID(bodyID),
		JPH::Vec3(impulse.x, impulse.y, impulse.z),
		JPH::RVec3(point.x, point.y, point.z)
	);
}
//=============================UI System Interactions=============================

//void PhysicsSystem::create_bicycle(uint32_t chassisBodyID) {
//	if (!m_physicsSystem || chassisBodyID == JPH::BodyID::cInvalidBodyID) return;
//
//	m_bicycle = std::make_unique<BicycleState>();
//	m_bicycle->chassisID = JPH::BodyID(chassisBodyID);
//
//
//	JPH::BodyInterface& bi = m_physicsSystem->GetBodyInterface();
//	bi.SetGravityFactor(m_bicycle->chassisID, 1.0f);
//
//	std::cout << "[Bicycle] bicycle created." << std::endl;
//}

} // namespace engine

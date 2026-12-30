#include "Level1.hpp"
#include "../Gameplay/BikersPresentation.hpp"
#include "Projects/Bikers/CourseLighting.hpp"
#include "PortalShardScene.hpp"
#include "../Renderer/RenderSystem.hpp"
#include "../Scene/SceneManager.hpp"
#include "../Physics/PhysicsSystem.hpp"
#include "../Physics/bikeController.hpp"
#include "../Input/InputSystem.hpp"
#include "../Event/EventSystem.hpp"
#include "../UserState/GameplayState.hpp"
#include "../Animation/AnimationSystem.hpp"
#include "../AudioSystem/AudioSystem.hpp"
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <format>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace engine {
	namespace {
		// Freeze the actual road contact once. The saved respawn height has a gameplay-only offset.
		void CheckpointGround(JPH::PhysicsSystem& world, JPH::RVec3 position, float scale,
			glm::vec3& point, glm::vec3& normal) {
			struct RoadFilter final : JPH::BodyFilter {
				bool ShouldCollideLocked(const JPH::Body& body) const override {
					return body.IsStatic() && !body.IsSensor();
				}
			} road;
			JPH::RRayCast ray{position + JPH::Vec3(0, 0.25f * scale, 0), JPH::Vec3(0, -12.0f * scale, 0)};
			JPH::RayCastResult hit;
			if (!world.GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, road)) return;
			JPH::BodyLockRead lock(world.GetBodyLockInterface(), hit.mBodyID);
			if (!lock.Succeeded()) return;
			const auto p = ray.GetPointOnRay(hit.mFraction);
			const auto n = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, p);
			if (n.GetY() < 0.45f) return;
			point = {p.GetX(), p.GetY(), p.GetZ()};
			normal = {n.GetX(), n.GetY(), n.GetZ()};
		}

		constexpr const char* kRespawnPromptUiPath = "Assets/ui/RespawnPrompt.ui.json";
		constexpr const char* kAbilityUnlockUiPath = "Assets/ui/AbilityUnlock.ui.json";
		constexpr const char* kWinUiPath = "Assets/ui/Win.ui.json";
		constexpr float kAbilityUnlockPopupDuration = 3.5f;//弹出获取技能提示持续时间
		constexpr const char* kUnlockJumpIconPath = "Assets/Textures/jumpSkill.png";
		constexpr const char* kUnlockHornIconPath = "Assets/Textures/hornSkill.png";
		constexpr const char* kUnlockRadioIconPath = "Assets/Textures/radioSkill.png";
		constexpr float kDeployPortalWidth = 8.4f;
		constexpr float kDeployPortalHeight = 8.4f;
		constexpr float kDeployPortalExitOffset = 4.0f;
		constexpr float kDeployPortalDistance = 14.0f;
		constexpr float kDeployPortalHoldDuration = kPortalOpeningDuration;
		constexpr float kDeployPortalMinScale = 0.16f;
		constexpr float kDeployPortalVerticalOffset = -0.55f;
		constexpr float kPortalDiscTriggerRadius = 0.56f;
		constexpr float kPortalDiscTriggerCenterY = -0.08f;
		constexpr float kPortalCameraOffset = 2.0f;
		constexpr float kPortalCameraLookDistance = 18.0f;
		constexpr float kPortalPlaneEnterEpsilon = 0.08f;
		constexpr float kPortalPlaneExitEpsilon = 0.02f;
		constexpr float kPortalCollisionSoftMargin = 0.08f;
		constexpr float kPortalExitClearance = cfg::kPortalSurfaceHalfDepth + 0.28f;
		constexpr float kPortalTeleportCooldown = 0.25f;
		constexpr glm::vec3 kRiderLeftFootTarget(0.30f, 0.12f, -0.12f);
		constexpr glm::vec3 kRiderRightFootTarget(-0.30f, -0.10f, 0.17f);

		struct KeyBinding {
			const char* action;
			int key;
		};
		constexpr KeyBinding kBikeKeys[] = {
			{"NextSong", GLFW_KEY_N}, {"Mute", GLFW_KEY_M}, {"Horn", GLFW_KEY_F},
			{"SetCheckpoint", GLFW_KEY_C}, {"ClosePortal", GLFW_KEY_Q},
#ifndef STEER_PLAYER_ONLY
			{"DebugAddFuel", GLFW_KEY_UP}, {"DebugRemoveFuel", GLFW_KEY_DOWN}
#endif
		};

		struct PickupLayout {
			std::array<glm::vec3, 6> fuel;
			glm::vec3 spring, horn, radio, newspaper;
		};

		// Level 1 uses the original course locations for meshes and pickup triggers.
		constexpr PickupLayout kLevelOnePickups{
			{{{60, 21, 70}, {270, 66, 311}, {107, -43, 282},
			  {280, 47, 513}, {-175, -28, 8}, {-54, 28, 71.5f}}},
			{413, 56, 458}, {-127, 25, -72}, {-133.11f, 1.5f, -95.13f}, {-142, 2.25f, -95.13f}
		};
		// Stagger along the sloping asphalt, clear of the kerbs and lamp posts.
		constexpr PickupLayout kLeedsPickups{
			{{{1.8f, -0.26f, 48.75f}, {-0.25f, -0.44f, 51}, {1.8f, -0.35f, 53.25f},
			  {-0.25f, -0.54f, 55.5f}, {1.8f, -0.42f, 57.75f}, {-0.25f, -0.59f, 60}}},
			{-0.25f, -0.24f, 42}, {1.8f, -0.18f, 44.25f}, {-0.25f, -0.63f, 46.5f}, {-1.35f, 0.13f, 62.25f}
		};

		class ScopedFlecsDefer {
		public:
			explicit ScopedFlecsDefer(flecs::world& world)
				: m_world(world) {
				m_world.defer_begin();
			}

			~ScopedFlecsDefer() {
				m_world.defer_end();
			}

			ScopedFlecsDefer(const ScopedFlecsDefer&) = delete;
			ScopedFlecsDefer& operator=(const ScopedFlecsDefer&) = delete;

		private:
			flecs::world& m_world;
		};

		glm::vec3 NormalizeFlat(glm::vec3 value, glm::vec3 fallback = glm::vec3(0.0f, 0.0f, -1.0f)) {
			value.y = 0.0f;
			if (glm::dot(value, value) < 0.0001f) {
				value = fallback;
			}
			return glm::normalize(value);
		}

		glm::vec3 BikeForwardFromYaw(float yaw) {
			return glm::vec3(-std::sin(yaw), 0.0f, -std::cos(yaw));
		}

		float BikeYawFromForward(glm::vec3 forward) {
			forward = NormalizeFlat(forward);
			return std::atan2(-forward.x, -forward.z);
		}

		glm::vec3 CameraFlatForward(const GameplayState* state, glm::vec3 fallback) {
			if (!state) {
				return NormalizeFlat(fallback);
			}
			return NormalizeFlat(
				glm::vec3(state->camera.PlayerCameraState().camera2world * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)),
				fallback);
		}

		float PortalSurfaceYawFromNormal(glm::vec3 normal) {
			normal = NormalizeFlat(normal);
			return std::atan2(normal.x, normal.z);
		}

		float SmoothStep01(float value) {
			value = std::clamp(value, 0.0f, 1.0f);
			return value * value * (3.0f - 2.0f * value);
		}

		glm::mat4 MakeDeployPortalSurface(const glm::vec3& center, glm::vec3 normal, float sizeScale = 1.0f) {
			sizeScale = std::max(sizeScale, 0.01f);
			return glm::translate(glm::mat4(1.0f), center) *
				glm::rotate(glm::mat4(1.0f), PortalSurfaceYawFromNormal(normal), glm::vec3(0.0f, 1.0f, 0.0f)) *
				glm::scale(glm::mat4(1.0f), glm::vec3(kDeployPortalWidth * sizeScale, kDeployPortalHeight * sizeScale, 1.0f));
		}

		glm::vec3 Normalize3(glm::vec3 value, glm::vec3 fallback) {
			if (glm::dot(value, value) < 0.0001f) {
				value = fallback;
			}
			return glm::normalize(value);
		}

		glm::vec3 PortalAxis(const glm::mat4& surface, glm::vec3 localAxis) {
			return Normalize3(glm::vec3(surface * glm::vec4(localAxis, 0.0f)), localAxis);
		}

		glm::mat4 PortalRigidFrame(const glm::mat4& surface) {
			glm::mat4 frame(1.0f);
			frame[0] = glm::vec4(PortalAxis(surface, glm::vec3(1.0f, 0.0f, 0.0f)), 0.0f);
			frame[1] = glm::vec4(PortalAxis(surface, glm::vec3(0.0f, 1.0f, 0.0f)), 0.0f);
			frame[2] = glm::vec4(PortalAxis(surface, glm::vec3(0.0f, 0.0f, 1.0f)), 0.0f);
			frame[3] = glm::vec4(glm::vec3(surface[3]), 1.0f);
			return frame;
		}

		glm::mat4 PortalSpaceMap(const glm::mat4& sourceSurface, const glm::mat4& destinationSurface) {
			constexpr float kPi = 3.14159265358979323846f;
			return PortalRigidFrame(destinationSurface) *
				glm::rotate(glm::mat4(1.0f), kPi, glm::vec3(0.0f, 1.0f, 0.0f)) *
				glm::inverse(PortalRigidFrame(sourceSurface));
		}

		glm::vec3 TransformPoint(const glm::mat4& transform, glm::vec3 point) {
			return glm::vec3(transform * glm::vec4(point, 1.0f));
		}

		glm::vec3 TransformVector(const glm::mat4& transform, glm::vec3 vector) {
			return glm::vec3(transform * glm::vec4(vector, 0.0f));
		}
	}

	level::level() = default;
	level::level(glm::vec3 spawn, float yawRadians, float bikeScale)
		: m_externalTerrain(true), m_initialSpawnPos(spawn), m_initialSpawnYaw(yawRadians),
		  m_bikeScale(bikeScale) {
		if (!std::isfinite(bikeScale) || bikeScale <= 0.0f)
			throw std::invalid_argument("Bike scale must be positive and finite.");
	}
	level::~level() = default;

	void level::OnParticleGroupRemoved(size_t particleIndex) {
		const size_t noParticle = static_cast<size_t>(-1);
		if (particleIndex == noParticle || m_rocketFlameParticleIndex == noParticle) return;
		if (m_rocketFlameParticleIndex == particleIndex) {
			m_rocketFlameParticleIndex = noParticle;
		}
		else if (m_rocketFlameParticleIndex > particleIndex) {
			--m_rocketFlameParticleIndex;
		}
	}

	RuntimeUiController* level::GetRuntimeUiController() const {
		return m_render ? m_render->GetRuntimeUiController() : nullptr;
	}

	void level::RefreshAbilityHintUi() const {
		if (!mState) {
			return;
		}

		if (RuntimeUiController* ui = GetRuntimeUiController()) {
			const bool showJumpHint = mState->preferences.showHints && mState->player.State().jumpEnabled;
			const bool showHornHint = mState->preferences.showHints && mState->player.State().hornEnabled;
			const bool showRadioHint = mState->preferences.showHints && mState->player.State().radioEnabled;
			ui->SetElementVisible("Assets/ui/HUD.ui.json", "JumpIcon", showJumpHint);
			ui->SetElementVisible("Assets/ui/HUD.ui.json", "HornIcon", showHornHint);
			ui->SetElementVisible("Assets/ui/HUD.ui.json", "RadioIcon", showRadioHint);
		}
	}

	void level::ShowAbilityUnlockPopup(std::string_view abilityName) {
		if (RuntimeUiController* ui = GetRuntimeUiController()) {
			RuntimeUiImageOptions iconOptions;
			iconOptions.preserveAspectRatio = true;

			if (abilityName == "Jump Unlocked") {
				iconOptions.imagePath = kUnlockJumpIconPath;
			}
			else if (abilityName == "Horn Unlocked") {
				iconOptions.imagePath = kUnlockHornIconPath;
			}
			else if (abilityName == "Radio Controls") {
				iconOptions.imagePath = kUnlockRadioIconPath;
			}

			if (iconOptions.imagePath.has_value()) {
				ui->SetImage(kAbilityUnlockUiPath, "image", iconOptions);
			}
			ui->SetElementVisible(kAbilityUnlockUiPath, "image", true);


		}

		AddWidget(kAbilityUnlockUiPath);
		m_abilityUnlockPopupVisible = true;
		m_abilityUnlockPopupTimer = kAbilityUnlockPopupDuration;
	}

	void level::HideAbilityUnlockPopup() {
		if (RuntimeUiController* ui = GetRuntimeUiController()) {
			ui->SetElementVisible(kAbilityUnlockUiPath, "image", false);
		}

		RemoveWidget(kAbilityUnlockUiPath);
		m_abilityUnlockPopupVisible = false;
		m_abilityUnlockPopupTimer = 0.0f;
	}

	void level::ReleaseRocketCamera(bool freezeVictoryPose) {
		const bool wasActive = m_rocketCameraActive;
		m_rocketCameraActive = false;
		m_rocket2Launching = false;
		if (!mState) return;
		const glm::mat4 finalPose = mState->camera.State().camera2world;
		mState->camera.EndCinematic();
		mState->player.SetControlEnabled(true);
		if (freezeVictoryPose && wasActive) {
			// Keep the final launch shot while the victory screen stops simulation.
			mState->camera.CancelPortal();
			mState->camera.RequestFree();
			mState->camera.SetFreeTransform(finalPose);
		}
	}

	void level::ShowWinScreen() {
		if (!mState || m_winUiVisible) {
			return;
		}

		if (!mState->gameFlow.Request(GameFlowCommand::Victory)) {
			return;
		}

		ReleaseRocketCamera(true);

		if (RuntimeUiController* ui = GetRuntimeUiController()) {
			ui->RemoveWidgetFromViewPort(kRespawnPromptUiPath);
			// Win becomes visible after the next frame commits Victory.
			ui->PreloadWidget(kWinUiPath);
			ui->SetText(
				kWinUiPath,
				"DeadCount",
				RuntimeUiTextOptions{
					.text = std::to_string(mState->player.State().deathCount)
				});
		}

		m_winUiVisible = true;
	}

	void level::HideWinScreen() {
		RemoveWidget(kWinUiPath);
		m_winUiVisible = false;
		m_winUiDelayTimer = -1.0f;
	}

	void level::Init(RenderSystem* render, SceneManager* scene, PhysicsSystem* physics, InputSystem* input, EventSystem* eventSys, GameplayState* state, AnimationSystem* anima, AudioSystem* audio) {
		if (!render || !scene || !physics || !input || !eventSys || !state || !audio)
			throw std::invalid_argument("Bikers requires a complete runtime world.");
		InitBase(render);
		m_render = render;
		if (m_render) m_render->SetGameContentUiEnabled(true);
		m_rocketFlameParticleIndex = static_cast<size_t>(-1);
		m_scene = scene;
		m_physics = physics;
		m_input = input;
		m_event = eventSys;
		mState = state;
		m_anima = anima;
		m_audio = audio;
		m_respawnPromptVisible = false;
		m_abilityUnlockPopupVisible = false;
		m_abilityUnlockPopupTimer = 0.0f;
		m_winUiVisible = false;
		m_winUiDelayTimer = -1.0f;
		m_previousAliveState = mState ? mState->player.State().isAlive : true;

		RemoveWidget(kRespawnPromptUiPath);
		RemoveWidget(kAbilityUnlockUiPath);
		RemoveWidget(kWinUiPath);
		// The first Leeds pickups sit on the approach to the first gate.
		// Resolve their hidden textures here, before a live frame has to wait
		// for PNG decoding and an upload on the graphics queue.
		if (m_externalTerrain) {
			for (const char* path : {"Assets/Textures/controlJump.png", "Assets/Textures/controlHorn.png",
				"Assets/Textures/controlSound.png", kUnlockJumpIconPath, kUnlockHornIconPath, kUnlockRadioIconPath})
				m_render->GetContentBrowserThumbnail(path);
		}
		RefreshAbilityHintUi();
		m_deployHoldTimer = 0.0f;
		m_deployConsumedUntilRelease = false;
		PrepareGameplay();
		if (!m_externalTerrain) LoadLevelOneTerrain();
		InitBike();
		if (!m_externalTerrain) PopulateLevelOne();
		PopulatePickups();
	}

	void level::PrepareGameplay() {
		m_checkpointCooldown = 0.0f;
		m_radioInputCooldown = 0.0f;
		m_deployPortalCharging = false;
		m_deployPortalEntryFloorCenter = glm::vec3(0.0f);
		m_deployPortalEntryNormal = glm::vec3(0.0f, 0.0f, 1.0f);
		m_deployPortalCheckpointBodyPos = glm::vec3(0.0f);
		m_deployPortalCheckpointForward = glm::vec3(0.0f, 0.0f, -1.0f);
		m_portals = {};
		m_portalPairCooldown = 0.0f;
		ResetPortalCameraState();
		if (m_render) {
			m_render->DisablePortalPreview();
			m_render->ClearCheckpointReplica();
		}

		m_audio->LoadSound("NextSong", "Assets/Sounds/Button.mp3");
		m_audio->SetVolume("NextSong", 0.7f);
		// The editor and its Play world share an input system.
		m_input->UnmapKeyboardAction("MoveForward", GLFW_KEY_UP);
		m_input->UnmapKeyboardAction("MoveBackward", GLFW_KEY_DOWN);
		for (const auto& binding : kBikeKeys) {
			m_input->UnmapKeyboardAction(binding.action, binding.key);
			m_input->MapKeyboardAction(binding.action, binding.key);
		}

		m_audio->LoadSound("Jump", "Assets/Sounds/jump_effect.mp3");
		m_audio->LoadSound("SpringJump", "Assets/Sounds/spring.mp3");
		m_audio->LoadSound("PortalWarp", "Assets/Sounds/deepBass.mp3");
		m_audio->LoadSound("res", "Assets/Sounds/respawn.mp3");
		m_audio->LoadSound("PortalPlaced", "Assets/Sounds/portalPlace.mp3");
		m_audio->LoadSound("PortalPlacing1", "Assets/Sounds/portalPlacing1.mp3");
		m_audio->LoadSound("PortalPlacing2", "Assets/Sounds/portalPlacing2.mp3");
		m_audio->SetVolume("SpringJump", 1.5f);
		m_audio->SetVolume("PortalWarp", 0.8f);
		m_audio->SetVolume("PortalPlaced", 1.2f);
		m_audio->SetVolume("PortalPlacing1", 0.9f);
		m_audio->SetVolume("PortalPlacing2", 0.6f);
	}

	void level::LoadLevelOneTerrain() {
		// Keep the existing scale on the parts so their local snapshot transforms
		// and collision meshes stay aligned under the new identity parent.
		auto terrain = m_scene->get_world().entity("Level1Terrain")
			.set<LocalTransform>({glm::mat4(1.0f)})
			.set<WorldTransform>({glm::mat4(1.0f)})
			.set<EntityStatus>({true, false})
			.set<SceneEntityIdentity>({NewSceneIdentity()});
		{
			auto scope = terrain.scope();
			m_scene->LoadModel(m_render, "Assets/Models/Level.glb", ModelPhysicsType::Static, 0.0f,
				glm::scale(glm::mat4(1.0f), glm::vec3(2.0f)));
		}
		// Remove both stray cubes and their colliders after import so later
		// model parts retain the numbered names used by Main.snapshot.json.
		for (const char* name : {"立方体.001_321", "立方体.002_322"})
			m_scene->DestroyEntity(terrain.lookup(name));

		// rocket stand and rocket at (225.92, 99.24, -291.96)
		// Collect ALL mesh entities created by this load (before/after diff),
		// so every part animates together on launch regardless of mesh index order.
		{
			// Snapshot entity IDs already in the world before loading
			std::unordered_set<uint64_t> existingIds;
			m_scene->get_world().query<const MeshComponent>()
				.each([&](flecs::entity e, const MeshComponent&) {
					existingIds.insert(e.id());
				});

			m_scene->LoadModel(
				m_render, "Assets/Models/rocket2.glb",
				engine::ModelPhysicsType::Static, 0.0f,
				glm::translate(glm::mat4(1.0f), m_rocket2Center), engine::RenderLayer::Emissive);

			// Collect only entities that appeared after the load
			m_scene->get_world().query<const MeshComponent>()
				.each([&](flecs::entity e, const MeshComponent&) {
					if (existingIds.find(e.id()) == existingIds.end())
						m_rocket2Entities.push_back(e);
				});
		}
	}

	void level::FollowBike() {
		auto& camera = mState->camera;
		camera.RequestFollow();
		camera.SetOrbit(mState->player.State().bikeYaw, camera.State().Pitch, camera.State().Distance, true);
		camera.RefreshFollowPreview(mState->player.State());
	}

	void level::InitBike() {
		// Keep the compound sub-shapes in bike-local axes. Rotating the import
		// would bake yaw into each hull as well as the Jolt body.
		const auto spawn = glm::translate(glm::mat4(1.0f), m_initialSpawnPos);
		const auto bikeSpawn = glm::scale(spawn, glm::vec3(m_bikeScale));
		const float bodyYaw = m_initialSpawnYaw + glm::pi<float>(); // bike mesh faces +Z
		const auto bodyPose = glm::rotate(spawn, bodyYaw, glm::vec3(0, 1, 0));
		const auto riderSpawn = m_externalTerrain
			? glm::scale(bodyPose, glm::vec3(m_bikeScale))
			: glm::translate(glm::mat4(1.0f), glm::vec3(218.83f, 91.0f, -197.74f));
		auto charEntity = m_render->load_animated_model("Assets/Models/character.glb", riderSpawn);
		m_bikeEntity = m_scene->LoadModel(m_render, "Assets/Models/tbikeWithAnchor.glb",
			engine::ModelPhysicsType::CustomC, 90.0f, bikeSpawn);
		const auto bikeEntity = m_bikeEntity;
		const uint32_t bikeBodyID = GetBikeBodyID();
		auto* physicsWorld = m_physics->GetJoltSystem();
		if (!physicsWorld || bikeBodyID == JPH::BodyID::cInvalidBodyID ||
			!physicsWorld->GetBodyInterface().IsAdded(JPH::BodyID(bikeBodyID)))
			throw std::runtime_error("Unable to create the Bikers player body.");

		if (m_externalTerrain) {
			physicsWorld->GetBodyInterface().SetRotation(JPH::BodyID(bikeBodyID),
				JPH::Quat::sRotation(JPH::Vec3::sAxisY(), bodyYaw), JPH::EActivation::Activate);
		}
		CreatePortalShardEffect(m_scene->get_world(), "PortalShardEffect", bikeSpawn);

		m_bikeController = std::make_unique<BikeController>(physicsWorld, m_input, &mState->player);
		m_bikeController->SetAudioSystem(m_audio);
		m_bikeController->Init(bikeBodyID, m_bikeScale);
		if (m_externalTerrain) {
			auto& camera = mState->camera;
			// Keep a manual lens only when the scene explicitly opts out of automatic FOV.
			if (camera.State().mode == CameraMode::Free && !camera.State().automaticFov)
				camera.UseAutomaticFov(false);
			FollowBike();
		}

		glm::mat4 localLightOffset = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.7f, 1.7f));
		flecs::entity headlight = m_scene->create_light_entity("headlight", engine::LightType::Spot, glm::vec3(1.0f, 0.95f, 0.85f), 15.0f, localLightOffset, 40.0f, glm::vec3(0.0f, 0, 1.0f), 15.0f, 25.0f);
		flecs::entity playerLight = m_scene->create_light_entity("playerLight", engine::LightType::Point, glm::vec3(1.0f, 1.0f, 1.0f), 1.0f, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f)), 20.0f, glm::vec3(0, -1, 0), 0, 0, m_bikeEntity);
		playerLight.get_mut<engine::LightComponent>().specularMultiplier = 0.0f;
		// The fill sits between the rider's legs. Keep walls and other actors as blockers.
		playerLight.set<LocalShadowExclusion>({m_bikeEntity.id(), bikeBodyID});
		headlight.child_of(m_bikeEntity);

		glm::mat4 bikeAnchorWorld = glm::mat4(0.0f); // sentinel: [3][3]==0 means anchor not found

		{
			// --- Find specific bike-part entities by name substring ---
			// Names are GLTF node name + "_N" counter suffix set by load_C_model.
			flecs::entity handleLEntity;  // handle_left_4  �C left handlebar grip
			flecs::entity handleREntity;  // handle_right_5 �C right handlebar grip
			flecs::entity pedalLEntity;   // pedal_left_8   �C left pedal plate
			flecs::entity pedalREntity;   // pedal_right_9  �C right pedal plate
			m_scene->get_world().query<CompoundParent>()
				.each([&](flecs::entity e, CompoundParent& part) {
				if (part.bodyID != bikeBodyID) return;
				if (m_externalTerrain) {
					// The compound offsets already contain the import scale.
					const glm::mat4 transform = bodyPose * part.localOffset;
					e.get_mut<LocalTransform>().matrix = transform;
					e.get_mut<WorldTransform>().matrix = transform;
				}
				const char* n = e.name();
				if (!n) return;
				if (!handleLEntity.is_valid() && strstr(n, "handle_left_4"))  handleLEntity = e;
				if (!handleREntity.is_valid() && strstr(n, "handle_right_5")) handleREntity = e;
				if (!pedalLEntity.is_valid() && strstr(n, "pedal_left_8"))   pedalLEntity = e;
				if (!pedalREntity.is_valid() && strstr(n, "pedal_right_9"))  pedalREntity = e;
					});

			printf("[App] Bike parts found - handleL:%d handleR:%d pedalL:%d pedalR:%d\n",
				handleLEntity.is_valid(), handleREntity.is_valid(),
				pedalLEntity.is_valid(), pedalREntity.is_valid());

			if (charEntity.is_valid() && bikeEntity.is_valid()) {
				// Names in the rider skeleton (Mixamo rig):
				//   Arms:  LeftArm / LeftForeArm / LeftHand
				//          RightArm / RightForeArm / RightHand
				//   Legs:  LeftUpLeg / LeftLeg / LeftFoot
				//          RightUpLeg / RightLeg / RightFoot

				// --- Seat offset: character root placed at the "Anchor" node in bike-local space ---
				// bikeAnchorWorld[3][3] == 1 means the Anchor node was found in the GLB.
				// We strip scale from the bike's initial world transform (matching what load_C_model
				// does when it sets up the physics body) then express the anchor in body-local space.
				glm::mat4 seatOffset;
				bool anchorFound = (bikeAnchorWorld[3][3] == 1.0f);
				printf("[App] Anchor node %s, world pos (%.3f, %.3f, %.3f)\n",
					anchorFound ? "FOUND" : "NOT FOUND",
					bikeAnchorWorld[3][0], bikeAnchorWorld[3][1], bikeAnchorWorld[3][2]);
				if (anchorFound) {
					glm::mat4 bikeMat = bikeEntity.get<LocalTransform>().matrix;
					glm::vec3 s, t, skew; glm::quat r; glm::vec4 persp;
					glm::decompose(bikeMat, s, r, t, skew, persp);
					glm::mat4 bodyTR = glm::translate(glm::mat4(1.0f), t)
						* glm::mat4_cast(glm::normalize(r));
					seatOffset = glm::inverse(bodyTR) * bikeAnchorWorld
						* glm::scale(glm::mat4(1.0f), glm::vec3(2.1f));
				}
				else {
					seatOffset = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.7f, 0.0f))
						* glm::scale(glm::mat4(1.0f), glm::vec3(2.1f));
				}

				// --- Build shared IK chains (Mixamo bone names) ---
				RiderIKComponent rik;
				rik.bikeEntityId = bikeEntity.id();
				rik.leanAngleDeg = 35.0f; // torso forward lean in degrees

				// handle positions in bike-local space (from startup log):
				//   handle_left  = (+0.430, +1.265, +0.817)
				//   handle_right = (-0.424, +1.265, +0.817)
				// Pole: elbow should point outward and slightly downward for a natural grip.

				// Left hand �� handle_left_4
				{
					IKChainConfig c;
					c.rootBone = "LeftArm";
					c.midBone = "LeftForeArm";
					c.endBone = "LeftHand";
					c.targetEntityId = handleLEntity.is_valid() ? handleLEntity.id() : 0;
					c.localTargetOffset = glm::vec3(0.0f, 0.06f, 0.0f);     // grip slightly above entity origin
					c.localBikeTarget = glm::vec3(0.43f, 1.35f, 0.817f);  // exact handle pos (raised)
					c.localBikePole = glm::vec3(0.80f, 0.60f, 0.30f);   // elbow out-left & down
					c.enabled = true;
					rik.chains.push_back(c);
				}

				// Right hand �� handle_right_5
				{
					IKChainConfig c;
					c.rootBone = "RightArm";
					c.midBone = "RightForeArm";
					c.endBone = "RightHand";
					c.targetEntityId = handleREntity.is_valid() ? handleREntity.id() : 0;
					c.localTargetOffset = glm::vec3(0.0f, 0.06f, 0.0f);      // grip slightly above entity origin
					c.localBikeTarget = glm::vec3(-0.424f, 1.35f, 0.817f); // exact handle pos (raised)
					c.localBikePole = glm::vec3(-0.80f, 0.60f, 0.30f);   // elbow out-right & down
					c.enabled = true;
					rik.chains.push_back(c);
				}

				// Left foot �� pedal_left_8  (pedal_left bike-local �� +0.30, 0.01, -0.12)
				{
					IKChainConfig c;
					c.rootBone = "LeftUpLeg";
					c.midBone = "LeftLeg";
					c.endBone = "LeftFoot";
					c.targetEntityId = pedalLEntity.is_valid() ? pedalLEntity.id() : 0;
					c.localTargetOffset = glm::vec3(0.0f, 0.06f, 0.0f);    // foot slightly above pedal center
					c.localBikeTarget = kRiderLeftFootTarget;
					c.localBikePole = glm::vec3(0.45f, 0.2f, 0.40f);  // knee out-left
					c.enabled = true;
					rik.chains.push_back(c);
				}

				// Right foot �� pedal_right_9  (pedal_right bike-local �� -0.30, -0.29, +0.17)
				{
					IKChainConfig c;
					c.rootBone = "RightUpLeg";
					c.midBone = "RightLeg";
					c.endBone = "RightFoot";
					c.targetEntityId = pedalREntity.is_valid() ? pedalREntity.id() : 0;
					c.localTargetOffset = glm::vec3(0.0f, 0.06f, 0.0f);     // foot slightly above pedal center
					c.localBikeTarget = kRiderRightFootTarget;
					c.localBikePole = glm::vec3(-0.45f, 0.2f, 0.40f);  // knee out-right
					c.enabled = true;
					rik.chains.push_back(c);
				}

				// One IK solver per rider, one placement binding per mesh part.
				const auto rider = charEntity.get<SkinComponent>().instance;
				charEntity.set<RiderIKComponent>(rik);
				auto& world = m_scene->get_world();
				world.defer_begin();
				world.query<const SkinComponent>().each([&](flecs::entity e, const SkinComponent& skin) {
					if (skin.instance == rider) e.set<RiderBinding>({bikeEntity.id(), seatOffset});
				});
				world.defer_end();

				printf("[App] Rider bound (2 mesh parts) -> bike '%s'\n",
					bikeEntity.name() ? bikeEntity.name() : "?");
			}
			else {
				printf("[App] Warning: rider bind failed (char=%d bike=%d)\n",
					charEntity.is_valid(), bikeEntity.is_valid());
			}
		}

		{
			const std::string bikeBodyIDStr = std::to_string(bikeBodyID);

			m_event->Subscribe(EventType::Collision, [this, bikeBodyIDStr](Event& e) {
				auto& col = static_cast<CollisionEvent&>(e);
				if (col.GetEntityA() != bikeBodyIDStr && col.GetEntityB() != bikeBodyIDStr) return;
				if (mState->gameFlow.State() == GameFlowState::GameOver) return; // already dead, ignore further events

				// --- Physics-based impact thresholds (SI units: m/s) ---
				// 36 km/h = 10.0 m/s -> ignore bumps below this
				// 100 km/h = 27.78 m/s -> fatal only on a hard frontal hit
				constexpr float kLightHitSpeed = 10.0f;
				constexpr float kFatalSpeed = 27.78f;
				constexpr float kStepForgivenessSpeed = 41.67f; // 150 km/h: still allow wheel/step bumps below this
				constexpr float kStepNormalYThreshold = 0.25f;
				constexpr float kWallNormalYThreshold = 0.18f;
				constexpr float kWallFatalSpeed = 22.0f; // ~80 km/h: vertical head-on wall hits should be lethal
				constexpr float kWallFrontalThreshold = 0.72f;
				constexpr float kLowContactHeight = 0.75f;
				// normalAlignment: fraction of total bike speed directed into the surface
				//   ~1.0 = head-on (perpendicular), ~0.0 = pure side-scrape (tangential)
				constexpr float kScrapeThreshold = 0.65f; // below this -> side scrape, no damage
				constexpr float kFrontalThreshold = 0.80f; // above this -> counts as frontal for fatal

				float impactSpeed = col.GetRelativeSpeed(); // approach speed along normal (m/s)
				float bikeSpeed = mState->player.State().bikeSpeed;     // horizontal speed (m/s)

				// Normalised alignment: how much of the bike's speed is directed into the wall
				float normalAlignment = (bikeSpeed > 0.5f * m_bikeScale)
					? glm::clamp(impactSpeed / bikeSpeed, 0.0f, 1.0f)
					: 0.0f;

				if (impactSpeed < kLightHitSpeed * m_bikeScale) return; // too slow, no effect

				if (normalAlignment < kScrapeThreshold) {
					// Side scrape: tangential contact, no damage
					printf("[Collision] Side scrape ignored: speed=%.2f m/s align=%.2f\n",
						impactSpeed, normalAlignment);
					return;
				}

				const glm::vec3 contactNormal = col.GetContactNormal();
				const float normalLenSq = glm::dot(contactNormal, contactNormal);
				const glm::vec3 contactNormalN =
					normalLenSq > 0.0001f ? glm::normalize(contactNormal) : glm::vec3(0.0f, 1.0f, 0.0f);
				const float normalAbsY = std::abs(contactNormalN.y);
				const bool stepLikeNormal =
					normalLenSq > 0.0001f &&
					normalAbsY > kStepNormalYThreshold;
				const bool wallLikeNormal =
					normalLenSq > 0.0001f &&
					normalAbsY < kWallNormalYThreshold;

				bool lowBikeContact = false;
				const uint32_t currentBikeBodyID = GetBikeBodyID();
				if (col.HasContactPoint() &&
					currentBikeBodyID != JPH::BodyID::cInvalidBodyID &&
					m_physics) {
					JPH::BodyID bikeId(currentBikeBodyID);
					if (JPH::PhysicsSystem* jolt = m_physics->GetJoltSystem()) {
						JPH::BodyInterface& bi = jolt->GetBodyInterface();
						if (bi.IsAdded(bikeId)) {
							const JPH::RVec3 bikePos = bi.GetPosition(bikeId);
							const float contactHeight = col.GetContactPoint().y - static_cast<float>(bikePos.GetY());
							lowBikeContact = contactHeight < kLowContactHeight * m_bikeScale;
						}
					}
				}

				auto killFromCollision = [&]() {
					if (!mState->player.Die()) return;

					m_audio->LoadSound("wasted", "Assets/Sounds/wasted.mp3");
					m_audio->SetVolume("wasted", 1.5f);
					m_audio->PlayOneShot("wasted");
					mState->camera.CancelPortal();
					mState->camera.RequestFree();
				};

				const bool hardFrontalWallImpact =
					wallLikeNormal &&
					impactSpeed >= kWallFatalSpeed * m_bikeScale &&
					normalAlignment >= kWallFrontalThreshold;
				if (hardFrontalWallImpact) {
					killFromCollision();
					printf("[Collision] FATAL WALL: speed=%.2f m/s align=%.2f normalY=%.2f low=%d | %s vs %s\n",
						impactSpeed, normalAlignment, contactNormalN.y, lowBikeContact ? 1 : 0,
						col.GetEntityA().c_str(), col.GetEntityB().c_str());
					return;
				}

				if ((stepLikeNormal || lowBikeContact) && impactSpeed < kStepForgivenessSpeed * m_bikeScale) {
					printf("[Collision] Step/low contact ignored: speed=%.2f m/s align=%.2f normalY=%.2f\n",
						impactSpeed, normalAlignment, contactNormalN.y);
					return;
				}

				if (impactSpeed >= kFatalSpeed * m_bikeScale && normalAlignment >= kFrontalThreshold) {
					// Fatal frontal collision -> game over
					killFromCollision();
					printf("[Collision] FATAL: speed=%.2f m/s align=%.2f | %s vs %s\n",
						impactSpeed, normalAlignment,
						col.GetEntityA().c_str(), col.GetEntityB().c_str());
				}
				});
		}
	}

	void level::PopulateLevelOne() {
		// light source 
		glm::mat4 emissivecubeSpawnPos = glm::translate(glm::mat4(1.0f), glm::vec3(60.0f, 3.0f, 200.0f));
		flecs::entity emCubeEntity = m_scene->LoadModel(m_render, "Assets/DELETE_LATER/em1.gltf", engine::ModelPhysicsType::Dynamic, 0.01f, emissivecubeSpawnPos, engine::RenderLayer::Emissive);

		flecs::entity emc = m_scene->create_light_entity("emCubeLight", engine::LightType::Point, glm::vec3(1.0f, 1.0f, 1.0f), 8.0f, glm::mat4(1.0f), 10.0f, glm::vec3(0, -1, 0), 0, 0, emCubeEntity);
		emc.get_mut<engine::LightComponent>().specularMultiplier = 0.0f;

		glm::vec3 sunDir = glm::normalize(glm::vec3(-0.5f, 1.0f, -0.3f));
		m_scene->create_light_entity("MainSun", engine::LightType::Directional, glm::vec3(1.2f, 0.95f, 0.8f),
            2.5f, glm::mat4(1), 0, -sunDir);

		// 5. ���ô����� (Trigger)
		m_render->AddParticleGroup();
		auto& triggerParticles = m_render->GetParticles();
		size_t triggerParticleIndex = triggerParticles.size() - 1;
		triggerParticles[triggerParticleIndex]->config.emitterPos = glm::vec3(50.0f, 1.0f, 20.0f);
		triggerParticles[triggerParticleIndex]->config.isVisible = false;

		size_t triggerBox01 = Triggers().AddBoxTrigger(
			glm::vec3(50.0f, 1.0f, 20.0f), glm::vec3(2.0f, 2.0f, 2.0f), triggerParticleIndex, glm::vec3(1.0f, 0.0f, 0.0f), glm::mat4(1.0f), true, false);

		Triggers().SetTriggerCallbacks(triggerBox01,
			[]() { GameScene::Log("trigger box triggered!!\n"); },
			[]() { GameScene::Log("trigger box exited!!\n"); }
		);

		m_scene->print_all_entities();

		{
			const glm::vec3 kCheckpointPos   = glm::vec3(374.91f, 77.54f, 296.48f);
			const float     kCheckpointRadius = 19.80f;

			size_t checkpointTrigger = Triggers().AddSphereTrigger(
				kCheckpointPos,
				kCheckpointRadius,
				/*particleIndex=*/static_cast<size_t>(-1),
				/*color=*/glm::vec3(0.0f, 1.0f, 0.0f),
				/*isVisible=*/false,
				/*oneShot=*/false
			);
			Triggers().SetTriggerCallbacks(checkpointTrigger,
				[this, kCheckpointPos]() {
					if (m_render) m_render->ClearCheckpointReplica();
					m_checkpointPos = kCheckpointPos;
					m_checkpointYaw = 0.0f;
					m_hasCheckpoint = true;
					printf("[Checkpoint] Respawn point updated to (%.2f, %.2f, %.2f)\n",
						kCheckpointPos.x, kCheckpointPos.y, kCheckpointPos.z);
				},
				[]() {}
			);
		}


		{
			const glm::vec3 kClearCheckpointPos    = glm::vec3(402.77f, -33.045f, 278.87f);
			const float     kClearCheckpointRadius = 10.0f;

			size_t clearCheckpointTrigger = Triggers().AddSphereTrigger(
				kClearCheckpointPos,
				kClearCheckpointRadius,
				/*particleIndex=*/static_cast<size_t>(-1),
				/*color=*/glm::vec3(1.0f, 1.0f, 0.0f),
				/*isVisible=*/false,
				/*oneShot=*/false
			);
			Triggers().SetTriggerCallbacks(clearCheckpointTrigger,
				[this]() {
					if (m_render) m_render->ClearCheckpointReplica();
					m_hasCheckpoint = false;
					printf("[Checkpoint] Respawn reset to in-place\n");
				},
				[]() {}
			);
		}

		// =========================================================
		// Rocket launch trigger at (232.94, 86.11, -222.40)
		// No separate pickup model — avoids GLTF node name collision with rocket2.
		// Trigger is invisible; when entered, rocket2 spins and ascends.
		// =========================================================
		{
			constexpr glm::vec3 kRocketTriggerPos = glm::vec3(226.0f, 87.0f, -25.0f);

			size_t rocketLaunchTrigger = Triggers().AddSphereTrigger(
				kRocketTriggerPos,
				/*radius=*/5.0f,
				/*particleIndex=*/static_cast<size_t>(-1),
				/*color=*/glm::vec3(1.0f, 0.4f, 0.0f),
				/*isVisible=*/false,
				/*oneShot=*/true
			);
			Triggers().SetTriggerCallbacks(rocketLaunchTrigger,
				[this]() {
					ScopedFlecsDefer defer(m_scene->get_world());
					if (!m_rocket2Entities.empty()) {
						m_rocket2Launching   = true;
						m_rocket2LaunchTimer = 0.0f;
						// Show flame particles when launch begins
						if (m_rocketFlameParticleIndex != static_cast<size_t>(-1)) {
							auto& particles = m_render->GetParticles();
							if (m_rocketFlameParticleIndex < particles.size())
								particles[m_rocketFlameParticleIndex]->config.isVisible = true;
						}
						printf("[Trigger] Rocket2 launch initiated! (%zu parts)\n", m_rocket2Entities.size());
					}
					// Hide bike and character
					if (m_bikeEntity.is_valid())
						m_bikeEntity.set<EntityStatus>({ false, false });
					m_scene->get_world().query<const RiderBinding>()
						.each([&](flecs::entity e, const RiderBinding& binding) {
							if (binding.bikeEntityId == m_bikeEntity.id()) e.set<EntityStatus>({ false, false });
						});
					// Switch to rocket-follow camera
					m_rocketCameraActive = true;
					if (mState) {
						mState->player.SetControlEnabled(false);
						mState->camera.BeginCinematic();
					}

					// 停止所有正在播放的声音
					if (m_bgMusicPlaying && !m_radioSongs.empty())
						m_audio->Stop(m_radioSongs[m_currentSongIndex]);
					m_audio->Stop("Broadcast");
					m_audio->Stop("RadioBuzz");
					m_audio->Stop("RadioBuzz1");
					m_bgMusicPlaying = false;
					m_radioBgMusicDelay   = -1.0f;
					m_radioBroadcastDelay = -1.0f;
					m_audio->LoadSound("RocketLaunch", "Assets/Sounds/rocket_launch.mp3");
					m_audio->PlayOneShot("RocketLaunch");
					m_winUiDelayTimer = 20.0f;//发射后延迟20秒显示win界面
					m_winUiVisible = false;
					Log("[Trigger] Rocket launched!\n");
					Toast("Rocket launched!");
				},
				nullptr
			);

			// Rocket flame particles — hidden until launch, emitting downward (-Y)
			m_render->AddParticleGroup(13000);
			auto& flameParticles = m_render->GetParticles();
			m_rocketFlameParticleIndex = flameParticles.size() - 1;
			auto& flameCfg = flameParticles[m_rocketFlameParticleIndex]->config;
			flameCfg.textureDescriptor = m_render->GetParticleTextureDescriptor(cfg::RocketFlameTexture);
			flameCfg.useTexture = 1;
			flameCfg.animateAtlas = true;
			flameCfg.atlasCols = 8;
			flameCfg.atlasRows = 8;
			flameCfg.isVisible = true;
			flameCfg.emitterPos = m_rocket2Center + glm::vec3(0.0f, 23.0f, 0.0f);
			flameCfg.emitDir = glm::vec3(0.0f, -1.0f, 0.0f); // 向下喷射
			flameCfg.gravity = glm::vec3(0.0f, -150.0f, 0.0f);
			flameCfg.speedMin = 15.581f;
			flameCfg.speedMax = 19.4f;
			flameCfg.lifeMin = 1.084f;
			flameCfg.lifeMax = 2.f;
			flameCfg.sizeMin = 923.0f;
			flameCfg.sizeMax = 1000.0f;
			flameCfg.coneSpread = 80.27f;
			flameCfg.startColor = glm::vec4(1.0f, 0.0f, 0.0f, 250.0f / 255.0f);
			flameCfg.endColor = glm::vec4(1.0f, 60.0f / 255.0f, 0.0f, 53.0f / 255.0f);
			flameCfg.startSizeScale = 6.0f;
			flameCfg.endSizeScale = 10.0f;
			flameCfg.sphereRadius = 2.2f;
			flameParticles[m_rocketFlameParticleIndex]->setEmitterShape(EmitterShape::Cone);
		}
	}

	void level::PopulatePickups() {
		const auto& layout = m_externalTerrain ? kLeedsPickups : kLevelOnePickups;
		const float pickupRadius = 2.5f * m_bikeScale;
		// Mesh slots can be shared across imports. Only touch parts from
		// this import, including all the pieces of the drive-through radio.
		const auto loadPickup = [&](const char* path, const glm::mat4& transform,
			RenderLayer layer = RenderLayer::Default, std::vector<flecs::entity>* visibleParts = nullptr) {
			const auto first = m_scene->LoadModel(m_render, path, ModelPhysicsType::Static, 0.0f, transform, layer);
			if (!first.is_valid() || !first.has<ModelPartSource>())
				throw std::runtime_error(std::string("Cannot load Bikers pickup: ") + path);
			const auto instance = first.get<ModelPartSource>().instance;
			auto& world = m_scene->get_world();
			ScopedFlecsDefer defer(world);
			world.query<const ModelPartSource>().each([&](flecs::entity e, const ModelPartSource& source) {
				if (source.instance != instance) return;
				if (visibleParts) visibleParts->push_back(e);
				e.set<EntityStatus>({visibleParts != nullptr, false});
				if (e.has<PhysicsBody>()) {
					auto& bodies = m_physics->GetJoltSystem()->GetBodyInterface();
					const JPH::BodyID id(e.get<PhysicsBody>().bodyID);
					if (bodies.IsAdded(id)) bodies.RemoveBody(id);
					bodies.DestroyBody(id);
					e.remove<PhysicsBody>();
				}
			});
			return std::pair{first.get<MeshComponent>().meshIndex, first.get<MaterialComponent>().materialIndex};
		};

		{
			const auto& kCollectPos = layout.fuel;
			const int kTotalCollectibles = static_cast<int>(kCollectPos.size());
			mState->level.totalCollectibles = kTotalCollectibles;
			mState->level.collectedItems = 0;
			mState->level.allCollected = false;
			m_collectedGasPickupIndices.clear();
			m_allCollectSoundDelay = -1.0f;

			const auto [collectMeshIdx, collectMatIdx] = loadPickup("Assets/Models/gas_tank.glb",
				glm::translate(glm::mat4(1.0f), kCollectPos.front()), RenderLayer::Emissive);

			// Tilt applied once; spinning rotates around local (tilted) Y for wobble effect
			const glm::mat4 kTankTilt = glm::rotate(glm::mat4(1.0f), glm::radians(35.0f), glm::vec3(1.0f, 0.0f, 0.0f));

			// Create physics-free visual entities, each with tilt.
			m_gasPickupEntities.resize(kTotalCollectibles);
			for (int i = 0; i < kTotalCollectibles; ++i) {
				std::string eName = "gas_tank_pickup_" + std::to_string(i);
				const auto t = glm::scale(glm::translate(glm::mat4(1.0f), kCollectPos[i]) * kTankTilt, glm::vec3(m_bikeScale));
				auto& pickup = m_gasPickupEntities[i];
				pickup.initialTransform = t;
				pickup.collected = false;
				pickup.entity = m_scene->create_dynamic_entity(
					eName.c_str(), collectMeshIdx, collectMatIdx, t);
				pickup.entity.set<EntityStatus>({ true, false });
				pickup.entity.set<engine::LayerComponent>({ engine::RenderLayer::Emissive });

				const std::string lightName = "gas_light_" + std::to_string(i);
				auto pickupLight = m_scene->create_light_entity(lightName.c_str(), LightType::Point,
					glm::vec3(1.1f, 0.8f, 0.5f), 10.5f, glm::mat4(1.0f), 5.0f,
					glm::vec3(0, -1, 0), 0.0f, 0.0f, pickup.entity);
				pickupLight.get_mut<engine::LightComponent>().specularMultiplier = 0.0f;
			}

			for (int i = 0; i < kTotalCollectibles; ++i) {
				size_t tid = Triggers().AddSphereTrigger(
					kCollectPos[i],
					/*radius=*/pickupRadius,
					/*particleIndex=*/static_cast<size_t>(-1),
					/*color=*/glm::vec3(1.0f, 0.85f, 0.0f),
					/*isVisible=*/false,
					/*oneShot=*/false // Collected guard allows debug removal and recollection.
				);
				Triggers().SetTriggerCallbacks(tid,
					[this, i]() { CollectGasTank(static_cast<size_t>(i)); });
			}


			m_audio->LoadSound("Collect",     "Assets/Sounds/equip.mp3");
			m_audio->SetVolume("Collect",     0.5f);
			m_audio->LoadSound("AllCollectd", "Assets/Sounds/AllCollectd.mp3");
			m_audio->SetVolume("AllCollectd", 0.8f);

			m_audio->LoadSound("ExtremeSpeed0", "Assets/Sounds/deepBass.mp3");
			m_audio->LoadSound("ExtremeSpeed1", "Assets/Sounds/breath.mp3");
			if (mState->player.State().isExtremeSpeed)
			{
				
				m_audio->SetVolume("ExtremeSpeed0", 2.5f);
				m_audio->SetVolume("ExtremeSpeed1", 2.5f);
				m_audio->SetPitch("ExtremeSpeed0", 1.0f);
				m_audio->SetPitch("ExtremeSpeed1", 1.0f);

				m_audio->PlayLoop("ExtremeSpeed0");
				m_audio->PlayOneShot("ExtremeSpeed1");
			}

			m_event->Subscribe(EventType::ItemCollected, [this](Event& e) {
				auto& col = static_cast<ItemCollectedEvent&>(e);
				int collected = col.GetCurrentTotal();
				Log(std::format("[Collection] {}/{} collected\n",
					collected, mState->level.totalCollectibles));

				m_audio->PlayOneShot("Collect");

				// 1. 保留特定里程碑（每收集 5 个）的特殊音效/延迟逻辑
				if (collected % 5 == 0) {
					m_allCollectSoundDelay = 0.6f;
				}
			});

			// === 事件订阅：全部收集完毕 ===
			m_event->Subscribe(EventType::AllItemsCollected, [this](Event& /*e*/) {
				if (!mState->level.allCollected) return;
				Log(std::format("[Collection] ALL {} ITEMS COLLECTED!\n",
					mState->level.totalCollectibles));
				Toast("All gas tanks collected! Bike fully lightened!");
			});
		}

		// Spring unlocks jumping.
		{
			const auto& kSpringPickupPos = layout.spring;
			const glm::mat4 kSpringTransform =
				glm::translate(glm::mat4(1.0f), kSpringPickupPos) *
				glm::rotate(glm::mat4(1.0f), glm::radians(35.0f), glm::vec3(1.0f, 0.0f, 0.0f)) *
				glm::scale(glm::mat4(1.0f), glm::vec3(m_bikeScale * (0.1f / 3.0f)));
			const auto [springMeshIdx, springMatIdx] = loadPickup("Assets/Models/spring.glb", kSpringTransform);
			m_springPickupEntity = m_scene->create_dynamic_entity(
				"SpringPickup", springMeshIdx, springMatIdx, kSpringTransform);
			m_springPickupEntity.set<EntityStatus>({ true, false });

			size_t jumpPickupTrigger = Triggers().AddSphereTrigger(
				kSpringPickupPos,
				/*radius=*/pickupRadius,
				/*particleIndex=*/static_cast<size_t>(-1),
				/*color=*/glm::vec3(0.2f, 0.8f, 1.0f),
				/*isVisible=*/false,
				/*oneShot=*/true
			);
			Triggers().SetTriggerCallbacks(jumpPickupTrigger,
				[this]() {
					ScopedFlecsDefer defer(m_scene->get_world());
					mState->player.UnlockJump();
					RefreshAbilityHintUi();
					if (m_springPickupEntity.is_valid() && m_bikeEntity.is_valid()) {
						// Mount spring to bottom-center of bike frame, flipped upside down
						glm::mat4 mountT =
							glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.35f, 0.4f)) *
							glm::scale(glm::mat4(1.0f), glm::vec3(0.1f / 3.0f));
						m_springBaseMountT = mountT;
						m_springPickupEntity.child_of(m_bikeEntity);
						m_springPickupEntity.set<LocalTransform>({ mountT });
						m_springMountedEntity = m_springPickupEntity; // keep ref for jump animation
						m_springPickupEntity = {};                    // stop spinning
					} else if (m_springPickupEntity.is_valid()) {
						m_springPickupEntity.set<EntityStatus>({ false, false });
						m_springPickupEntity = {};
					}
					m_audio->PlayOneShot("AllCollectd");
					Log("[Pickup] Jump ability unlocked!\n");
					Toast("Jump unlocked! Press Space to jump.");
					//解锁跳跃
					ShowAbilityUnlockPopup("Jump Unlocked");
				},
				nullptr
			);
		}


		// Horn
		{
			const auto& kHornPickupPos = layout.horn;
			const glm::mat4 kHornTransform =
				glm::translate(glm::mat4(1.0f), kHornPickupPos) *
				glm::rotate(glm::mat4(1.0f), glm::radians(180.0f), glm::vec3(1.0f, 0.0f, 0.0f)) *  // correct upside-down orientation
				glm::rotate(glm::mat4(1.0f), glm::radians(30.0f),  glm::vec3(1.0f, 0.0f, 0.0f)) *  // cosmetic tilt
				glm::scale(glm::mat4(1.0f), glm::vec3(m_bikeScale / 3.0f));
			const auto [hornMeshIdx, hornMatIdx] = loadPickup("Assets/Models/air_horn.glb", kHornTransform);
			m_hornPickupEntity = m_scene->create_dynamic_entity(
				"HornPickup", hornMeshIdx, hornMatIdx, kHornTransform);
			m_hornPickupEntity.set<EntityStatus>({ true, false });

			size_t hornPickupTrigger = Triggers().AddSphereTrigger(
				kHornPickupPos,
				/*radius=*/pickupRadius,
				/*particleIndex=*/static_cast<size_t>(-1),
				/*color=*/glm::vec3(1.0f, 0.9f, 0.1f),
				/*isVisible=*/false,
				/*oneShot=*/true
			);
			Triggers().SetTriggerCallbacks(hornPickupTrigger,
				[this]() {
					ScopedFlecsDefer defer(m_scene->get_world());
					mState->player.UnlockHorn();
					RefreshAbilityHintUi();//刷新提示UI
					if (m_hornPickupEntity.is_valid() && m_bikeEntity.is_valid()) {
						// Mount horn above right handlebar, no tilt (keep 180° X flip for model orientation)
						m_hornBaseMountT =
							glm::translate(glm::mat4(1.0f), glm::vec3(-0.38f, 1.75f, 1.30f)) *
							glm::rotate(glm::mat4(1.0f), glm::radians(180.0f), glm::vec3(1.0f, 0.0f, 0.0f)) *
							glm::rotate(glm::mat4(1.0f), glm::radians(90.0f),  glm::vec3(1.0f, 0.0f, 0.0f)) *
							glm::scale(glm::mat4(1.0f), glm::vec3(1.0f / 3.0f));
						m_hornPickupEntity.child_of(m_bikeEntity);
						m_hornPickupEntity.set<LocalTransform>({ m_hornBaseMountT });
						m_hornMountedEntity = m_hornPickupEntity; // keep ref for squeeze animation
						m_hornPickupEntity = {};                  // stop spinning
					} else if (m_hornPickupEntity.is_valid()) {
						m_hornPickupEntity.set<EntityStatus>({ false, false });
						m_hornPickupEntity = {};
					}
					m_audio->PlayOneShot("AllCollectd");
					Log("[Pickup] Horn ability unlocked!\n");
					Toast("Horn unlocked! Press F to honk.");
					//解锁喇叭
					ShowAbilityUnlockPopup("Horn Unlocked");
				},
				nullptr
			);
		}

		// =========================================================
		// Pickup: Radio
		// Touch the trigger once to unlock background music.
		// All .mp3 files in Assets/Sounds/RadioMusic/ are loaded
		// automatically. Songs cycle with the N key.
		// =========================================================
		{
			namespace fs = std::filesystem;

			const auto& kRadioPickupPos = layout.radio;
			const auto kRadioTransform = glm::translate(glm::mat4(1.0f), kRadioPickupPos)
				* glm::scale(glm::mat4(1.0f), glm::vec3(3.0f * m_bikeScale));
			loadPickup("Assets/Models/radio.glb", kRadioTransform, RenderLayer::Default, &m_radioPickupEntities);

			// Scan RadioMusic/ and load every .mp3 found (sorted by filename)
			const fs::path radioDir = "Assets/Sounds/RadioMusic";
			std::vector<fs::path> songFiles;
			if (fs::exists(radioDir) && fs::is_directory(radioDir)) {
				for (const auto& entry : fs::directory_iterator(radioDir)) {
					const auto& p = entry.path();
					if (p.extension() == ".mp3" || p.extension() == ".MP3")
						songFiles.push_back(p);
				}
				std::sort(songFiles.begin(), songFiles.end());
			}
			for (int i = 0; i < static_cast<int>(songFiles.size()); ++i) {
				std::string soundName = std::format("RadioSong{}", i);
				std::string filePath  = songFiles[i].generic_string();
				std::string label     = songFiles[i].stem().string();
				m_audio->LoadSound(soundName, filePath);
				m_audio->SetVolume(soundName, 0.35f);
				m_radioSongs.push_back(std::move(soundName));
				m_radioLabels.push_back(std::move(label));
				printf("[Radio] Loaded song %d: %s\n", i, songFiles[i].filename().string().c_str());
			}
			if (m_radioSongs.empty())
				printf("[Radio] WARNING: No .mp3 files found in %s\n", radioDir.string().c_str());

			// oneShot=true: fires once on first contact, then permanently disabled
			size_t radioTrigger = Triggers().AddSphereTrigger(
				kRadioPickupPos,
				/*radius=*/pickupRadius,
				/*particleIndex=*/static_cast<size_t>(-1),
				/*color=*/glm::vec3(0.0f, 1.0f, 0.5f),
				/*isVisible=*/false,
				/*oneShot=*/true
			);
			Triggers().SetTriggerCallbacks(radioTrigger,
				[this]() {
					ScopedFlecsDefer defer(m_scene->get_world());
					mState->player.UnlockRadio();
					for (auto& re : m_radioPickupEntities)
						if (re.is_valid()) re.set<EntityStatus>({ false, false });
					if (m_radioSongs.empty()) return;
					// Step 1: play pickup jingle immediately
					m_audio->LoadSound("RadioOn", "Assets/Sounds/radio_on.mp3");
					m_audio->SetVolume("RadioOn", 0.5f);
					m_audio->PlayOneShot("RadioOn");
					// Step 2 & 3 handled by timers in Update:
					//   0.5s → boardcast.mp3
					//   boardcast duration → bg music loop starts

					// =========================================================
					m_audio->LoadSound("RadioBuzz", "Assets/Sounds/buzz.mp3");
					m_audio->SetVolume("RadioBuzz", 0.25f); // 噪音通常比较刺耳，建议音量给低一点
					m_audio->PlayLoop("RadioBuzz");
					m_audio->LoadSound("RadioBuzz1", "Assets/Sounds/buzz1.mp3");
					m_audio->SetVolume("RadioBuzz1", 0.25f); // 噪音通常比较刺耳，建议音量给低一点
					m_audio->PlayLoop("RadioBuzz1");

					// Step 2 & 3 handled by timers in Update:
					m_radioBroadcastDelay = 0.5f;

				// Mount satellite to character's back (bike-local space)
				if (m_satelliteEntity.is_valid() && m_bikeEntity.is_valid()) {
					const glm::mat4 satMountT =
						glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.5f, -0.5f)) *
						glm::scale(glm::mat4(1.0f), glm::vec3(0.009f));
					m_satelliteEntity.child_of(m_bikeEntity);
					m_satelliteEntity.set<LocalTransform>({ satMountT });
					m_satelliteEntity.set<EntityStatus>({ true, false });
				}
				},
				nullptr
			);

		}

		// Newspaper shows the UFO image for five seconds.
		{
			const auto& kNewsPickupPos = layout.newspaper;
			const glm::mat4 kNewsTransform =
				glm::translate(glm::mat4(1.0f), kNewsPickupPos) *
				glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f)) *
				glm::scale(glm::mat4(1.0f), glm::vec3(1.5f * m_bikeScale));
			const auto [newsMeshIdx, newsMatIdx] = loadPickup("Assets/Models/newspapaer.glb", kNewsTransform);
			m_newspaperEntity = m_scene->create_dynamic_entity(
				"NewspaperPickup", newsMeshIdx, newsMatIdx, kNewsTransform);
			m_newspaperEntity.set<EntityStatus>({ true, false });

			size_t newsTrigger = Triggers().AddSphereTrigger(
				kNewsPickupPos,
				/*radius=*/pickupRadius,
				/*particleIndex=*/static_cast<size_t>(-1),
				/*color=*/glm::vec3(1.0f, 1.0f, 0.5f),
				/*isVisible=*/false,
				/*oneShot=*/true
			);
			Triggers().SetTriggerCallbacks(newsTrigger,
				[this]() {
					ScopedFlecsDefer defer(m_scene->get_world());
					// Play flip sound
					m_audio->LoadSound("Flip", "Assets/Sounds/flip.mp3");
					m_audio->PlayOneShot("Flip");
					// Hide newspaper model
					if (m_newspaperEntity.is_valid())
						m_newspaperEntity.set<EntityStatus>({ false, false });
					// Show UFO fullscreen image; timer will dismiss it after 5s
					AddWidget("Assets/ui/UFONews.ui.json");
					m_ufoDisplayTimer = 5.0f;
					Log("[Newspaper] UFO news! Showing for 5s.\n");
				},
				nullptr
			);
		}

		// =========================================================
		// Satellite — pre-loaded hidden; mounted to character's back on radio pickup
		// =========================================================
		{
			const auto [satMeshIdx, satMatIdx] = loadPickup("Assets/Models/satellite.glb", glm::mat4(1.0f));
			m_satelliteEntity = m_scene->create_dynamic_entity(
				"SatelliteMount", satMeshIdx, satMatIdx, glm::mat4(1.0f));
			m_satelliteEntity.set<EntityStatus>({ false, false }); // hidden until radio picked up
		}
	}

	void level::CollectGasTank(size_t index) {
		if (index >= m_gasPickupEntities.size()) return;
		auto& pickup = m_gasPickupEntities[index];
		if (pickup.collected || !pickup.entity.is_valid()) return;

		ScopedFlecsDefer defer(m_scene->get_world());
		pickup.entity.children([](flecs::entity child) {
			if (child.has<LightComponent>()) child.set<EntityStatus>({ false, false });
		});
		if (m_bikeEntity.is_valid()) {
			const float order = static_cast<float>(m_collectedGasPickupIndices.size());
			const glm::vec3 mountPos(-0.2f, 0.5f, -0.7f - order * 0.15f);
			pickup.entity.child_of(m_bikeEntity);
			pickup.entity.set<LocalTransform>({
				glm::translate(glm::mat4(1.0f), mountPos) *
				glm::scale(glm::mat4(1.0f), glm::vec3(0.45f)) });
		} else {
			pickup.entity.set<EntityStatus>({ false, false });
		}

		if (m_collectedGasPickupIndices.empty() && m_rocketEntity.is_valid() && m_bikeEntity.is_valid()) {
			m_rocketEntity.child_of(m_bikeEntity);
			m_rocketEntity.set<LocalTransform>({
				glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.4f, -1.2f)) *
				glm::scale(glm::mat4(1.0f), glm::vec3(0.3f)) });
			m_rocketEntity.set<EntityStatus>({ true, false });
		}

		pickup.collected = true;
		m_collectedGasPickupIndices.push_back(index);
		RefreshGasCollectionState();
		m_event->QueueEvent(std::make_unique<ItemCollectedEvent>(static_cast<int>(index), mState->level.collectedItems));
		if (mState->level.allCollected) m_event->QueueEvent(std::make_unique<AllItemsCollectedEvent>());
	}

	void level::RemoveLastGasTank() {
		if (m_collectedGasPickupIndices.empty()) return;
		auto& pickup = m_gasPickupEntities[m_collectedGasPickupIndices.back()];
		m_collectedGasPickupIndices.pop_back();
		pickup.collected = false;
		ScopedFlecsDefer defer(m_scene->get_world());
		if (pickup.entity.is_valid()) {
			pickup.entity.remove(flecs::ChildOf, flecs::Wildcard);
			pickup.entity.set<LocalTransform>({ pickup.initialTransform });
			pickup.entity.set<EntityStatus>({ true, false });
			pickup.entity.children([](flecs::entity child) {
				if (child.has<LightComponent>()) child.set<EntityStatus>({ true, false });
			});
		}
		if (m_collectedGasPickupIndices.empty() && m_rocketEntity.is_valid()) {
			m_rocketEntity.set<EntityStatus>({ false, false });
		}
		m_allCollectSoundDelay = -1.0f;
		RefreshGasCollectionState();
		Log(std::format("[Collection Debug] Removed fuel: {}/{}\n",
			mState->level.collectedItems, mState->level.totalCollectibles));
	}

	void level::RefreshGasCollectionState() {
		const int collected = static_cast<int>(m_collectedGasPickupIndices.size());
		mState->level.collectedItems = collected;
		mState->level.allCollected = collected == mState->level.totalCollectibles;
		const uint32_t bodyID = GetBikeBodyID();
		if (!m_physics || bodyID == JPH::BodyID::cInvalidBodyID) return;
		// Apply the same mass curve in both directions, including the 45 kg floor.
		const float mass = std::max(90.0f - collected * 8.0f, 45.0f);
		JPH::BodyLockWrite lock(m_physics->GetJoltSystem()->GetBodyLockInterface(), JPH::BodyID(bodyID));
		if (lock.Succeeded() && lock.GetBody().IsDynamic()) {
			lock.GetBody().GetMotionProperties()->SetInverseMass(1.0f / mass);
		}
	}

	uint32_t level::GetBikeBodyID() const {
		if (!m_bikeEntity.is_valid()) {
			return JPH::BodyID::cInvalidBodyID;
		}

		if (m_bikeEntity.has<PhysicsBody>()) {
			return m_bikeEntity.get<PhysicsBody>().bodyID;
		}
		if (m_bikeEntity.has<CompoundParent>()) {
			return m_bikeEntity.get<CompoundParent>().bodyID;
		}

		return JPH::BodyID::cInvalidBodyID;
	}

	void level::ResetPortalCameraState() {
		if (!mState) {
			return;
		}

		mState->camera.CancelPortal();
		mState->level.portalTransitionVisualActive = false;
		mState->level.portalTransitionVisualTimer = 0.0f;
		mState->level.portalTransitionRealAtExit = false;
		mState->level.portalTransitionEntrySurface = glm::identity<glm::mat4>();
		mState->level.portalTransitionExitSurface = glm::identity<glm::mat4>();
		mState->level.portalTransitionExitCorrection = glm::vec3(0.0f);
	}

	void level::CloseActivePortals(bool showFeedback) {
		const bool hadPortal = m_deployPortalCharging || m_portals[0].enabled || m_portals[1].enabled;

		m_deployPortalCharging = false;
		m_deployHoldTimer = 0.0f;
		m_portalPairCooldown = 0.0f;
		for (auto& portal : m_portals) {
			portal.enabled = false;
			portal.previousLocalPos = glm::vec3(0.0f);
			portal.previousLocalZ = 0.0f;
			portal.hasPreviousSample = false;
		}

		if (m_render) {
			m_render->DisablePortalPreview();
		}
		if (mState) mState->vehiclePresentation.CancelPortalOpening();
		ResetPortalCameraState();

		if (showFeedback && hadPortal) {
			Toast("Portal Closed");
		}
	}

	void level::UpdatePortalTeleport(float dt) {
		auto resetPortalSamples = [&]() {
			for (auto& portal : m_portals) {
				portal.previousLocalPos = glm::vec3(0.0f);
				portal.previousLocalZ = 0.0f;
				portal.hasPreviousSample = false;
			}
		};

		if (mState && mState->level.portalTransitionVisualActive) {
			mState->level.portalTransitionVisualTimer = std::max(0.0f, mState->level.portalTransitionVisualTimer - dt);
			if (mState->level.portalTransitionVisualTimer <= 0.0f) {
				mState->level.portalTransitionVisualActive = false;
				mState->level.portalTransitionRealAtExit = false;
			}
		}

		const bool anyPortalEnabled = m_portals[0].enabled || m_portals[1].enabled;
		if (!anyPortalEnabled || !m_physics || !mState || !mState->player.CanControl()) {
			resetPortalSamples();
			return;
		}

		if (m_portalPairCooldown > 0.0f) {
			m_portalPairCooldown = std::max(0.0f, m_portalPairCooldown - dt);
		}

		const uint32_t bikeBodyID = GetBikeBodyID();
		if (bikeBodyID == JPH::BodyID::cInvalidBodyID) {
			resetPortalSamples();
			return;
		}

		JPH::BodyInterface& bi = m_physics->GetJoltSystem()->GetBodyInterface();
		JPH::BodyID id(bikeBodyID);
		if (!bi.IsAdded(id)) {
			resetPortalSamples();
			return;
		}

		const JPH::RVec3 bodyPos = bi.GetPosition(id);
		const glm::vec3 bodyWorldPos(
			static_cast<float>(bodyPos.GetX()),
			static_cast<float>(bodyPos.GetY()),
			static_cast<float>(bodyPos.GetZ()));
		const glm::vec3 samplePos(
			static_cast<float>(bodyPos.GetX()),
			static_cast<float>(bodyPos.GetY()) + 2.5f * m_bikeScale,
			static_cast<float>(bodyPos.GetZ()));

		constexpr float kPortalVolumeHalfDepth = cfg::kPortalSurfaceHalfDepth;
		for (auto& portal : m_portals) {
			if (!portal.enabled) {
				portal.hasPreviousSample = false;
				continue;
			}

			const glm::vec3 portalLocal = glm::vec3(portal.inverseSurfaceTransform * glm::vec4(samplePos, 1.0f));
			const float portalWidth = glm::length(glm::vec3(portal.surfaceTransform * glm::vec4(1.0f, 0.0f, 0.0f, 0.0f)));
			const float portalHeight = glm::length(glm::vec3(portal.surfaceTransform * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f)));
			const float portalAspect = portalHeight > 0.0001f ? portalWidth / portalHeight : 1.0f;

			auto isInsidePortalDisc = [&](const glm::vec3& localPos, float extraRadius = 0.0f) {
				const glm::vec2 portalDiscPos(localPos.x * portalAspect, localPos.y - kPortalDiscTriggerCenterY);
				const float radius = kPortalDiscTriggerRadius + extraRadius;
				return glm::dot(portalDiscPos, portalDiscPos) <= radius * radius;
			};

			const bool currentInsidePortalVolume =
				isInsidePortalDisc(portalLocal, kPortalCollisionSoftMargin) &&
				portalLocal.z <= kPortalVolumeHalfDepth + kPortalPlaneEnterEpsilon &&
				portalLocal.z >= -kPortalVolumeHalfDepth - kPortalPlaneExitEpsilon;
			const bool nearRenderedPortalSide =
				isInsidePortalDisc(portalLocal, kPortalCollisionSoftMargin) &&
				portalLocal.z <= kPortalVolumeHalfDepth + 1.4f &&
				portalLocal.z >= -kPortalVolumeHalfDepth - 0.25f;
			if (nearRenderedPortalSide && m_portalPairCooldown <= 0.0f &&
				!(mState->level.portalTransitionVisualActive && mState->level.portalTransitionRealAtExit)) {
				mState->level.portalTransitionVisualActive = true;
				mState->level.portalTransitionVisualTimer = mState->level.portalTransitionVisualDuration;
				mState->level.portalTransitionRealAtExit = false;
				mState->level.portalTransitionEntrySurface = portal.surfaceTransform;
				mState->level.portalTransitionExitSurface = portal.exitSurfaceTransform;
				mState->level.portalTransitionExitCorrection = glm::vec3(0.0f);
			}
			bool crossedPlane = false;
			if (portal.hasPreviousSample) {
				const bool enteredPortalVolumeFromRenderedSide =
					portal.previousLocalPos.z > kPortalVolumeHalfDepth + kPortalPlaneEnterEpsilon &&
					portalLocal.z <= kPortalVolumeHalfDepth + kPortalPlaneEnterEpsilon;
				if (enteredPortalVolumeFromRenderedSide) {
					const float denom = portal.previousLocalPos.z - portalLocal.z;
					if (std::abs(denom) > 0.0001f) {
						const float t = std::clamp((portal.previousLocalPos.z - kPortalVolumeHalfDepth) / denom, 0.0f, 1.0f);
						const glm::vec3 hitLocal = portal.previousLocalPos + (portalLocal - portal.previousLocalPos) * t;
						crossedPlane = isInsidePortalDisc(hitLocal, kPortalCollisionSoftMargin);
					}
				}
			}
			crossedPlane = crossedPlane || (currentInsidePortalVolume && portal.hasPreviousSample &&
				std::abs(portal.previousLocalPos.z - portalLocal.z) > kPortalPlaneEnterEpsilon &&
				portal.previousLocalPos.z > kPortalVolumeHalfDepth &&
				portalLocal.z <= kPortalVolumeHalfDepth);

			if (crossedPlane && m_portalPairCooldown <= 0.0f) {
				const JPH::Quat currentRot = bi.GetRotation(id);
				const JPH::Vec3 currentVel = bi.GetLinearVelocity(id);
				const JPH::Vec3 currentAngularVel = bi.GetAngularVelocity(id);
				const JPH::Vec3 currentFwd = currentRot.RotateAxisZ();
				const glm::vec3 currentVelocity(
					currentVel.GetX(),
					currentVel.GetY(),
					currentVel.GetZ());
				const glm::vec3 currentAngularVelocity(
					currentAngularVel.GetX(),
					currentAngularVel.GetY(),
					currentAngularVel.GetZ());
				const glm::vec3 currentForward(
					currentFwd.GetX(),
					currentFwd.GetY(),
					currentFwd.GetZ());

				const glm::mat4 portalMap = PortalSpaceMap(portal.surfaceTransform, portal.exitSurfaceTransform);
				glm::vec3 mappedBodyPos = TransformPoint(portalMap, bodyWorldPos);
				glm::vec3 mappedSamplePos = TransformPoint(portalMap, samplePos);
				// Portal crossing is resolved immediately after the physics step. The
				// published player/camera target still describes the pre-step pose, so
				// carry the physical displacement into the target before mapping it.
				const glm::vec3 currentFollowTarget =
					mState->camera.PlayerCameraState().followTargetPos +
					(bodyWorldPos - mState->player.State().position);
				glm::vec3 mappedFollowTarget = TransformPoint(portalMap, currentFollowTarget);
				glm::vec3 mappedForward = NormalizeFlat(TransformVector(portalMap, currentForward));
				glm::vec3 mappedVelocity = TransformVector(portalMap, currentVelocity);
				glm::vec3 mappedAngularVelocity = TransformVector(portalMap, currentAngularVelocity);

				const float currentSpeed = glm::length(currentVelocity);
				const float mappedSpeed = glm::length(mappedVelocity);
				if (currentSpeed > 0.001f && mappedSpeed > 0.001f) {
					mappedVelocity = mappedVelocity * (currentSpeed / mappedSpeed);
				}

				glm::vec3 pushDir = Normalize3(mappedVelocity, mappedForward);
				const glm::vec3 exitNormal = PortalAxis(portal.exitSurfaceTransform, glm::vec3(0.0f, 0.0f, 1.0f));
				if (std::abs(glm::dot(pushDir, exitNormal)) < 0.05f) {
					pushDir = glm::dot(mappedForward, exitNormal) >= 0.0f ? exitNormal : -exitNormal;
				}

				const glm::vec3 mappedSampleLocal = glm::vec3(
					portal.inverseExitSurfaceTransform *
					glm::vec4(mappedSamplePos, 1.0f));
				const float exitClearance = kPortalExitClearance - std::abs(mappedSampleLocal.z);
				glm::vec3 exitCorrection(0.0f);
				if (exitClearance > 0.0f) {
					exitCorrection = pushDir * exitClearance;
					mappedBodyPos += exitCorrection;
					mappedSamplePos += exitCorrection;
					mappedFollowTarget += exitCorrection;
				}

				const float mappedYaw = BikeYawFromForward(mappedForward);
				const JPH::Quat exitRot = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), mappedYaw + JPH::JPH_PI);
				const JPH::RVec3 exitPos(
					mappedBodyPos.x,
					mappedBodyPos.y,
					mappedBodyPos.z);
				const JPH::Vec3 exitVel(
					mappedVelocity.x,
					mappedVelocity.y,
					mappedVelocity.z);
				const JPH::Vec3 exitAngularVel(
					mappedAngularVelocity.x,
					mappedAngularVelocity.y,
					mappedAngularVelocity.z);

				const bool preserveExtremeTraversal =
					mState->player.State().isExtremeSpeed ||
					currentSpeed >= mState->player.State().ExtremeSpeedThreshold();

				PortalCameraRequest cameraRequest{};
				cameraRequest.entrySurface = portal.surfaceTransform;
				cameraRequest.exitSurface = portal.exitSurfaceTransform;
				cameraRequest.portalMap = portalMap;
				cameraRequest.exitCorrection = exitCorrection;
				cameraRequest.mappedFollowTarget = mappedFollowTarget;
				cameraRequest.cameraHandoffDistance =
					cfg::kPortalSurfaceHalfDepth +
					cfg::kCameraNear +
					cfg::kPortalCameraClipSafetyMargin;
				cameraRequest.teleportImmediately = preserveExtremeTraversal;
				mState->camera.BeginPortal(cameraRequest);

				mState->level.portalTransitionVisualActive = true;
				mState->level.portalTransitionVisualTimer = mState->level.portalTransitionVisualDuration;
				mState->level.portalTransitionRealAtExit = true;
				mState->level.portalTransitionEntrySurface = portal.surfaceTransform;
				mState->level.portalTransitionExitSurface = portal.exitSurfaceTransform;
				// During a delayed handoff both the entrance camera target and
				// the exit pose already include the clearance push. Subtracting
				// it from the entrance half alone misaligns the rider at the seam.
				mState->level.portalTransitionExitCorrection = mState->camera.PlayerCameraState().portalCameraActive
					? glm::vec3(0.0f) : exitCorrection;

				bi.SetPositionAndRotation(id, exitPos, exitRot, JPH::EActivation::Activate);
				bi.SetLinearVelocity(id, exitVel);
				bi.SetAngularVelocity(id, exitAngularVel);
				// The shockwave begins between the soles in the exit pose and stays there.
				const glm::vec3 feetOffset = (kRiderLeftFootTarget + kRiderRightFootTarget) * 0.5f -
					glm::vec3(0.0f, 0.06f, 0.0f);
				const JPH::Vec3 exitFeet = (exitRot * JPH::Vec3(feetOffset.x, feetOffset.y, feetOffset.z)) * m_bikeScale;
				mState->vehiclePresentation.OnPortalTraversal(mappedBodyPos +
					glm::vec3(exitFeet.GetX(), exitFeet.GetY(), exitFeet.GetZ()), preserveExtremeTraversal);

				mState->player.NotifyTeleported(
					mappedYaw,
					glm::vec3(
						static_cast<float>(exitPos.GetX()),
						static_cast<float>(exitPos.GetY()),
						static_cast<float>(exitPos.GetZ())),
					preserveExtremeTraversal);

				if (m_audio) {
					m_audio->PlayOneShot("PortalWarp");
				}
				Toast("Portal Jump");

				m_portalPairCooldown = kPortalTeleportCooldown;
				resetPortalSamples();
				return;
			}

			portal.previousLocalPos = portalLocal;
			portal.previousLocalZ = portalLocal.z;
			portal.hasPreviousSample = true;
		}
	}

	void level::UpdatePresentation(float dt) {
		if (!mState || !m_scene || !m_render) return;
		if (!m_externalTerrain) {
			UpdateBikersPresentation(dt, *mState, *m_scene, m_render->GetParticles());
			return;
		}

		// Imported particles keep their authored positions and control flags.
		mState->hud.Update(dt, mState->player.State(), mState->frame);
		mState->vehiclePresentation.Update(dt, mState->player.State(), mState->level,
			mState->frame, m_bikeEntity.id(), GetBikeBodyID());
	}

    void level::RefreshEditorCameraPreview() {
        if (!mState || !m_bikeController) return;
        // Sampling the edited body does not run portal crossing or triggers.
        m_bikeController->SampleMotion();
        mState->camera.RefreshFollowPreview(mState->player.State());
    }

	void level::RefreshPlayerMotion(float dt) {
		// Physics advances after level::Update(). Resolve a portal crossing here,
		// before the camera and renderer consume the new body pose, so the camera
		// never renders one frame on the wrong side of the portal surface.
		UpdatePortalTeleport(dt);
		if (!mState) return;

		// Teleportation already published the exit position. Only sweep actual bike motion.
		const auto& player = mState->player.State();
		const glm::vec3 beforePhysics = player.position;
		if (m_bikeController) m_bikeController->SampleMotion();
		if (!m_externalTerrain && player.isAlive) {
			bikers::UpdateLevelOneLighting(beforePhysics, player.position, mState->renderOverrides);
		}
		if (m_previousAliveState && !player.isAlive) {
			mState->camera.CancelPortal();
			mState->camera.RequestFree();
		}
		m_previousAliveState = player.isAlive;
	}

	void level::UpdateGameplayInput(float dt) {
#ifndef STEER_PLAYER_ONLY
		if (mState->player.CanControl() && m_input) {
			const bool addFuel = m_input->IsGameplayActionPressed("DebugAddFuel");
			const bool removeFuel = m_input->IsGameplayActionPressed("DebugRemoveFuel");
			if (addFuel && !removeFuel) {
				for (size_t i = 0; i < m_gasPickupEntities.size(); ++i) {
					if (!m_gasPickupEntities[i].collected && m_gasPickupEntities[i].entity.is_valid()) {
						CollectGasTank(i);
						break;
					}
				}
			} else if (removeFuel && !addFuel) {
				RemoveLastGasTank();
			}
		}
#endif

		// Q descends in the scanner camera. Only close a portal while driving.
		if (mState->player.CanControl() && !mState->camera.FreeFlightOwnsDriveInput() &&
			m_input && m_input->IsGameplayActionPressed("ClosePortal")) {
			CloseActivePortals(true);
			if (m_input->IsGameplayActionHeld("DEPLOY")) {
				m_deployConsumedUntilRelease = true;
			}
		}

		// =========================================================
		// 【新增】：玩家手动放置自定义复活点 + 召唤信标 (C 键)
		// =========================================================
		if (m_checkpointCooldown > 0.0f) {
			m_checkpointCooldown -= dt;
		}

		if (mState->player.CanControl() && m_input && m_input->IsGameplayActionPressed("SetCheckpoint") && m_checkpointCooldown <= 0.0f) {
			if (m_bikeEntity.is_valid() && m_physics) {
				uint32_t bikeBodyID = JPH::BodyID::cInvalidBodyID;
				if (m_bikeEntity.has<PhysicsBody>()) bikeBodyID = m_bikeEntity.get<PhysicsBody>().bodyID;
				else if (m_bikeEntity.has<CompoundParent>()) bikeBodyID = m_bikeEntity.get<CompoundParent>().bodyID;

				if (bikeBodyID != JPH::BodyID::cInvalidBodyID) {
					JPH::BodyInterface& bi = m_physics->GetJoltSystem()->GetBodyInterface();
					JPH::BodyID id(bikeBodyID);

					// 1. 获取物理数据并保存全局检查点
					JPH::RVec3 currentPos = bi.GetPosition(id);
					JPH::Quat currentRot = bi.GetRotation(id);

					JPH::Vec3 fwd = currentRot.RotateAxisZ();
					const glm::vec3 bikeForward = NormalizeFlat(glm::vec3(fwd.GetX(), 0.0f, fwd.GetZ()));
					const float currentYaw = BikeYawFromForward(CameraFlatForward(mState, bikeForward));

					// 预抬高 3.5f，以抵消 DEPLOY 落地时的悬空衰减量
					m_checkpointPos = glm::vec3(currentPos.GetX(), currentPos.GetY() + 3.5f, currentPos.GetZ());
					m_checkpointYaw = currentYaw;
					m_hasCheckpoint = true;

					if (m_render) {
						const auto position = glm::vec3(currentPos.GetX(), currentPos.GetY(), currentPos.GetZ());
						glm::vec3 ground = position, normal(0.0f);
						CheckpointGround(*m_physics->GetJoltSystem(), currentPos, m_bikeScale, ground, normal);
						m_render->CaptureCheckpointReplica(m_bikeEntity, bikeBodyID, position, currentYaw + glm::pi<float>(),
							ground, normal);
					}

					Log("[Checkpoint] Manual checkpoint set at current position.\n");
					Toast("Checkpoint Saved!");

					m_audio->PlayOneShot("res");

					m_checkpointCooldown = 1.0f; // 1秒冷却
				}
			}
		}

		if (m_winUiDelayTimer >= 0.0f) {
			m_winUiDelayTimer -= dt;
			if (m_winUiDelayTimer <= 0.0f) {
				ShowWinScreen();
			}
		}
	}

	void level::UpdateGameplayObjects(float dt, bool acceptDriveInput) {
		//倒计时隐藏能力解锁提示
		if (m_abilityUnlockPopupVisible) {
			m_abilityUnlockPopupTimer -= dt;
			if (m_abilityUnlockPopupTimer <= 0.0f) {
				HideAbilityUnlockPopup();
			}
		}

		if (m_allCollectSoundDelay >= 0.0f) {
			m_allCollectSoundDelay -= dt;
			if (m_allCollectSoundDelay < 0.0f) {
				m_audio->PlayOneShot("AllCollectd");
			}
		}

		// Stage 1: 0.5s after radio pickup → play boardcast.mp3
		if (m_radioBroadcastDelay >= 0.0f) {
			m_radioBroadcastDelay -= dt;
			if (m_radioBroadcastDelay < 0.0f) {
				m_audio->LoadSound("Broadcast", "Assets/Sounds/boardcast.mp3");
				m_audio->PlayOneShot("Broadcast");
				// Adjust kBroadcastDuration to match boardcast.mp3 actual length (seconds)
				constexpr float kBroadcastDuration = 10.0f;
				m_radioBgMusicDelay = kBroadcastDuration;
			}
		}

		// UFO image: dismiss after 5 s
		if (m_ufoDisplayTimer >= 0.0f) {
			m_ufoDisplayTimer -= dt;
			if (m_ufoDisplayTimer < 0.0f)
				RemoveWidget("Assets/ui/UFONews.ui.json");
		}

		if (m_radioBgMusicDelay >= 0.0f) {
			m_radioBgMusicDelay -= dt;
			if (m_radioBgMusicDelay < 0.0f && !m_radioSongs.empty()) {
				m_bgMusicPlaying = true;
				m_currentSongIndex = 0;
				m_audio->Stop("RadioBuzz");
				m_audio->Stop("RadioBuzz1");
				// =========================================================
				// 【电台模式核心】：同时让所有歌曲循环播放！
				// 但只把当前频道的音量设为 0.35，其他全是 0 (哑音播放)
				// =========================================================
				for (int i = 0; i < m_radioSongs.size(); ++i) {
					m_audio->PlayLoop(m_radioSongs[i]);

					if (i == m_currentSongIndex && !mState->level.radioMuted) {
						m_audio->SetVolume(m_radioSongs[i], 0.35f);
					}
					else {
						m_audio->SetVolume(m_radioSongs[i], 0.0f);
					}
				}

				RefreshAbilityHintUi();
				Log(std::format("[Radio] Now playing: {}\n", m_radioLabels[0]));
				Toast(std::format("Radio! Now playing: {}. Press N to switch.", m_radioLabels[0]));
				//解锁收音机
				ShowAbilityUnlockPopup("Radio Controls");
			}
		}

		// Spin pickup items around world Y axis through their own position
		{
			constexpr float kSpinSpeed = 3.0f; // radians per second
			const glm::mat4 kWorldYRot = glm::rotate(glm::mat4(1.0f), kSpinSpeed * dt, glm::vec3(0.0f, 1.0f, 0.0f));
			auto spinPickup = [&](flecs::entity e) {
				if (!e.is_valid()) return;
				if (e.has<EntityStatus>() && !e.get<EntityStatus>().should_render) return;
				auto* lt = &e.get_mut<LocalTransform>();
				// Rotate around world Y through the object's own position:
				// T(p) * R * T(-p) * M
				glm::vec3 pos(lt->matrix[3]);
				glm::mat4 T    = glm::translate(glm::mat4(1.0f),  pos);
				glm::mat4 Tinv = glm::translate(glm::mat4(1.0f), -pos);
				lt->matrix = T * kWorldYRot * Tinv * lt->matrix;
				e.modified<LocalTransform>();
			};
			spinPickup(m_springPickupEntity);
			spinPickup(m_hornPickupEntity);
			for (auto& pickup : m_gasPickupEntities) {
				if (!pickup.collected) spinPickup(pickup.entity);
			}
		}
		// =========================================================
		// 【新增】：收音机按键冷却计时器，防止按住键时一秒触发 60 次
		// =========================================================
		if (m_radioInputCooldown > 0.0f) {
			m_radioInputCooldown -= dt;
		}

		if (mState->player.CanControl() && m_bgMusicPlaying && !m_radioSongs.empty() && m_input) {

			// 1. M 键静音切换 (保持不变)
			if (m_input->IsGameplayActionPressed("Mute") && m_radioInputCooldown <= 0.0f) {
				mState->level.radioMuted = !mState->level.radioMuted; // 状态翻转

				if (mState->level.radioMuted) {
					m_audio->SetVolume(m_radioSongs[m_currentSongIndex], 0.0f);
					Toast("Radio Muted");
				}
				else {
					m_audio->SetVolume(m_radioSongs[m_currentSongIndex], 0.35f);
					Toast("Radio Unmuted");
				}
				m_radioInputCooldown = 0.3f;
			}

			// =========================================================
			// 2. N 键切歌 (电台模式)
			// =========================================================
			if (m_input->IsGameplayActionPressed("NextSong") && m_radioInputCooldown <= 0.0f) {

				// 1. 把当前频道的音量拉到 0 (不要调用 Stop，让它在后台继续默默放！)
				m_audio->SetVolume(m_radioSongs[m_currentSongIndex], 0.0f);

				// 2. 切换到下一个频道
				m_currentSongIndex = (m_currentSongIndex + 1) % static_cast<int>(m_radioSongs.size());

				// 3. 把新频道的音量推上去 (前提是玩家没按 M 键静音)
				if (!mState->level.radioMuted) {
					m_audio->SetVolume(m_radioSongs[m_currentSongIndex], 0.35f);
				}

				Log(std::format("[Radio] Switched channel to: {}\n", m_radioLabels[m_currentSongIndex]));
				Toast(std::format("Channel: {}", m_radioLabels[m_currentSongIndex]));
				m_audio->PlayOneShot("NextSong"); // 播放按钮咔哒声

				m_radioInputCooldown = 0.3f;
			}
		}
		if (mState->player.CanControl() && mState->player.State().hornEnabled && m_input && m_audio && m_input->IsGameplayActionPressed("Horn")) {
			m_audio->LoadSound("Horn", "Assets/Sounds/bicycle_horn.mp3");
			m_audio->SetVolume("Horn", 0.7f);
			m_audio->PlayOneShot("Horn");
			m_hornAnimTimer = 0.0f; // trigger squeeze animation
		}

		// Spring squeeze animation on jump (Space)
		if (acceptDriveInput && mState->player.CanControl() && mState->player.State().jumpEnabled && m_input && m_input->IsGameplayActionPressed("Jump"))
			m_springAnimTimer = 0.0f;

		// Horn squeeze animation: scale up then back to original
		if (m_hornAnimTimer >= 0.0f && m_hornMountedEntity.is_valid()) {
			m_hornAnimTimer += dt;
			constexpr float kGrowTime   = 0.12f;
			constexpr float kShrinkTime = 0.18f;
			constexpr float kPeakScale  = 1.6f;
			float sf = 1.0f;
			if (m_hornAnimTimer < kGrowTime) {
				sf = 1.0f + (kPeakScale - 1.0f) * (m_hornAnimTimer / kGrowTime);
			} else if (m_hornAnimTimer < kGrowTime + kShrinkTime) {
				float t = (m_hornAnimTimer - kGrowTime) / kShrinkTime;
				sf = kPeakScale - (kPeakScale - 1.0f) * t;
			} else {
				sf = 1.0f;
				m_hornAnimTimer = -1.0f;
			}
			m_hornMountedEntity.set<LocalTransform>({ m_hornBaseMountT * glm::scale(glm::mat4(1.0f), glm::vec3(sf)) });
		}

		// Spring animation: elongate downward (Y-only scale, top anchored)
		if (m_springAnimTimer >= 0.0f && m_springMountedEntity.is_valid()) {
			m_springAnimTimer += dt;
			constexpr float kGrowTime   = 0.10f;
			constexpr float kShrinkTime = 0.20f;
			constexpr float kPeakScale  = 2.0f;
			float sf = 1.0f;
			if (m_springAnimTimer < kGrowTime) {
				sf = 1.0f + (kPeakScale - 1.0f) * (m_springAnimTimer / kGrowTime);
			} else if (m_springAnimTimer < kGrowTime + kShrinkTime) {
				float t = (m_springAnimTimer - kGrowTime) / kShrinkTime;
				sf = kPeakScale - (kPeakScale - 1.0f) * t;
			} else {
				sf = 1.0f;
				m_springAnimTimer = -1.0f;
			}
			// Fixed-top, extend downward:
			//   center_y = mountY - (sf-1)*renderedHalf  → top stays constant, bottom drops
			constexpr float kSBaseScale       = 0.1f / 3.0f;
			constexpr float kSpringRenderHalf = 0.25f; // must exceed upward Y-scale extension to net -Y
			float centerY = -0.35f - (sf - 1.0f) * kSpringRenderHalf;
			glm::mat4 animT =
				glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, centerY, 0.4f)) *
				glm::scale(glm::mat4(1.0f), glm::vec3(kSBaseScale, kSBaseScale * sf, kSBaseScale));
			m_springMountedEntity.set<LocalTransform>({ animT });
		}

		// Rocket camera
		if (m_rocketCameraActive && mState) {
			constexpr float kFixedCamDuration = 10.0f;
			glm::vec3 lookTarget = glm::vec3(m_rocket2Center.x, m_rocket2Center.y + 200.0f, m_rocket2Center.z);
			glm::vec3 camPos;
			glm::vec3 up;
			if (m_rocket2LaunchTimer < kFixedCamDuration) {
				// 前 10 秒：固定机位看向火箭中心 y+200
				camPos = glm::vec3(527.35f, 98.08f, 205.77f);
				up     = glm::vec3(0.0f, 1.0f, 0.0f);
			} else {
				// 10 秒后：跟随火箭尾部俯视
				camPos = m_rocket2Center + glm::vec3(0.0f, -5.0f, 0.0f);
				lookTarget = camPos + glm::vec3(0.0f, -1.0f, 0.0f);
				up     = glm::vec3(0.0f, 0.0f, -1.0f);
			}
			mState->camera.SetCinematicTransform(glm::inverse(glm::lookAt(camPos, lookTarget, up)));
		}

		// Satellite spin — rotate around Y axis while mounted
		if (m_satelliteEntity.is_valid() && m_satelliteEntity.has<EntityStatus>()
			&& m_satelliteEntity.get<EntityStatus>().should_render) {
			constexpr float kSatSpinSpeed = 2.0f; // radians per second
			auto* lt = &m_satelliteEntity.get_mut<LocalTransform>();
			const glm::vec3 pos = glm::vec3(lt->matrix[3]);
			const glm::mat4 rot = glm::rotate(glm::mat4(1.0f), kSatSpinSpeed * dt, glm::vec3(0.0f, 1.0f, 0.0f));
			lt->matrix = glm::translate(glm::mat4(1.0f), pos) * rot * glm::translate(glm::mat4(1.0f), -pos) * lt->matrix;
			m_satelliteEntity.modified<LocalTransform>();
		}

		// Rocket2 launch animation: ALL parts spin around shared pivot + ascend upward
		if (m_rocket2Launching && !m_rocket2Entities.empty()) {
			m_rocket2LaunchTimer += dt;
			constexpr float kSpinSpeed   = 4.0f;   // radians/sec
			constexpr float kAscentSpeed = 50.0f;   // units/sec at full thrust
			constexpr float kRampTime    = 2.5f;   // ramp-up duration in seconds
			constexpr float kHideAfter   = 60.0f;  // hide after this many seconds

			float ramp   = glm::min(m_rocket2LaunchTimer / kRampTime, 1.0f);
			float ascent = kAscentSpeed * ramp * dt;

			// Shared pivot: the rocket's current centre (moves up each frame)
			m_rocket2Center.y += ascent;
			glm::mat4 T    = glm::translate(glm::mat4(1.0f),  m_rocket2Center);
			glm::mat4 Tinv = glm::translate(glm::mat4(1.0f), -m_rocket2Center);
			glm::mat4 rot  = glm::rotate(glm::mat4(1.0f), kSpinSpeed * dt, glm::vec3(0.0f, 1.0f, 0.0f));
			glm::mat4 up   = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, ascent, 0.0f));
			glm::mat4 step = up * T * rot * Tinv; // rotate-around-pivot then ascend

			// Update flame emitter position to follow the rocket's tail
			if (m_rocketFlameParticleIndex != static_cast<size_t>(-1)) {
				auto& particles = m_render->GetParticles();
				if (m_rocketFlameParticleIndex < particles.size())
					particles[m_rocketFlameParticleIndex]->config.emitterPos =
						m_rocket2Center + glm::vec3(0.0f, 150.0f, 0.0f);
			}

			bool hide = (m_rocket2LaunchTimer > kHideAfter);
			for (auto& e : m_rocket2Entities) {
				if (!e.is_valid()) continue;
				if (hide) {
					e.set<EntityStatus>({ false, false });
					// Hide flame particles too
					if (m_rocketFlameParticleIndex != static_cast<size_t>(-1)) {
						auto& particles = m_render->GetParticles();
						if (m_rocketFlameParticleIndex < particles.size())
							particles[m_rocketFlameParticleIndex]->config.isVisible = false;
					}
				} else {
					auto* lt = &e.get_mut<LocalTransform>();
					lt->matrix = step * lt->matrix;
					e.modified<LocalTransform>();
				}
			}
		}
	}

	void level::Update(float dt) {
#ifndef STEER_PLAYER_ONLY
		mState->camera.InitializeGameplayCameras(mState->player.State());
#endif
		const bool acceptDriveInput = !mState->camera.FreeFlightOwnsDriveInput();
		UpdateGameplayInput(dt);
		if (m_winUiVisible) return;

		const bool canRespawnNow = !mState->player.State().isAlive && mState->player.State().controlEnabled;
		if (canRespawnNow && !m_respawnPromptVisible) {
			m_respawnPromptVisible = AddWidget(kRespawnPromptUiPath);
		} else if (!canRespawnNow && m_respawnPromptVisible) {
			RemoveWidget(kRespawnPromptUiPath);
			m_respawnPromptVisible = false;
		}

		UpdateGameplayObjects(dt, acceptDriveInput);

		// =========================================================
		// 长按 DEPLOY 键：急速状态下展开传送门；死亡时在尸体处原地复活
		// =========================================================
		const bool deployHeld = mState->player.State().controlEnabled && m_input->IsGameplayActionHeld("DEPLOY");
		auto cancelDeployPortalCharge = [&]() {
			if (!m_deployPortalCharging) {
				return;
			}

			CloseActivePortals(false);
		};

		if (deployHeld) {
			if (m_deployConsumedUntilRelease) {
				m_deployHoldTimer = 0.0f;
			}
			else {
				m_deployHoldTimer += dt;
			}
		}
		else {
			// 如果松开按键，或者根本没按，计时器立刻清零
			cancelDeployPortalCharge();
			m_deployHoldTimer = 0.0f;
			m_deployConsumedUntilRelease = false;
		}

		if (deployHeld && !m_deployConsumedUntilRelease && mState && mState->player.State().isAlive && m_hasCheckpoint && m_render && m_physics) {
			bool chargingPortalThisFrame = false;
			const uint32_t bikeBodyID = GetBikeBodyID();
			if (bikeBodyID != JPH::BodyID::cInvalidBodyID) {
				JPH::BodyInterface& bi = m_physics->GetJoltSystem()->GetBodyInterface();
				JPH::BodyID id(bikeBodyID);
				if (bi.IsAdded(id)) {
					const JPH::Vec3 currentVelocity = bi.GetLinearVelocity(id);
					const float horizontalSpeed = std::sqrt(
						currentVelocity.GetX() * currentVelocity.GetX() +
						currentVelocity.GetZ() * currentVelocity.GetZ());
					const bool isExtremeForDeploy = (mState->player.State().isExtremeSpeed || horizontalSpeed >= mState->player.State().ExtremeSpeedThreshold());

					if (isExtremeForDeploy) {
						const JPH::RVec3 currentPos = bi.GetPosition(id);
						const JPH::Quat currentRot = bi.GetRotation(id);
						const JPH::Vec3 currentFwd = currentRot.RotateAxisZ();
						const float currentYaw = std::atan2(-currentFwd.GetX(), -currentFwd.GetZ());
						const glm::vec3 entryForward = BikeForwardFromYaw(currentYaw);

						m_deployPortalEntryNormal = -entryForward;
						m_deployPortalEntryFloorCenter = glm::vec3(
							static_cast<float>(currentPos.GetX()) + entryForward.x * kDeployPortalDistance * m_bikeScale,
							static_cast<float>(currentPos.GetY()),
							static_cast<float>(currentPos.GetZ()) + entryForward.z * kDeployPortalDistance * m_bikeScale);
						m_deployPortalCheckpointBodyPos = glm::vec3(
							m_checkpointPos.x,
							m_checkpointPos.y - 3.5f,
							m_checkpointPos.z);
						m_deployPortalCheckpointForward = BikeForwardFromYaw(m_checkpointYaw);
						const bool wasDeployPortalCharging = m_deployPortalCharging;
						m_deployPortalCharging = true;
						if (!wasDeployPortalCharging) {
							mState->vehiclePresentation.BeginPortalOpening();
							if (m_audio) {
								m_audio->PlayOneShot("PortalPlacing1");
								m_audio->PlayOneShot("PortalPlacing2");
							}
						}

						const float progress = std::clamp(m_deployHoldTimer / kDeployPortalHoldDuration, 0.0f, 1.0f);
						const float easedProgress = SmoothStep01(progress);
						mState->vehiclePresentation.SetPortalOpeningProgress(easedProgress);
						const float portalScale = m_bikeScale * (kDeployPortalMinScale + (1.0f - kDeployPortalMinScale) * easedProgress);
						const float portalHalfHeight = kDeployPortalHeight * portalScale * 0.5f;
						const float portalVerticalOffset = kDeployPortalVerticalOffset * portalScale;
						const glm::vec3 entryCenter(
							m_deployPortalEntryFloorCenter.x,
							m_deployPortalEntryFloorCenter.y + portalHalfHeight + portalVerticalOffset,
							m_deployPortalEntryFloorCenter.z);
						const glm::mat4 entrySurface = MakeDeployPortalSurface(entryCenter, m_deployPortalEntryNormal, portalScale);

						const glm::vec3 checkpointCenter(
							m_deployPortalCheckpointBodyPos.x,
							m_deployPortalCheckpointBodyPos.y + portalHalfHeight + portalVerticalOffset,
							m_deployPortalCheckpointBodyPos.z);
						const glm::mat4 checkpointSurface = MakeDeployPortalSurface(checkpointCenter, m_deployPortalCheckpointForward, portalScale);

						const glm::vec3 checkpointExitPosition(
							m_deployPortalCheckpointBodyPos.x + m_deployPortalCheckpointForward.x * kDeployPortalExitOffset,
							m_deployPortalCheckpointBodyPos.y,
							m_deployPortalCheckpointBodyPos.z + m_deployPortalCheckpointForward.z * kDeployPortalExitOffset);
						const glm::vec3 entryExitPosition(
							m_deployPortalEntryFloorCenter.x + m_deployPortalEntryNormal.x * kDeployPortalExitOffset,
							m_deployPortalEntryFloorCenter.y,
							m_deployPortalEntryFloorCenter.z + m_deployPortalEntryNormal.z * kDeployPortalExitOffset);

						m_portals[0].enabled = true;
						m_portals[0].surfaceTransform = entrySurface;
						m_portals[0].inverseSurfaceTransform = glm::inverse(entrySurface);
						m_portals[0].exitSurfaceTransform = checkpointSurface;
						m_portals[0].inverseExitSurfaceTransform = glm::inverse(checkpointSurface);
						m_portals[0].exitPosition = checkpointExitPosition;
						m_portals[0].exitYaw = m_checkpointYaw;
						m_portals[0].previousLocalZ = 0.0f;
						m_portals[0].hasPreviousSample = false;

						m_portals[1].enabled = true;
						m_portals[1].surfaceTransform = checkpointSurface;
						m_portals[1].inverseSurfaceTransform = glm::inverse(checkpointSurface);
						m_portals[1].exitSurfaceTransform = entrySurface;
						m_portals[1].inverseExitSurfaceTransform = glm::inverse(entrySurface);
						m_portals[1].exitPosition = entryExitPosition;
						m_portals[1].exitYaw = BikeYawFromForward(m_deployPortalEntryNormal);
						m_portals[1].previousLocalZ = 0.0f;
						m_portals[1].hasPreviousSample = false;
						m_portalPairCooldown = 0.0f;

						const glm::vec3 entryCamera = entryCenter + m_deployPortalEntryNormal * kPortalCameraOffset + glm::vec3(0.0f, 0.8f, 0.0f);
						const glm::vec3 checkpointCamera = checkpointCenter + m_deployPortalCheckpointForward * kPortalCameraOffset + glm::vec3(0.0f, 0.8f, 0.0f);
						m_render->SetPortalPreviewPair(
							entrySurface,
							checkpointCamera,
							checkpointCamera + m_deployPortalCheckpointForward * kPortalCameraLookDistance,
							checkpointSurface,
							entryCamera,
							entryCamera + m_deployPortalEntryNormal * kPortalCameraLookDistance,
							glm::vec3(0.0f, 1.0f, 0.0f),
							80.0f);

						chargingPortalThisFrame = true;
						if (progress >= 1.0f) {
							m_deployHoldTimer = 0.0f;
							m_deployConsumedUntilRelease = true;
							m_deployPortalCharging = false;
							m_render->ClearCheckpointReplica();
							if (m_audio) {
								m_audio->PlayOneShot("PortalPlaced");
							}
							Toast("Portal Deployed");
						}
					}
				}
			}

			if (!chargingPortalThisFrame) {
				cancelDeployPortalCharge();
			}
		}
		else if (m_deployPortalCharging) {
			cancelDeployPortalCharge();
		}

		// Completing the opening above consumes this press. A dead player
		// can instead use the same hold to respawn in place.
		if (m_deployHoldTimer >= kDeployPortalHoldDuration && !m_deployConsumedUntilRelease) {
			bool deployActionHandled = false;
			if (canRespawnNow && m_scene && m_physics) {
				flecs::entity bikeEntity = m_bikeEntity;
				if (bikeEntity.is_valid()) {
					uint32_t bikeBodyID = JPH::BodyID::cInvalidBodyID;
					if (bikeEntity.has<PhysicsBody>()) bikeBodyID = bikeEntity.get<PhysicsBody>().bodyID;
					else if (bikeEntity.has<CompoundParent>()) bikeBodyID = bikeEntity.get<CompoundParent>().bodyID;

					if (bikeBodyID != JPH::BodyID::cInvalidBodyID) {
						JPH::BodyInterface& bi = m_physics->GetJoltSystem()->GetBodyInterface();
						JPH::BodyID id(bikeBodyID);

						// Death respawn is always in-place at the corpse, never at the checkpoint beacon.
						JPH::RVec3 respawnPos;
						JPH::Quat  uprightRot;

						JPH::RVec3 currentPos = bi.GetPosition(id);
						JPH::Quat currentRot = bi.GetRotation(id);
						JPH::Vec3 fwd = currentRot.RotateAxisZ();
						currentPos.SetY(currentPos.GetY() + m_bikeScale);

						float currentYaw = std::atan2(-fwd.GetX(), -fwd.GetZ());
						uprightRot = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), currentYaw + JPH::JPH_PI);
						respawnPos = currentPos;

						bi.SetPositionAndRotation(id, respawnPos, uprightRot, JPH::EActivation::Activate);
						bi.SetLinearVelocity(id, JPH::Vec3::sZero());
						bi.SetAngularVelocity(id, JPH::Vec3::sZero());

						if (m_rocketCameraActive) ReleaseRocketCamera(false);
						mState->camera.CancelPortal();
						mState->player.Respawn(currentYaw, glm::vec3(static_cast<float>(currentPos.GetX()), static_cast<float>(currentPos.GetY()), static_cast<float>(currentPos.GetZ())));
						if (m_externalTerrain) FollowBike();
						else mState->camera.ResetFollow();

						RemoveWidget(kRespawnPromptUiPath);
						m_respawnPromptVisible = false;

						printf("[Gameplay] Bike respawn triggered successfully!\n");
						deployActionHandled = true;
					}
				}
			}

			if (deployActionHandled) {
				m_deployHoldTimer = 0.0f;
				m_deployConsumedUntilRelease = true;
			}
			else if (mState && mState->player.State().isAlive) {
				m_deployHoldTimer = 0.0f;
			}
		}
		// =========================================================
		// ���µ�������
		if (m_bikeController) {
			m_bikeController->Update(dt, acceptDriveInput);
		}

		// ���Ʋ��� Debug ���� (ֻ��������ؿ�����Ҫ����Щ)
#ifndef NDEBUG
		if (m_externalTerrain) return;
		m_render->mDebugRenderer.DrawBox(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, 1.0f, 1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		m_render->mDebugRenderer.DrawLine(glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(3.0f, 5.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
		m_render->mDebugRenderer.DrawSphere(glm::vec3(-4.0f, 2.0f, 0.0f), 2.0f, glm::vec3(0.0f, 0.0f, 1.0f));
		m_render->mDebugRenderer.DrawCapsule(glm::vec3(0.0f, 2.0f, 5.0f), 1.0f, 1.5f, glm::vec3(1.0f, 1.0f, 0.0f));
#endif
	}

	void level::Shutdown() {
		if (m_render) {
			m_render->ClearCheckpointReplica();
			m_render->DisablePortalPreview();
		}
		RemoveWidget("Assets/ui/UFONews.ui.json");
		m_gasPickupEntities.clear();
		m_collectedGasPickupIndices.clear();
		if (m_input) {
			for (const auto& binding : kBikeKeys)
				m_input->UnmapKeyboardAction(binding.action, binding.key);
			m_input->MapKeyboardAction("MoveForward", GLFW_KEY_UP);
			m_input->MapKeyboardAction("MoveBackward", GLFW_KEY_DOWN);
		}
		m_rocketFlameParticleIndex = static_cast<size_t>(-1);

		RemoveWidget(kRespawnPromptUiPath);
		RemoveWidget(kAbilityUnlockUiPath);
		RemoveWidget(kWinUiPath);
		m_respawnPromptVisible = false;
		m_abilityUnlockPopupVisible = false;
		m_abilityUnlockPopupTimer = 0.0f;
		m_winUiVisible = false;
		m_winUiDelayTimer = -1.0f;
		m_previousAliveState = true;
		m_deployHoldTimer = 0.0f;
		m_checkpointCooldown = 0.0f;
		m_radioInputCooldown = 0.0f;
		m_deployConsumedUntilRelease = false;
		m_deployPortalCharging = false;
		m_deployPortalEntryFloorCenter = glm::vec3(0.0f);
		m_deployPortalEntryNormal = glm::vec3(0.0f, 0.0f, 1.0f);
		m_deployPortalCheckpointBodyPos = glm::vec3(0.0f);
		m_deployPortalCheckpointForward = glm::vec3(0.0f, 0.0f, -1.0f);
		if (mState) {
			ResetPortalCameraState();
			mState->vehiclePresentation.CancelPortalOpening();
			if (!m_externalTerrain) {
				mState->renderOverrides.iblEnabled.reset();
				ReleaseRocketCamera(false);
			}
		}
		m_bikeController.reset();
	}

} // namespace engine

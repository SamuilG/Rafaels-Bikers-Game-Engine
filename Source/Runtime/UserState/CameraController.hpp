#pragma once
#include "CameraState.hpp"
#include "CameraSettings.hpp"
#include "PlayerState.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>
#include <optional>

namespace engine {
class CameraController {
public:
    const CameraState& State() const { return ViewingFreeCamera() ? *mFreeCamera : mState; }
    const CameraState& PlayerCameraState() const { return mState; }
    const CameraState* FreeCameraState() const { return mFreeCamera ? &*mFreeCamera : nullptr; }
    void ResetForNewRun() { *this = CameraController{}; }
    // Opt in after the level has applied its authored camera and spawned the rider.
    // Both cameras live for the run. Only the selected one receives look/zoom input.
    void InitializeGameplayCameras(const PlayerState& player) {
        if (mFreeCamera || IsTakenOver()) return;
        mFreeCamera = mState;
        if (mState.mode == CameraMode::Free) {
            // Keep the authored view on screen and build the chase camera behind it.
            RequestFollow();
            mState.cameraFov = mState.targetFov;
            RefreshFollowPreview(player);
            mFreeFlightOwnsDriveInput = true;
        } else {
            // A follow-only start gets a stationary vantage above the initial orbit.
            mFreeCamera->mode = CameraMode::Free;
            mFreeCamera->thirdPersonMode = false;
            mFreeCamera->camera2world[3].y += 1.5f;
        }
    }
    bool ApplySettings(const CameraSettings& settings, const glm::mat4& freeTransform,
        const PlayerState& player) {
        if (IsTakenOver() || !settings.IsValid()) return false;
        if (settings.mode == CameraMode::Follow) {
            if (!std::isfinite(player.position.x) || !std::isfinite(player.position.y) ||
                !std::isfinite(player.position.z)) return false;
        } else {
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    if (!std::isfinite(freeTransform[column][row])) return false;
            for (int axis = 0; axis < 3; ++axis) {
                if (std::abs(freeTransform[axis][3]) > 0.0001f ||
                    std::abs(glm::dot(glm::vec3(freeTransform[axis]), glm::vec3(freeTransform[axis])) - 1.0f) > 0.001f)
                    return false;
                for (int other = axis + 1; other < 3; ++other)
                    if (std::abs(glm::dot(glm::vec3(freeTransform[axis]), glm::vec3(freeTransform[other]))) > 0.001f)
                        return false;
            }
            if (std::abs(freeTransform[3][3] - 1.0f) > 0.0001f ||
                std::abs(glm::determinant(glm::mat3(freeTransform)) - 1.0f) > 0.001f) return false;
        }
        RequestMode(settings.mode);
        mState.automaticFov = settings.automaticFov;
        mState.nearPlane = settings.nearPlane;
        mState.farPlane = settings.farPlane;
        mState.moveSpeed = settings.moveSpeed;
        mState.Yaw = mState.targetYaw = settings.yaw;
        mState.Pitch = mState.targetPitch = settings.pitch;
        mState.Distance = mState.targetDistance = settings.distance;
        mState.cameraRoll = mState.targetCameraRoll = 0.0f;
        mState.occlusionFadeEnabled = settings.occlusionFadeEnabled;
        mState.occlusionFadeCoverage = settings.occlusionFadeCoverage;
        mState.occlusionFadeSpeed = settings.occlusionFadeSpeed;
        mState.occlusionTargetHeight = settings.occlusionTargetHeight;
        mState.cameraFov = mState.targetFov = settings.automaticFov && settings.mode == CameraMode::Follow
            ? FollowFovForDistance(settings.distance) : settings.fov;
        if (settings.mode == CameraMode::Free) mState.camera2world = freeTransform;
        else {
            UseAutomaticFov(settings.automaticFov);
            RefreshFollowPreview(player);
        }
        return true;
    }
    // Rebuild an authoring preview from the current orbit without simulating
    // camera input, smoothing, timers, speed effects or portal transitions.
    bool RefreshFollowPreview(const PlayerState& player) {
        if (mState.mode != CameraMode::Follow || !mState.thirdPersonMode || mState.portalCameraActive)
            return false;
        if (!std::isfinite(player.position.x) || !std::isfinite(player.position.y) ||
            !std::isfinite(player.position.z)) return false;
        const glm::vec3 right(std::cos(mState.Yaw), 0.0f, -std::sin(mState.Yaw));
        mState.followTargetPos = FollowTarget(player, right);
        const glm::vec3 target = mState.followTargetPos + glm::vec3(0.0f, 1.6f, 0.0f);
        const glm::vec3 offset(
            mState.Distance * std::cos(mState.Pitch) * std::sin(mState.Yaw),
            mState.Distance * std::sin(mState.Pitch),
            mState.Distance * std::cos(mState.Pitch) * std::cos(mState.Yaw));
        const glm::vec3 position = target + offset;
        const glm::vec3 forward = glm::normalize(target - position);
        const glm::mat4 roll = glm::rotate(glm::mat4(1.0f), mState.cameraRoll, forward);
        const glm::vec3 up = glm::vec3(roll * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f));
        mState.camera2world = glm::inverse(glm::lookAt(position, target, up));
        return true;
    }
    bool RequestFollow() { return RequestMode(CameraMode::Follow); }
    bool RequestFree() { return RequestMode(CameraMode::Free); }
    bool ToggleGameplayCamera() {
        if (IsTakenOver()) return false;
        if (mFreeCamera && mState.mode == CameraMode::Follow) {
            mFreeFlightOwnsDriveInput = !mFreeFlightOwnsDriveInput;
            return true;
        }
        if (mState.mode == CameraMode::Free) return RequestFollow();
        if (!RequestFree()) return false;
        mFreeFlightOwnsDriveInput = true;
        return true;
    }
    bool FreeFlightOwnsDriveInput() const {
        return mFreeFlightOwnsDriveInput && State().mode == CameraMode::Free;
    }
    void SetFollowTarget(const glm::vec3& target) { mState.followTargetPos = target; }
    void HoldAutoAlign() { mState.cameraIdleTimer = 0.0f; }
    float FollowScrollDelta(float steps) const {
        if (steps == 0.0f || !std::isfinite(steps)) return 0.0f;
        const float distance = std::clamp(mState.targetDistance, 2.0f, 70.0f);
        const float requested = std::clamp(distance * std::pow(1.32f, steps), 2.0f, 70.0f);
        return requested - distance;
    }
    void SetOrbit(float yaw, float pitch, float distance, bool snap = false) {
        if (IsTakenOver()) return;
        mState.targetYaw = yaw;
        mState.targetPitch = std::clamp(pitch, glm::radians(-85.0f), glm::radians(85.0f));
        mState.targetDistance = std::clamp(distance, 2.0f, 70.0f);
        HoldAutoAlign();
        if (snap) {
            mState.Yaw = mState.targetYaw;
            mState.Pitch = mState.targetPitch;
            mState.Distance = mState.targetDistance;
        }
    }
    void SetFov(float degrees) {
        if (mState.mode == CameraMode::Cinematic || !std::isfinite(degrees)) return;
        auto& camera = ViewingFreeCamera() ? *mFreeCamera : mState;
        camera.targetFov = std::clamp(degrees, 10.0f, 120.0f);
        // Free-camera lens edits should not disable the follow camera's distance mapping.
        if (!ViewingFreeCamera() && mBaseMode == CameraMode::Follow) UseAutomaticFov(false);
    }
    void UseAutomaticFov(bool enabled) {
        if (mState.mode == CameraMode::Cinematic) return;
        if (ViewingFreeCamera()) {
            mFreeCamera->automaticFov = enabled;
            return;
        }
        mState.automaticFov = enabled;
        if (enabled) mFollowManualFov.reset();
        else mFollowManualFov = mState.targetFov;
    }

    void SetOcclusionFadeEnabled(bool enabled) {
        mState.occlusionFadeEnabled = enabled;
    }

    bool SetMoveSpeed(float speed) {
        if (IsTakenOver() || !std::isfinite(speed)) return false;
        mState.moveSpeed = std::clamp(speed, CameraState::kMinMoveSpeed, CameraState::kMaxMoveSpeed);
        if (mFreeCamera) mFreeCamera->moveSpeed = mState.moveSpeed;
        return true;
    }

    void SetOcclusionFadeCoverage(float coverage) {
        mState.occlusionFadeCoverage = std::clamp(coverage, 0.0f, 1.0f);
    }

    void SetOcclusionFadeSpeed(float speed) {
        mState.occlusionFadeSpeed = std::clamp(speed, 0.1f, 30.0f);
    }

    void SetOcclusionTargetHeight(float height) {
        mState.occlusionTargetHeight = std::clamp(height, 0.0f, 3.0f);
    }
    bool SetFreeTransform(const glm::mat4& transform) {
        if (State().mode != CameraMode::Free) return false;
        (ViewingFreeCamera() ? *mFreeCamera : mState).camera2world = transform;
        return true;
    }
    bool BeginCinematic() {
        if (mState.mode == CameraMode::Cinematic) return true;
        CancelPortal();
        mCinematicReturn = mState;
        mState.mode = CameraMode::Cinematic;
        mState.thirdPersonMode = false;
        return true;
    }
    bool SetCinematicTransform(const glm::mat4& transform) {
        if (mState.mode != CameraMode::Cinematic) return false;
        mState.camera2world = transform;
        return true;
    }
    bool SetCinematicTransform(const glm::mat4& transform, float fovDegrees) {
        if (mState.mode != CameraMode::Cinematic || !std::isfinite(fovDegrees) ||
            fovDegrees < 10.0f || fovDegrees > 120.0f) return false;
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                if (!std::isfinite(transform[column][row])) return false;
        // The director samples the pose and vertical lens at the same instant.
        mState.camera2world = transform;
        mState.cameraFov = mState.targetFov = fovDegrees;
        return true;
    }
    void EndCinematic() {
        if (mState.mode != CameraMode::Cinematic) return;
        mState = mCinematicReturn;
        mBaseMode = mState.mode;
    }
    std::optional<glm::mat4> PortalExitBackfaceToSkip() const {
        if (!mExitCrossing || ViewingFreeCamera()) return std::nullopt;
        return mExitCrossing->surface;
    }
    void CancelPortal() {
        mExitCrossing.reset();
        mState.portalCameraActive = false;
        mState.portalCameraTimer = 0.0f;
        mState.portalCameraBoomLength = 0.0f;
        mState.portalCameraStartSide = 1.0f;
        mState.portalCameraHandoffDistance = 0.20f;
        mState.portalCameraPosition = glm::vec3(0.0f);
        mState.portalCameraTargetPosition = glm::vec3(0.0f);
        mState.portalCameraBoomOffset = glm::vec3(0.0f);
        mState.portalCameraEntrySurface = glm::mat4(1.0f);
        mState.portalCameraExitSurface = glm::mat4(1.0f);
        mState.portalCameraInverseExitSurface = glm::mat4(1.0f);
        if (mState.mode == CameraMode::Portal) {
            mState.mode = mBaseMode;
            mState.thirdPersonMode = mBaseMode == CameraMode::Follow;
        }
    }
    void ResetFollow() {
        mExitCrossing.reset();
        const CameraState previous = mState;
        const glm::vec3 target = mState.followTargetPos;
        mState = CameraState{};
        mState.followTargetPos = target;
        RestoreFollowLens();
        mState.cameraFov = mState.targetFov;
        mState.nearPlane = previous.nearPlane;
        mState.farPlane = previous.farPlane;
        mState.moveSpeed = previous.moveSpeed;
        mState.occlusionFadeEnabled = previous.occlusionFadeEnabled;
        mState.occlusionFadeCoverage = previous.occlusionFadeCoverage;
        mState.occlusionFadeSpeed = previous.occlusionFadeSpeed;
        mState.occlusionTargetHeight = previous.occlusionTargetHeight;
        mState.camera2world = glm::inverse(glm::lookAt(target + glm::vec3(0.0f,1.6f,5.0f),
            target + glm::vec3(0.0f,1.6f,0.0f), glm::vec3(0.0f,1.0f,0.0f)));
        mBaseMode = CameraMode::Follow;
        mFreeFlightOwnsDriveInput = false;
    }
    bool ApplyTeleportPose(const glm::mat4& pose, const glm::vec3& target, float distance) {
        if (mState.mode == CameraMode::Cinematic) return false;
        CancelPortal();
        mState.mode = mBaseMode;
        mState.thirdPersonMode = mBaseMode == CameraMode::Follow;
        mState.camera2world = pose;
        mState.followTargetPos = target;
        const glm::vec3 offset = normalize_or(glm::vec3(pose[3]) - target - glm::vec3(0,1.6f,0),
            glm::vec3(pose[2]));
        mState.Distance = mState.targetDistance = std::max(distance, 0.1f);
        mState.Yaw = mState.targetYaw = std::atan2(offset.x, offset.z);
        mState.Pitch = mState.targetPitch = std::asin(std::clamp(offset.y, -1.0f, 1.0f));
        HoldAutoAlign();
        return true;
    }
    bool BeginPortal(const PortalCameraRequest& request) {
        if (mState.mode == CameraMode::Cinematic) return false;
        const bool following = mState.mode == CameraMode::Follow;
        const float cap = std::max(0.1f, mState.Distance > 0.1f ? mState.Distance : mState.targetDistance);
        if (request.teleportImmediately) {
            const float preservedDistance = std::max(mState.Distance, 0.1f);
            const float preservedTargetDistance = std::max(mState.targetDistance, 0.1f);
            glm::mat4 mapped = request.portalMap * mState.camera2world;
            const glm::vec3 target = request.mappedFollowTarget + glm::vec3(0,1.6f,0);
            // The target already includes this physics step and exit clearance.
            // Subtracting it from the previous eye would rotate a short chase
            // boom by the distance travelled in one frame.
            if (following) {
                mExitCrossing = ExitCrossing{request.exitSurface, glm::vec3(mapped[3])};
                mapped[3] = glm::vec4(target + glm::vec3(mapped[2]) * preservedDistance, 1.0f);
                mState.camera2world = mapped;
                mState.followTargetPos = request.mappedFollowTarget;
                RotateFollowOrbit(request.portalMap);
                UpdateExitCrossing(0.0f);
                return true;
            }
            mapped[3] += glm::vec4(request.exitCorrection, 0.0f);
            const glm::vec3 offset = glm::vec3(mapped[3]) - target;
            mapped[3] = glm::vec4(
                target + normalize_or(offset, glm::vec3(mapped[2])) * preservedDistance,
                1.0f);
            const bool applied = ApplyTeleportPose(mapped, request.mappedFollowTarget, preservedDistance);
            if (applied) {
                // Extreme-speed traversal is a rigid-space transform. Preserve
                // both sides of the distance interpolator so the portal itself
                // cannot introduce a zoom pulse or restart the chase-camera blend.
                mState.Distance = preservedDistance;
                mState.targetDistance = preservedTargetDistance;
            }
            return applied;
        }
        CancelPortal();
        mState.mode = CameraMode::Portal;
        mState.thirdPersonMode = true;
        mState.portalCameraActive = true;
        mState.followTargetPos = request.mappedFollowTarget;
        mState.portalCameraEntrySurface = request.entrySurface;
        mState.portalCameraExitSurface = request.exitSurface;
        mState.portalCameraInverseExitSurface = glm::inverse(request.exitSurface);
        mState.portalCameraHandoffDistance = std::max(request.cameraHandoffDistance, 0.0f);
        const glm::mat4 exitToEntry = request.entrySurface * portal_half_turn() * glm::inverse(request.exitSurface);
        mState.portalCameraTargetPosition = transform_point(exitToEntry, request.mappedFollowTarget + glm::vec3(0,1.6f,0));
        const glm::vec3 previousEye = glm::vec3(mState.camera2world[3]);
        const glm::vec3 offset = following ? glm::vec3(mState.camera2world[2]) :
            previousEye - mState.portalCameraTargetPosition;
        const float distance = following ? cap : std::clamp(glm::length(offset), 0.1f, cap);
        const glm::vec3 direction = normalize_or(offset, glm::vec3(mState.camera2world[2]));
        mState.portalCameraBoomOffset = direction * distance;
        mState.portalCameraPosition = mState.portalCameraTargetPosition + mState.portalCameraBoomOffset;
        mState.portalCameraBoomLength = distance;
        mState.Distance = mState.targetDistance = distance;
        if (!following) {
            mState.Yaw = mState.targetYaw = std::atan2(direction.x, direction.z);
            mState.Pitch = mState.targetPitch = std::asin(std::clamp(direction.y, -1.0f, 1.0f));
        }
        const float side = transform_point(glm::inverse(request.entrySurface),
            following ? previousEye : mState.portalCameraPosition).z;
        mState.portalCameraStartSide = side < 0.0f ? -1.0f : 1.0f;
        HoldAutoAlign();
        return true;
    }
    void Update(float dt, const CameraInput& controls, const PlayerState& player) {
        if (mState.mode == CameraMode::Cinematic || !std::isfinite(dt) || dt <= 0.0f) return;
        const float aElapsedTime = std::min(dt, 0.05f);
        if (ViewingFreeCamera()) {
            UpdateFreePose(*mFreeCamera, controls, aElapsedTime);
            if (controls.fovDelta != 0.0f) SetFov(mFreeCamera->targetFov + controls.fovDelta);
            mFreeCamera->cameraFov += (mFreeCamera->targetFov - mFreeCamera->cameraFov) * (6.0f * aElapsedTime);
        }
        // Keep the rider's orbit, speed effects and portal traversal live off screen.
        const CameraInput input = ViewingFreeCamera() ? CameraInput{} : controls;
        const float dx = input.lookDelta.x, dy = input.lookDelta.y;
        if (mState.thirdPersonMode) {
            glm::vec3 right(std::cos(mState.Yaw), 0.0f, -std::sin(mState.Yaw));
            if (mState.portalCameraActive) {
                const glm::mat4 entryToExit = mState.portalCameraExitSurface * portal_half_turn() *
                    glm::inverse(mState.portalCameraEntrySurface);
                right = transform_vector(entryToExit, right);
                right.y = 0.0f;
                right = normalize_or(right, glm::vec3(std::cos(mState.Yaw), 0.0f, -std::sin(mState.Yaw)));
            }
            mState.followTargetPos = FollowTarget(player, right);
        }
        auto& cam = mState.camera2world;
        if (input.fovDelta != 0.0f) SetFov(mState.targetFov + input.fovDelta);
        const bool autoFollowLens = mBaseMode == CameraMode::Follow && mState.automaticFov;
        const bool trackOrbitLens = autoFollowLens && mState.thirdPersonMode &&
            !player.isExtremeSpeed && !mState.portalCameraActive;
        const float previousDistance = mState.Distance;
	if (mState.thirdPersonMode)
	{
		if (player.isExtremeSpeed) {
			float transitionSpeed = 7.5f;
			mState.targetDistance += (0.5f - mState.targetDistance) * transitionSpeed * aElapsedTime;
			if (autoFollowLens) mState.targetFov += (120.0f - mState.targetFov) * transitionSpeed * aElapsedTime;
		}
		else {
			if (mState.targetDistance < 2.0f) {
				float recoverySpeed = 4.0f;
				mState.targetDistance += (2.0f - mState.targetDistance) * recoverySpeed * aElapsedTime;
			}
			if (input.distanceDelta != 0.0f) {
				mState.targetDistance = std::clamp(mState.targetDistance + input.distanceDelta, 2.0f, 70.0f);
			}
			constexpr float kPortalAutoPullActivationDistance = 8.0f;
			if (mState.portalCameraActive && mState.Distance > kPortalAutoPullActivationDistance) {
				constexpr float kPortalAutoPullPerMeter = 5.25f;
				const glm::vec3 portalRealTarget = mState.followTargetPos + glm::vec3(0.0f, 1.6f, 0.0f);
				const glm::vec3 exitLocalTarget = transform_point(
					glm::inverse(mState.portalCameraExitSurface),
					portalRealTarget);
				const float exitTravel = std::max(0.0f, exitLocalTarget.z - 0.04f);
				const float pullStartDistance = std::max(mState.portalCameraBoomLength, mState.targetDistance);
				const float pulledDistance = std::clamp(
					pullStartDistance - exitTravel * kPortalAutoPullPerMeter,
					kPortalAutoPullActivationDistance,
					70.0f);
				mState.targetDistance = std::min(mState.targetDistance, pulledDistance);
			}
			if (autoFollowLens) mState.targetFov = FollowFovForDistance(mState.targetDistance);
		}
		mState.targetFov = std::clamp(mState.targetFov, 10.0f, 120.0f);
		bool hasCameraInput = (std::abs(dx) > 0.001f || std::abs(dy) > 0.001f);
        if (input.holdAutoAlign) mState.cameraIdleTimer = 0.0f;
		if (hasCameraInput)
		{
			mState.cameraIdleTimer = 0.0f;
			mState.targetYaw -= dx;
			mState.targetPitch += dy;
			float const max_pitch = glm::radians(85.0f);
			mState.targetPitch = glm::clamp(mState.targetPitch, -max_pitch, max_pitch);
		}
		else
		{
			mState.cameraIdleTimer += aElapsedTime;
		}
		float autoAlignDelay = 0.5f;
		float minAlignSpeed = 2.0f;
		if (!mState.portalCameraActive && !input.holdAutoAlign &&
			(mState.cameraIdleTimer > autoAlignDelay || player.isExtremeSpeed) &&
			std::abs(player.ReferenceSpeed()) > minAlignSpeed) {
			float fullEffectDist = 2.0f;
			float noEffectDist = 20.0f;
			float distanceFactor = 1.0f - glm::clamp((mState.Distance - fullEffectDist) / (noEffectDist - fullEffectDist), 0.0f, 1.0f);
			if (distanceFactor > 0.001f) {
				float diff = player.bikeYaw - mState.targetYaw;
				while (diff > glm::pi<float>())  diff -= 2.0f * glm::pi<float>();
				while (diff < -glm::pi<float>()) diff += 2.0f * glm::pi<float>();
				float baseAlignSpeed = 3.0f;
				if (player.isExtremeSpeed) {
					baseAlignSpeed = 8.0f;
				}
				float alignSpeed = baseAlignSpeed * distanceFactor;
				mState.targetYaw += diff * alignSpeed * aElapsedTime;
				float defaultPitch = glm::radians(15.0f);
				mState.targetPitch += (defaultPitch - mState.targetPitch) * alignSpeed * aElapsedTime;
			}
		}
		float smoothness = 6.0f;
		mState.Yaw += (mState.targetYaw - mState.Yaw) * smoothness * aElapsedTime;
		mState.Pitch += (mState.targetPitch - mState.Pitch) * smoothness * aElapsedTime;
		mState.Distance += (mState.targetDistance - mState.Distance) * smoothness * aElapsedTime;
		float rollMultiplier = 0.6f;
		if (player.isExtremeSpeed) {
			mState.targetCameraRoll = player.bikeLeanAngle * rollMultiplier;
		}
		else {
			mState.targetCameraRoll = 0.0f;
		}
		mState.cameraRoll += (mState.targetCameraRoll - mState.cameraRoll) * smoothness * aElapsedTime;
		glm::vec3 char_pos = mState.followTargetPos;
		glm::vec3 eye_offset(0.f, 1.6f, 0.f);
		glm::vec3 target_pos = char_pos + eye_offset;
		glm::vec3 offset;
		offset.x = mState.Distance * std::cos(mState.Pitch) * std::sin(mState.Yaw);
		offset.y = mState.Distance * std::sin(mState.Pitch);
		offset.z = mState.Distance * std::cos(mState.Pitch) * std::cos(mState.Yaw);
		glm::vec3 cam_pos = target_pos + offset;
		if (mState.portalCameraActive) {
			mState.portalCameraTimer += aElapsedTime;
			const glm::vec3 realTargetPos = target_pos;
			const glm::mat4 exitToEntry = mState.portalCameraEntrySurface *
				portal_half_turn() *
				glm::inverse(mState.portalCameraExitSurface);
			const glm::vec3 perceivedTargetPos = transform_point(exitToEntry, realTargetPos);
			mState.portalCameraTargetPosition = perceivedTargetPos;
			const glm::vec3 requestedBoomOffset = offset;
			const float requestedBoomLength = std::max(0.1f, glm::length(requestedBoomOffset));
			const float storedBoomLength = glm::length(mState.portalCameraBoomOffset);
			glm::vec3 boomDir = normalize_or(mState.portalCameraBoomOffset, requestedBoomOffset);
			if (hasCameraInput || mBaseMode == CameraMode::Follow) {
				boomDir = normalize_or(requestedBoomOffset, mState.portalCameraBoomOffset);
			}
			float lockedBoomLength = mState.portalCameraBoomLength > 0.1f ?
				mState.portalCameraBoomLength :
				std::max(0.1f, storedBoomLength > 0.1f ? storedBoomLength : requestedBoomLength);
			lockedBoomLength = std::min(lockedBoomLength, std::max(0.1f, mState.Distance));
			mState.portalCameraBoomLength = lockedBoomLength;
			mState.portalCameraBoomOffset = boomDir * lockedBoomLength;
			mState.Distance = lockedBoomLength;
			mState.targetDistance = std::min(mState.targetDistance, lockedBoomLength);
			const glm::vec3 portalSideCamPos = mState.portalCameraTargetPosition + mState.portalCameraBoomOffset;
			mState.portalCameraPosition = portalSideCamPos;
			target_pos = mState.portalCameraTargetPosition;
			cam_pos = mState.portalCameraPosition;
			const glm::mat4 entryInverse = glm::inverse(mState.portalCameraEntrySurface);
			const float cameraEntryLocalZ = glm::vec3(entryInverse * glm::vec4(cam_pos, 1.0f)).z;
			const float signedEntryDistance = mState.portalCameraStartSide * cameraEntryLocalZ;
			// Near-plane safety takes priority over presentation timing. Delaying the
			// handoff here leaves the portal quad between the camera and its near plane.
			if (signedEntryDistance <= mState.portalCameraHandoffDistance) {
				const glm::mat4 entryToExit = mState.portalCameraExitSurface *
					portal_half_turn() *
					entryInverse;
				glm::vec3 exitCamPos = transform_point(entryToExit, cam_pos);
				glm::vec3 exitOffset = exitCamPos - realTargetPos;
				const float rawExitDistance = glm::length(exitOffset);
				const glm::vec3 fallbackExitOffset = transform_vector(entryToExit, mState.portalCameraBoomOffset);
				exitOffset = normalize_or(exitOffset, fallbackExitOffset);
				const float currentBoomDistance = std::max(
					0.1f,
					std::min(
						mState.Distance,
						mState.portalCameraBoomLength > 0.1f ? mState.portalCameraBoomLength : mState.Distance));
				const float exitDistance = std::min(std::max(rawExitDistance, 0.1f), currentBoomDistance);
				exitCamPos = realTargetPos + exitOffset * exitDistance;
				mState.Distance = exitDistance;
				mState.targetDistance = exitDistance;
				if (mBaseMode == CameraMode::Follow) {
					RotateFollowOrbit(entryToExit);
				} else {
					mState.Yaw = mState.targetYaw = std::atan2(exitOffset.x, exitOffset.z);
					mState.Pitch = mState.targetPitch = std::asin(glm::clamp(exitOffset.y, -1.0f, 1.0f));
				}
                const ExitCrossing crossing{mState.portalCameraExitSurface, glm::vec3(entryToExit * cam[3])};
                CancelPortal();
                if (mState.mode == CameraMode::Follow) mExitCrossing = crossing;
				target_pos = realTargetPos;
				cam_pos = exitCamPos;
			}
		}
		glm::vec3 forwardDir = glm::normalize(target_pos - cam_pos);
		glm::vec3 globalUp(0.f, 1.f, 0.f);
		glm::mat4 rollTransform = glm::rotate(glm::mat4(1.0f), mState.cameraRoll, forwardDir);
		glm::vec3 dynamicUp = glm::vec3(rollTransform * glm::vec4(globalUp, 0.0f));
		glm::mat4 view_matrix = glm::lookAt(cam_pos, target_pos, dynamicUp);
		cam = glm::inverse(view_matrix);
	}
        else {
            UpdateFreePose(mState, input, aElapsedTime);
        }
        UpdateExitCrossing(dt);
        const float lensStep = 6.0f * aElapsedTime;
        if (trackOrbitLens) {
            // Follow the nonlinear curve at the rendered distance and ease out any lens
            // offset left by a mode switch, portal handoff or the extreme-speed camera.
            const float lensOffset = mState.cameraFov - FollowFovForDistance(previousDistance);
            mState.cameraFov = std::clamp(FollowFovForDistance(mState.Distance)
                + lensOffset * (1.0f - lensStep), 10.0f, 120.0f);
        } else {
            mState.cameraFov += (mState.targetFov - mState.cameraFov) * lensStep;
        }
    }
private:
    bool ViewingFreeCamera() const {
        return mFreeCamera && mFreeFlightOwnsDriveInput && mState.mode != CameraMode::Cinematic;
    }
    static void UpdateFreePose(CameraState& camera, const CameraInput& input, float dt) {
        auto& cam = camera.camera2world;
        if (input.lookDelta.x != 0.0f || input.lookDelta.y != 0.0f) {
            const glm::vec4 position = cam[3];
            cam[3] = glm::vec4(0,0,0,1);
            cam = glm::rotate(glm::mat4(1.0f), -input.lookDelta.x, glm::vec3(0,1,0)) * cam;
            cam[3] = position;
            cam = glm::rotate(cam, -input.lookDelta.y, glm::vec3(1,0,0));
        }
        if (input.allowFreeMovement) cam = glm::translate(cam, input.localMove * dt);
    }
    // Handoff can precede the eye crossing the exit plane by a few centimetres.
    // Only the newly entered surface may be hidden, and only on the way out.
    struct ExitCrossing {
        glm::mat4 surface;
        glm::vec3 previousEye;
        float age = 0.0f;
    };
    void UpdateExitCrossing(float dt) {
        if (!mExitCrossing) return;
        auto& crossing = *mExitCrossing;
        const glm::vec3 normal = glm::normalize(glm::vec3(crossing.surface[2]));
        const glm::vec3 eye(mState.camera2world[3]);
        const float depth = glm::dot(eye - glm::vec3(crossing.surface[3]), normal);
        const bool approaching = glm::dot(eye - crossing.previousEye, normal) > 0.0f &&
            glm::dot(glm::vec3(mState.camera2world[2]), normal) < 0.0f;
        if (!approaching || depth >= 0.0f || depth < -0.5f || crossing.age >= 0.2f) {
            mExitCrossing.reset();
            return;
        }
        // An immediate warp precedes the regular camera update in the same tick.
        // Keep the mapped pre-step eye until that update consumes the motion.
        if (dt > 0.0f) {
            crossing.previousEye = eye;
            crossing.age += dt;
        }
    }
    void RotateFollowOrbit(const glm::mat4& portalMap) {
        // Upright doors rotate both ends of an in-progress orbit by the same yaw.
        const float yaw = std::atan2(portalMap[2].x, portalMap[2].z);
        mState.Yaw += yaw;
        mState.targetYaw += yaw;
    }
    bool IsTakenOver() const { return mState.mode == CameraMode::Portal || mState.mode == CameraMode::Cinematic; }
    bool RequestMode(CameraMode mode) {
        if (IsTakenOver()) return false;
        mExitCrossing.reset();
        if (mode == CameraMode::Follow && mBaseMode != CameraMode::Follow) RestoreFollowLens();
        mBaseMode = mState.mode = mode;
        mState.thirdPersonMode = mode == CameraMode::Follow;
        mFreeFlightOwnsDriveInput = false;
        HoldAutoAlign();
        return true;
    }
    static glm::vec3 FollowTarget(const PlayerState& player, const glm::vec3& right) {
        // Scale the over-the-shoulder aim point with the rider. Portal and
        // orbit cameras both add their 1.6 m eye offset to this target.
        return player.position + right * player.bikeScale +
            glm::vec3(0.0f, 0.6f * player.bikeScale - 1.6f, 0.0f);
    }
    static float FollowFovForDistance(float distance) {
        constexpr float minDistance = 2.0f, defaultDistance = 5.0f, maxDistance = 70.0f;
        constexpr float nearFov = 100.0f, farFov = 20.0f;
        constexpr float degreesPerMeter = (nearFov - farFov) / (maxDistance - minDistance);
        const float orbitDistance = std::clamp(distance, minDistance, maxDistance);
        if (orbitDistance <= defaultDistance)
            return nearFov - degreesPerMeter * (orbitDistance - minDistance);

        // Ease the visible half-height at the rider's depth toward the far framing.
        // Interpolating this span keeps the rider shrinking throughout the pullback.
        constexpr float defaultFov = nearFov - degreesPerMeter * (defaultDistance - minDistance);
        static const float defaultHalfHeight = defaultDistance * std::tan(glm::radians(defaultFov * 0.5f));
        static const float farHalfHeight = maxDistance * std::tan(glm::radians(farFov * 0.5f));
        constexpr float travel = maxDistance - defaultDistance;
        constexpr float easeDistance = 7.5f;
        const float beyondDefault = orbitDistance - defaultDistance;
        const float framing = (beyondDefault / (beyondDefault + easeDistance)) * ((travel + easeDistance) / travel);
        const float halfHeight = std::lerp(defaultHalfHeight, farHalfHeight, framing);
        return glm::degrees(2.0f * std::atan(halfHeight / orbitDistance));
    }
    void RestoreFollowLens() {
        mState.automaticFov = !mFollowManualFov.has_value();
        mState.targetFov = mFollowManualFov.value_or(FollowFovForDistance(mState.targetDistance));
    }
    static glm::mat4 portal_half_turn() {
        return glm::rotate(glm::mat4(1.0f), glm::pi<float>(), glm::vec3(0,1,0));
    }
    static glm::vec3 transform_point(const glm::mat4& matrix, const glm::vec3& point) {
        return glm::vec3(matrix * glm::vec4(point, 1.0f));
    }
    static glm::vec3 transform_vector(const glm::mat4& matrix, const glm::vec3& vector) {
        return glm::vec3(matrix * glm::vec4(vector, 0.0f));
    }
    static glm::vec3 normalize_or(const glm::vec3& value, const glm::vec3& fallback) {
        const float length = glm::dot(value, value);
        if (length > 0.0001f) return value / std::sqrt(length);
        const float fallbackLength = glm::dot(fallback, fallback);
        return fallbackLength > 0.0001f ? fallback / std::sqrt(fallbackLength) : glm::vec3(0,0,1);
    }
    CameraState mState;
    std::optional<CameraState> mFreeCamera;
    CameraState mCinematicReturn;
    std::optional<ExitCrossing> mExitCrossing;
    std::optional<float> mFollowManualFov;
    CameraMode mBaseMode = CameraMode::Follow;
    bool mFreeFlightOwnsDriveInput = false;
};
} // namespace engine

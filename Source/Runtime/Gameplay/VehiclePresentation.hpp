#pragma once

#include "../Renderer/RenderUtilities/SceneEffects.hpp"
#include "../Scene/PortalShardEmitter.hpp"
#include "../UserState/FrameExecution.hpp"
#include "../UserState/LevelState.hpp"
#include "../UserState/PlayerState.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace engine {

// Demo-specific interpretation of vehicle state. Updated by the simulation
// owner, independently of swapchain acquisition or whether a frame is drawn.
class VehiclePresentation final {
public:
    const SceneEffects& State() const { return mState; }

    void ResetForNewRun() {
        const uint32_t openingSequence = mState.portalOpeningSequence;
        const uint32_t crossingSequence = mState.portalShardCrossingSequence;
        mState = SceneEffects{};
        mState.portalOpeningSequence = openingSequence;
        mState.portalShardCrossingSequence = crossingSequence;
        mPortalTraversalStarted = false;
        mNewlyOpenedTimeRemaining = 0.0f;
    }

    void BeginPortalOpening() {
        ++mState.portalOpeningSequence;
        mState.portalOpeningAge = 0.0f;
        mState.portalCrossingShardAge = -1.0f;
        mState.portalFilter = {};
        mNewlyOpenedTimeRemaining = 0.0f;
    }

    void SetPortalOpeningProgress(float progress) {
        auto& filter = mState.portalFilter;
        if (filter.fadeElapsed >= 0.0f) return;
        if (filter.opening < 1.0f && progress >= 1.0f)
            mNewlyOpenedTimeRemaining = kNewlyOpenedPortalDuration;
        filter.opening = progress;
    }

    void FadePortalFilter() {
        mNewlyOpenedTimeRemaining = 0.0f;
        if (mState.portalFilter.fadeElapsed < 0.0f)
            mState.portalFilter.fadeElapsed = 0.0f;
    }

    void OnPortalTraversal(const glm::vec3& feetAtExit, bool highSpeed = false) {
        if (highSpeed && mNewlyOpenedTimeRemaining > 0.0f) {
            mState.portalFilter.highSpeedCrossing = true;
            mState.portalFilter.fadeElapsed = 0.0f;
            mNewlyOpenedTimeRemaining = 0.0f;
        } else {
            // An older door can still have its opening tint on the approach.
            // Clear that tint on a fast crossing without starting a new fade.
            if (highSpeed && !mState.portalFilter.highSpeedCrossing)
                mState.portalFilter.opening = 0.0f;
            FadePortalFilter();
        }
        mState.portalWave = {feetAtExit, 0.0f};
        mState.portalCrossingShardAge = 0.0f;
        ++mState.portalShardCrossingSequence;
        mPortalTraversalStarted = true;
    }

    void CancelPortalOpening() {
        mState.portalOpeningAge = -1.0f;
        FadePortalFilter();
    }

    void Update(float dt, const PlayerState& player, const LevelState& level,
        const FrameExecution& frame, std::uint64_t entityId, std::uint32_t bodyId) {
        // A completed reload gets its own reset and no partial old-world frame.
        if (frame.reloadHandled) return;

        mState.subjectAlive = player.isAlive;
        mState.subjectEntityId = entityId;
        mState.deathFactor = player.deathFactor;
        mState.portalTransition = BuildPortalTransition(level, entityId, bodyId);

        if (!frame.runSimulationSystems || !std::isfinite(dt) || dt <= 0.0f) return;
        const float speed = std::isfinite(player.bikeSpeed) ? std::abs(player.ReferenceSpeed()) : 0.0f;
        const float target = std::clamp((speed - 20.0f) / 20.0f, 0.0f, 1.0f);
        // Preserve the previous 5*dt response, while keeping long frames bounded.
        mState.speedFactor += (target - mState.speedFactor) * std::min(5.0f * dt, 1.0f);
        mState.portalEffectTime += dt;
        const bool justTraversed = mPortalTraversalStarted;
        mPortalTraversalStarted = false;
        if (!justTraversed && mState.portalWave.age >= 0.0f) {
            mState.portalWave.age += dt;
            if (mState.portalWave.age >= kPortalWaveMaxDuration) mState.portalWave = {};
        }
        if (!player.isAlive || bodyId == UINT32_MAX) {
            mState.portalOpeningAge = -1.0f;
            mState.portalCrossingShardAge = -1.0f;
            mState.portalFilter = {};
            mNewlyOpenedTimeRemaining = 0.0f;
            return;
        }
        mNewlyOpenedTimeRemaining = std::max(0.0f, mNewlyOpenedTimeRemaining - dt);
        if (mState.portalOpeningAge >= 0.0f) {
            mState.portalOpeningAge += dt;
            if (mState.portalOpeningAge >= PortalShardEmitter::kMaxDuration)
                mState.portalOpeningAge = -1.0f;
        }
        if (!justTraversed && mState.portalCrossingShardAge >= 0.0f) {
            mState.portalCrossingShardAge += dt;
            if (mState.portalCrossingShardAge >= PortalShardEmitter::kMaxDuration)
                mState.portalCrossingShardAge = -1.0f;
        }
        const bool startsHighSpeedFade = justTraversed && mState.portalFilter.highSpeedCrossing &&
            mState.portalFilter.fadeElapsed == 0.0f;
        if (mState.portalFilter.fadeElapsed >= 0.0f && !startsHighSpeedFade)
            mState.portalFilter.fadeElapsed = std::min(mState.portalFilter.fadeElapsed + dt, kPortalFilterMaxFade);
    }

private:
    static glm::vec3 NormalizeOr(const glm::vec3& value, const glm::vec3& fallback) {
        const float lengthSquared = glm::dot(value, value);
        return lengthSquared < 0.0001f ? fallback : value / std::sqrt(lengthSquared);
    }

    static glm::mat4 RigidFrame(const glm::mat4& surface) {
        glm::mat4 frame(1.0f);
        frame[0] = glm::vec4(NormalizeOr(glm::vec3(surface[0]), glm::vec3(1, 0, 0)), 0);
        frame[1] = glm::vec4(NormalizeOr(glm::vec3(surface[1]), glm::vec3(0, 1, 0)), 0);
        frame[2] = glm::vec4(NormalizeOr(glm::vec3(surface[2]), glm::vec3(0, 0, 1)), 0);
        frame[3] = glm::vec4(glm::vec3(surface[3]), 1);
        return frame;
    }

    static glm::vec4 FrontClipPlane(const glm::mat4& frame) {
        const glm::vec3 normal = NormalizeOr(glm::vec3(frame[2]), glm::vec3(0, 0, 1));
        // The two halves of the rider share one physical cut. An inward
        // bias on both sides would remove a band of the body at the seam.
        return glm::vec4(normal, -glm::dot(normal, glm::vec3(frame[3])));
    }

    static PortalTransitionVisual BuildPortalTransition(const LevelState& level,
        std::uint64_t entityId, std::uint32_t bodyId) {
        PortalTransitionVisual result;
        if (!level.portalTransitionVisualActive) return result;

        result.active = true;
        result.entityId = entityId;
        result.bodyId = bodyId;
        const glm::mat4 entry = RigidFrame(level.portalTransitionEntrySurface);
        const glm::mat4 exit = RigidFrame(level.portalTransitionExitSurface);
        const glm::mat4 halfTurn = glm::rotate(glm::mat4(1.0f), glm::pi<float>(), glm::vec3(0, 1, 0));
        const glm::vec4 entryClip = FrontClipPlane(entry);
        const glm::vec4 exitClip = FrontClipPlane(exit);
        if (level.portalTransitionRealAtExit) {
            result.realClipPlane = exitClip;
            result.cloneClipPlane = entryClip;
            result.cloneMap = entry * halfTurn * glm::inverse(exit) *
                glm::translate(glm::mat4(1.0f), -level.portalTransitionExitCorrection);
        }
        else {
            result.realClipPlane = entryClip;
            result.cloneClipPlane = exitClip;
            result.cloneMap = exit * halfTurn * glm::inverse(entry);
        }
        return result;
    }

    SceneEffects mState;
    bool mPortalTraversalStarted = false;
    float mNewlyOpenedTimeRemaining = 0.0f;
};

} // namespace engine

#pragma once

#include <cstdint>
#include <limits>
#include <glm/glm.hpp>

namespace engine {

inline constexpr float kPortalOpeningDuration = 1.5f;
inline constexpr float kNewlyOpenedPortalDuration = 1.5f;
inline constexpr float kPortalFilterMaxFade = 10.0f;
inline constexpr float kPortalWaveMaxDuration = 8.0f;

struct PortalFilterTimeline {
    float opening = 0.0f;
    float fadeElapsed = -1.0f;
    bool highSpeedCrossing = false;

    float Envelope(float fadeDuration) const {
        const float startAmount = highSpeedCrossing ? 1.0f : opening;
        return startAmount * (1.0f - glm::smoothstep(0.0f, fadeDuration, fadeElapsed));
    }
};

struct PortalFilterVisual {
    float amount = 0.0f;
    float time = 0.0f;
    bool highSpeedCrossing = false;
    bool enabled = false;
};

// A camera can stay at the entrance long after the rider starts the filter fade.
// Blend the two *amounts* first so the saved mask never revives a faded grade.
class PortalGradeHandoff {
public:
    struct Blend {
        float amount;
        float historyWeight = 0.0f;
        bool captureMask = false;
    };

    Blend Update(const PortalFilterVisual& filter, uint32_t opening, bool visible, bool handedOff) {
        if (filter.highSpeedCrossing || !filter.enabled) {
            *this = {};
            return {filter.amount};
        }
        if (opening != mOpening) {
            *this = {};
            mOpening = opening;
        }
        const bool capture = handedOff && mPreviousAmount > 0.0f;
        if (capture) {
            mSourceAmount = mPreviousAmount;
            mStart = filter.time;
        }
        mPreviousAmount = visible ? filter.amount : 0.0f;
        if (mSourceAmount <= 0.0f) return {filter.amount};

        // The simulation clock stops on pause and during repeated viewport draws.
        const float elapsed = filter.time - mStart;
        constexpr float duration = 0.15f;
        if (elapsed < 0.0f || elapsed >= duration) {
            mSourceAmount = 0.0f;
            return {filter.amount};
        }
        const float t = glm::smoothstep(0.0f, duration, elapsed);
        const float source = mSourceAmount * (1.0f - t);
        const float amount = source + filter.amount * t;
        return {amount, amount > 0.0f ? source / amount : 0.0f, capture};
    }

private:
    uint32_t mOpening = 0;
    float mPreviousAmount = 0.0f;
    float mSourceAmount = 0.0f;
    float mStart = 0.0f;
};

struct PortalWaveTimeline {
    glm::vec3 origin{0.0f};
    float age = -1.0f;
};

struct PortalWaveVisual {
    glm::vec3 origin{0.0f};
    float radius = 0.0f;
    float width = 0.0f;
    float strength = 0.0f;
    float textureScale = 0.0f;
    float maxRadius = 0.0f;
    float groundLift = 0.0f;
    float groundThickness = 0.0f;
};

// Rendering consumes geometric instructions, without knowing which gameplay
// object crossed a portal or which rules produced a post-process effect.
struct PortalTransitionVisual {
    bool active = false;
    std::uint32_t bodyId = std::numeric_limits<std::uint32_t>::max();
    std::uint64_t entityId = 0;
    glm::vec4 realClipPlane = glm::vec4(0.0f);
    glm::vec4 cloneClipPlane = glm::vec4(0.0f);
    glm::mat4 cloneMap = glm::mat4(1.0f);
};

struct SceneEffects {
    float speedFactor = 0.0f;
    bool subjectAlive = true;
    float deathFactor = 0.0f;
    float portalEffectTime = 0.0f;
    PortalTransitionVisual portalTransition;
    float portalOpeningAge = -1.0f;
    uint32_t portalOpeningSequence = 0;
    float portalCrossingShardAge = -1.0f;
    uint32_t portalShardCrossingSequence = 0;
    PortalFilterTimeline portalFilter;
    PortalWaveTimeline portalWave;
    std::uint64_t subjectEntityId = 0;
};

} // namespace engine

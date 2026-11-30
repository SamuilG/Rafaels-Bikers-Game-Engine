#pragma once

#include "../Renderer/RenderUtilities/SceneEffects.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>
#include <vector>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace engine {

struct PortalShardMaterial {
    float opacity = 1.0f;
    float ior = 1.46f;
    float refraction = 0.075f;
    float dispersion = 0.08f;
};

struct PortalFilterSettings {
    bool enabled = true;
    float strength = 0.82f;
    float fadeOut = 1.2f;

    bool IsValid() const {
        return strength >= 0.0f && strength <= 1.0f && fadeOut >= 0.1f && fadeOut <= kPortalFilterMaxFade;
    }

    float Amount(const PortalFilterTimeline& timeline) const {
        return enabled ? strength * timeline.Envelope(fadeOut) : 0.0f;
    }
};

struct PortalWaveSettings {
    bool enabled = true;
    float duration = 2.35f;
    float radius = 38.0f;
    float width = 1.8f;
    float strength = 0.9f;
    float textureScale = 0.20f;
    float groundLift = 1.05f;
    float groundThickness = 0.16f;

    bool IsValid() const {
        return duration >= 0.10f && duration <= kPortalWaveMaxDuration &&
            radius >= 1.0f && radius <= 150.0f && width >= 0.1f && width <= 12.0f &&
            strength >= 0.0f && strength <= 1.0f && textureScale >= 0.02f && textureScale <= 2.0f &&
            groundLift >= 0.0f && groundLift <= 2.0f && groundThickness >= 0.0f && groundThickness <= 0.6f;
    }

    PortalWaveVisual Visual(const PortalWaveTimeline& timeline) const {
        if (!enabled || timeline.age < 0.0f || timeline.age >= duration || strength <= 0.0f) return {};
        const float t = timeline.age / duration;
        const float expansion = 1.0f - std::pow(1.0f - t, 1.80f);
        const float outwardLift = groundLift * (1.0f - glm::smoothstep(0.08f, 1.0f, expansion));
        return {timeline.origin, glm::mix(0.4f, radius, expansion), width,
            strength * (1.0f - glm::smoothstep(0.57f, 1.0f, t)), textureScale, radius, outwardLift, groundThickness};
    }
};

struct PortalShardEmitter {
    static constexpr int kMaxCount = 256;
    static constexpr float kMaxDuration = 30.0f;
    static constexpr float kMaxDistance = 100.0f;
    static constexpr float kMaxSize = 10.0f;
    static constexpr float kMaxSpeed = 20.0f;

    bool followRider = true;
    int count = 12;
    float worldLockedFraction = 1.0f / 3.0f;
    float duration = 8.8f;
    float emissionDuration = 1.5f;
    float fadeIn = 0.22f;
    float fadeOut = 1.2f;
    glm::vec2 spawnRadius{2.02f, 3.0f};
    glm::vec2 travelDistance{2.55f, 5.2f};
    glm::vec2 spawnHeight{0.55f, 4.2f};
    glm::vec2 riseDistance{0.45f, 1.6f};
    glm::vec2 size{3.59f, 7.77f};
    float expansionSpeed = 1.6f;
    float orbitSpeed = 0.14f;
    glm::vec2 spinSpeed{0.38f, 1.0f};
    PortalShardMaterial material;
    PortalFilterSettings screenFilter;
    PortalWaveSettings crossingWave;

    int WorldLockedShardCount() const {
        return int(std::lround(count * worldLockedFraction));
    }

    bool IsValid() const {
        const auto in = [](float value, float min, float max) {
            return value >= min && value <= max;
        };
        const auto range = [&](const glm::vec2& values, float min, float max) {
            return in(values.x, min, values.y) && in(values.y, min, max);
        };
        return count >= 1 && count <= kMaxCount && in(worldLockedFraction, 0, 1) && in(duration, 0.1f, kMaxDuration) &&
            in(emissionDuration, 0, kMaxDuration) && in(fadeIn, 0, kMaxDuration) && in(fadeOut, 0, kMaxDuration) &&
            range(spawnRadius, 0, kMaxDistance) && range(travelDistance, 0, kMaxDistance) &&
            range(spawnHeight, -kMaxDistance, kMaxDistance) && range(riseDistance, -kMaxDistance, kMaxDistance) &&
            range(size, 0.01f, kMaxSize) && in(expansionSpeed, 0, kMaxSpeed) &&
            in(orbitSpeed, -kMaxSpeed, kMaxSpeed) && range(spinSpeed, -kMaxSpeed, kMaxSpeed) &&
            in(material.opacity, 0, 1) && in(material.ior, 1, 3) && in(material.refraction, 0, 0.5f) &&
            in(material.dispersion, 0, 1) && screenFilter.IsValid() && crossingWave.IsValid();
    }
};

struct PortalShardClearance {
    glm::vec3 direction{0.0f};
    float sine = 0.0f;
    float cosine = 1.0f;
    float weight = 0.0f;
};

struct PortalShardVisual {
    glm::mat4 transform;
    PortalShardMaterial material;
    PortalShardClearance riderClearance;
};

struct PortalShardSpawnView {
    glm::mat4 clipFromWorld;
    glm::mat4 worldFromClip;
    glm::vec3 position;
    glm::vec3 forward;
    float nearPlane;
    float farPlane;
};

struct PortalShardAnchor {
    glm::mat4 frame;
    float sizeScale;
    float emitterBound;
};

struct PortalShardBurst {
    uint32_t seed = 0;
    std::vector<std::optional<PortalShardAnchor>> anchors;
};

struct PortalShardFraming {
    float rangeScale = 1.0f;
    float sizeScale = 1.0f;
    PortalShardClearance riderClearance;

    PortalShardFraming(const glm::vec3& riderPosition, std::optional<glm::vec3> cameraPosition) {
        if (!cameraPosition) return;
        mCameraPosition = *cameraPosition;
        const glm::vec3 toRider = riderPosition + glm::vec3(0.0f, 1.1f, 0.0f) - mCameraPosition;
        const float distance = glm::length(toRider);
        if (!std::isfinite(distance)) return;

        // Authored dimensions are measured at 5 m. Spread grows faster than shard size.
        rangeScale = std::sqrt((std::min(distance, 100.0f) + 2.0f) / 7.0f);
        sizeScale = std::sqrt(rangeScale);

        // Ease in the clearance when pulling back so a close chase camera can still see the burst.
        riderClearance.weight = glm::smoothstep(4.0f, 8.0f, distance);
        if (riderClearance.weight <= 0.0f) return;
        riderClearance.direction = toRider / distance;
        constexpr float riderRadius = 2.5f;
        riderClearance.sine = riderRadius / distance;
        riderClearance.cosine = std::sqrt(1.0f - riderClearance.sine * riderClearance.sine);
    }

    bool FullyHidden(const glm::vec3& shardPosition, float shardRadius) const {
        if (riderClearance.weight < 1.0f) return false;
        // Cull only when the whole shard fits within the rider's protected rays.
        // The fragment shader fades individual pixels for shards crossing the edge.
        const glm::vec3 fromEye = shardPosition - mCameraPosition;
        const float depth = glm::dot(fromEye, riderClearance.direction);
        const float offset = glm::length(fromEye - riderClearance.direction * depth);
        const float edgeDistance = offset * riderClearance.cosine - depth * riderClearance.sine;
        return edgeDistance <= -shardRadius;
    }

private:
    glm::vec3 mCameraPosition{0.0f};
};

namespace portal_shards {
inline uint32_t Hash(uint32_t value) {
    value = (value ^ (value >> 16)) * 0x7feb352du;
    value = (value ^ (value >> 15)) * 0x846ca68bu;
    return value ^ (value >> 16);
}

inline glm::vec3 AnchorInView(const PortalShardSpawnView& view, const glm::vec3& spawnPosition,
    const glm::vec3& emitterPosition, float radius, float depthRadius, const PortalShardFraming& framing, uint32_t seed) {
    const glm::vec4 clip = view.clipFromWorld * glm::vec4(spawnPosition, 1.0f);
    const float depthPadding = std::min(depthRadius * 1.2f, (view.farPlane - view.nearPlane) * 0.15f);
    const float minDepth = view.nearPlane + depthPadding;
    const float maxDepth = view.farPlane - depthPadding;
    if (clip.w > minDepth && clip.w < maxDepth && clip.z > 0.0f && clip.z < clip.w) {
        const glm::vec2 ndc = glm::vec2(clip) / clip.w;
        if (std::abs(ndc.x) < 0.78f && std::abs(ndc.y) < 0.65f &&
            (std::abs(ndc.x) > 0.36f || std::abs(ndc.y) > 0.36f) &&
            !framing.FullyHidden(spawnPosition, radius))
            return spawnPosition;
    }

    const auto random = [&](uint32_t salt) {
        return float(Hash(seed ^ salt) >> 8) / 16777216.0f;
    };
    // Keep fallback spawns away from the near plane and the center of the view.
    const float emitterDepth = glm::dot(emitterPosition - view.position, view.forward);
    const float referenceDepth = std::max({clip.w, emitterDepth, view.nearPlane + 2.0f});
    const float depth = std::clamp(referenceDepth * glm::mix(0.88f, 1.20f, random(0xc2b2ae35u))
        + depthPadding * 0.35f, minDepth, maxDepth);
    const float x = glm::mix(0.50f, 0.74f, random(0x9e3779b9u)) * (random(0x85ebca6bu) < 0.5f ? -1.0f : 1.0f);
    const float y = glm::mix(-0.58f, 0.38f, random(0x165667b1u));
    const glm::vec4 depthClip = view.clipFromWorld * glm::vec4(view.position + view.forward * depth, 1.0f);
    const glm::vec4 world = view.worldFromClip * glm::vec4(x, y, depthClip.z / depthClip.w, 1.0f);
    return glm::vec3(world) / world.w;
}
} // namespace portal_shards

inline void AppendPortalShardVisuals(const PortalShardEmitter& emitter, float elapsed,
    const glm::mat4& emitterToWorld, std::vector<PortalShardVisual>& shards,
    std::optional<glm::vec3> cameraPosition = std::nullopt,
    PortalShardBurst* burst = nullptr, const PortalShardSpawnView* spawnView = nullptr, float crossingElapsed = -1.0f) {
    const auto fadeOutAt = [&](float phaseElapsed) {
        if (phaseElapsed < 0.0f || phaseElapsed >= emitter.duration) return 0.0f;
        return emitter.fadeOut > 0.0f
            ? 1.0f - glm::smoothstep(std::max(0.0f, emitter.duration - emitter.fadeOut), emitter.duration, phaseElapsed)
            : 1.0f;
    };
    const float openingFade = fadeOutAt(elapsed);
    const float crossingFade = fadeOutAt(crossingElapsed);
    if ((openingFade <= 0.0f && crossingFade <= 0.0f) || emitter.material.opacity <= 0.0f) return;
    const PortalShardFraming framing(glm::vec3(emitterToWorld[3]), emitter.followRider ? cameraPosition : std::nullopt);
    // The mesh fits inside a unit sphere. This upper bound also handles scaled or sheared parents.
    const glm::vec3 x(emitterToWorld[0]), y(emitterToWorld[1]), z(emitterToWorld[2]);
    const float emitterBound = std::sqrt(glm::dot(x, x) + glm::dot(y, y) + glm::dot(z, z));
    const auto step = [&](int preferred) {
        while (std::gcd(preferred, emitter.count) != 1) ++preferred;
        return preferred;
    };
    const int delayStep = step(7);
    const int variationStep = step(11);
    const int heightStep = step(5);
    const int lockedCount = burst && spawnView ? emitter.WorldLockedShardCount() : 0;
    const uint32_t seed = lockedCount ? portal_shards::Hash(burst->seed) : 0u;
    const int lockStep = lockedCount ? step(int(seed % emitter.count) + 1) : 1;
    const int lockOffset = int((seed >> 8) % emitter.count);
    if (lockedCount && crossingFade > 0.0f) burst->anchors.resize(emitter.count);
    const float lastIndex = float(std::max(emitter.count - 1, 1));
    const float lockedLastIndex = float(std::max(lockedCount - 1, 1));
    // Keep time for the last fixed shard to appear when emission is set longer than the effect.
    const float lockedSpan = std::min(emitter.emissionDuration, emitter.duration * 0.9f);
    const auto sample = [](const glm::vec2& range, float factor) {
        return glm::mix(range.x, range.y, factor);
    };
    shards.reserve(shards.size() + emitter.count);
    for (int i = 0; i < emitter.count; ++i) {
        const int lockRank = (i * lockStep + lockOffset) % emitter.count;
        const bool worldLocked = lockRank < lockedCount;
        const float fadeOut = worldLocked ? crossingFade : openingFade;
        if (fadeOut <= 0.0f) continue;
        const float age = worldLocked ? crossingElapsed - lockedSpan * float(lockRank) / lockedLastIndex
            : elapsed - emitter.emissionDuration * float((i * delayStep) % emitter.count) / lastIndex;
        if (age <= 0.0f) continue;

        const float variation = float((i * variationStep) % emitter.count) / lastIndex;
        const float angle = float(i) * glm::two_pi<float>() / float(emitter.count) +
            (worldLocked ? 0.0f : emitter.orbitSpeed * age);
        const glm::vec3 radial(std::cos(angle), 0.0f, std::sin(angle));
        const float expansion = worldLocked ? 0.0f : 1.0f - std::exp(-emitter.expansionSpeed * age);
        const float radius = sample(emitter.spawnRadius, variation) + expansion * sample(emitter.travelDistance, variation);
        const float height = sample(emitter.spawnHeight, float((i * heightStep) % emitter.count) / lastIndex)
            + expansion * sample(emitter.riseDistance, variation);
        const float fadeIn = emitter.fadeIn > 0.0f ? glm::smoothstep(0.0f, emitter.fadeIn, age) : 1.0f;
        const float fade = fadeIn * fadeOut;
        const float authoredSize = sample(emitter.size, variation);
        const glm::vec3 offset = radial * radius + glm::vec3(0.0f, height, 0.0f);
        auto transform = glm::translate(emitterToWorld, offset * framing.rangeScale);
        float sizeScale = framing.sizeScale;
        float bound = emitterBound;
        if (worldLocked) {
            auto& anchor = burst->anchors[i];
            if (!anchor) {
                const auto emitterPosition = glm::vec3(emitterToWorld[3]);
                const PortalShardFraming birthFraming(emitterPosition, emitter.followRider
                    ? std::optional<glm::vec3>(spawnView->position) : std::nullopt);
                transform = glm::translate(emitterToWorld, offset * birthFraming.rangeScale);
                const glm::vec3 alongView(glm::dot(spawnView->forward, x),
                    glm::dot(spawnView->forward, y), glm::dot(spawnView->forward, z));
                const float meshScale = authoredSize * birthFraming.sizeScale;
                const glm::vec3 position = portal_shards::AnchorInView(*spawnView, glm::vec3(transform[3]),
                    emitterPosition, meshScale * emitterBound, meshScale * glm::length(alongView),
                    birthFraming, seed + uint32_t(i));
                transform[3] = glm::vec4(position, 1.0f);
                anchor = PortalShardAnchor{transform, birthFraming.sizeScale, emitterBound};
            }
            transform = anchor->frame;
            sizeScale = anchor->sizeScale;
            bound = anchor->emitterBound;
        }
        const float size = authoredSize * glm::mix(0.5f, 1.0f, fade) * sizeScale;
        if (framing.FullyHidden(glm::vec3(transform[3]), size * bound)) continue;
        auto material = emitter.material;
        material.opacity *= fade;
        if (material.opacity <= 0.0f) continue;
        transform = glm::rotate(transform, 1.8f * angle + age * sample(emitter.spinSpeed, variation),
            radial + glm::vec3(0.0f, 0.7f, 0.0f));
        shards.push_back({glm::scale(transform, glm::vec3(size)), material, framing.riderClearance});
    }
}

} // namespace engine

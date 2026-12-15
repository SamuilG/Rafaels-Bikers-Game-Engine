#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include <glm/glm.hpp>

namespace engine {

inline uint32_t ChoosePortalShadowResolution(float coverage, uint32_t previous, bool forceFull = false) {
    if (forceFull || !std::isfinite(coverage) || coverage < 0.0f) return 4096;

    // Coverage is the larger of the two visible aperture spans in viewport UVs.
    // Hysteresis prevents the shadow raster size from changing at each small camera move.
    if (coverage >= (previous == 4096 ? 0.36f : 0.44f)) return 4096;
    if (coverage >= (previous >= 2048 ? 0.14f : 0.20f)) return 2048;
    return 1024;
}

struct PortalShadowKey {
    glm::mat4 camera{1.0f};
    glm::mat4 lightVP{1.0f};
    uint32_t resolution = 0;
    glm::vec2 bias{0.0f};
    uint64_t casterFingerprint = 0;
    uint64_t resourceRevision = 0;
    uint64_t skinFingerprint = 0;
    uint64_t lightEntityId = 0;

    bool operator==(const PortalShadowKey&) const = default;
};

enum class PortalFarShadowAction { Render, Store, Restore };

class PortalFarShadowHistory {
public:
    // A moving view cannot hit a different camera's depth. Avoid enumerating
    // and hashing every caster in the full light frustum until the eye stops.
    bool TrackCamera(const glm::mat4& camera) {
        const bool stationary = mLastCamera && *mLastCamera == camera;
        mLastCamera = camera;
        if (stationary || (mStored && mStored->camera == camera)) return true;
        mPrevious.reset();
        return false;
    }

    PortalFarShadowAction Update(const PortalShadowKey& key) {
        const bool stable = mPrevious && *mPrevious == key;
        mPrevious = key;
        if (mStored && *mStored == key) return PortalFarShadowAction::Restore;
        // Wait for a repeated view and caster set to avoid writing the cache
        // on every frame during camera movement or animation.
        if (!stable) return PortalFarShadowAction::Render;
        mStored = key;
        return PortalFarShadowAction::Store;
    }

    void Reset() {
        mLastCamera.reset();
        mPrevious.reset();
        mStored.reset();
    }

private:
    std::optional<glm::mat4> mLastCamera;
    std::optional<PortalShadowKey> mPrevious;
    std::optional<PortalShadowKey> mStored;
};

} // namespace engine

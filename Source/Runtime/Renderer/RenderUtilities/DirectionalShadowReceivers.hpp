#pragma once

#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <array>
#include <limits>
#include <span>

namespace engine {

// One main-view cascade. Rasterize conservative receiver boxes in the
// orthographic light projection, including objects not drawn by the CPU.
// A caster may be off camera. Reject it only if no tile it can reach has a
// receiver at least as far from the light as its nearest possible depth.
class DirectionalShadowReceivers {
    static constexpr int Side = 64;
    struct Tiles {
        int x0, y0, x1, y1;
        float nearZ, farZ;
    };
    Frustum mSlice;
    glm::mat4 mLight;
    glm::mat3 mAbsolute;
    glm::vec3 mGuard;
    RenderBounds mFog;
    std::array<float, Side * Side> mFarthest;
    bool mActive = false;

    static bool Affine(const glm::mat4& m) {
        return m[0][3] == 0 && m[1][3] == 0 && m[2][3] == 0 && m[3][3] == 1;
    }
    static bool Finite(const glm::vec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }
    static bool Known(const RenderBounds& b) {
        return glm::all(glm::greaterThanEqual(b.halfExtent, glm::vec3(0))) &&
            Finite(b.center) && Finite(b.halfExtent);
    }
    bool Project(const RenderBounds& box, const glm::vec3& margin, Tiles& tiles) const {
        if (!Known(box)) return false;
        const auto center = glm::vec3(mLight * glm::vec4(box.center, 1));
        const auto half = mAbsolute * box.halfExtent + margin;
        const auto lo = center - half, hi = center + half;
        if (!Finite(lo) || !Finite(hi)) return false;
        // Clamp even an outside box to the border. No UV wrapping is used.
        const auto tile = [](float v) {
            return int(std::clamp((v + 1.f) * (Side * 0.5f), 0.f, float(Side - 1)));
        };
        tiles = {tile(lo.x), tile(lo.y), tile(hi.x), tile(hi.y), lo.z, hi.z};
        return true;
    }
    void Mark(const Tiles& t) {
        for (int y = t.y0; y <= t.y1; ++y) {
            auto* row = mFarthest.data() + y * Side;
            for (int x = t.x0; x <= t.x1; ++x)
                row[x] = std::max(row[x], t.farZ);
        }
    }

    // A merged street or terrain mesh may extend across multiple cascades.
    // Clip its bounds against each camera half-space before marking tiles.
    // For each axis allow the other two to be at their most favourable end.
    RenderBounds ClipLargeReceiver(const RenderBounds& b) const {
        auto lo = b.center - b.halfExtent, hi = b.center + b.halfExtent;
        for (int i = 0; i < mSlice.planeCount; ++i) {
            const auto& p = mSlice.planes[i];
            const auto n = p.normal;
            const auto corner = glm::mix(lo, hi, glm::greaterThan(n, glm::vec3(0)));
            const auto slack = glm::dot(n, corner) + p.distance + 0.05f;
            if (!(slack >= 0.f)) return b;
            for (int a = 0; a < 3; ++a) {
                if (n[a] > 1e-5f) lo[a] = std::max(lo[a], hi[a] - slack / n[a]);
                if (n[a] < -1e-5f) hi[a] = std::min(hi[a], lo[a] - slack / n[a]);
            }
        }
        return {(lo + hi) * 0.5f, (hi - lo) * 0.5f};
    }

public:
    DirectionalShadowReceivers(const glm::mat4& lightVP, const glm::mat4& camera,
        const glm::mat4& projection, float previousSplit, float split, float blend,
        float filterRadius, uint32_t resolution, glm::uvec2 viewport, float volumetricMaxDistance = 0.f) {
        // When the entire slice can contain fog samples, the swept camera
        // volume is already the appropriate conservative test.
        if (!(volumetricMaxDistance >= 0.f && volumetricMaxDistance < split &&
            previousSplit >= 0.f && previousSplit < split && blend >= 0.f && blend <= 1.f &&
            filterRadius >= 0.f) || !resolution || !viewport.x || !viewport.y ||
            !Affine(lightVP) || !Affine(camera) || projection[2][3] != -1.f || projection[3][3] != 0.f ||
            projection[0][3] != 0.f || projection[1][3] != 0.f) return;
        for (const auto* m : {&lightVP, &camera, &projection}) {
            const auto determinant = glm::determinant(*m);
            if (!(std::abs(determinant) > 0.f) || !std::isfinite(determinant)) return;
        }

        // The main Deferred pass reconstructs position from finite precision
        // depth. Allow for the growth of this error with distance / near.
        const float nearPlane = projection[3][2] / projection[2][2];
        if (!(nearPlane > 0.f)) return;
        const float guard = 0.05f + 8.f * std::numeric_limits<float>::epsilon() *
            split * split / nearPlane;
        const auto margin = 4.f / glm::vec2(viewport);
        mSlice = BuildFrustum(projection * camera, margin);
        const auto depth = -glm::transpose(camera)[2];
        mSlice.planes[4] = NormalizeFrustumPlane(depth - glm::vec4(0, 0, 0, previousSplit * (1.f - blend)));
        mSlice.planes[5] = NormalizeFrustumPlane(glm::vec4(0, 0, 0, split) - depth);
        for (int i = 0; i < mSlice.planeCount; ++i) mSlice.planes[i].distance += guard;

        mLight = lightVP;
        mAbsolute = glm::mat3(glm::abs(glm::vec3(lightVP[0])), glm::abs(glm::vec3(lightVP[1])),
            glm::abs(glm::vec3(lightVP[2])));
        // Include the rotated PCF footprint, bilinear tap and rounding guard.
        const float pcf = 2.f * (2.f + 1.5f * filterRadius) / float(resolution);
        mGuard = mAbsolute * glm::vec3(guard) + glm::vec3(pcf, pcf, 1.e-6f);
        if (!Finite(mGuard)) return;
        mFarthest.fill(-std::numeric_limits<float>::infinity());
        mActive = true;
        // Empty air receives shadows too. The main volume march starts at
        // the camera and stops at maxDistance even when there is no surface.
        if (volumetricMaxDistance > 0.f && volumetricMaxDistance >= previousSplit) {
            mFog = {glm::vec3(glm::inverse(camera)[3]), glm::vec3(volumetricMaxDistance)};
            AddVisible(mFog);
        }
    }

    // A cached map contains only static surfaces and the fog interval.
    // Posed and moving surfaces are merged afresh for every frame.
    bool SameGrid(const DirectionalShadowReceivers& rhs) const {
        return mActive && rhs.mActive && mSlice == rhs.mSlice && mLight == rhs.mLight &&
            mGuard == rhs.mGuard && mFog.center == rhs.mFog.center && mFog.halfExtent == rhs.mFog.halfExtent;
    }
    void ClearSurfaces() {
        mFarthest.fill(-std::numeric_limits<float>::infinity());
        if (mFog.Valid()) AddVisible(mFog);
    }
    void Merge(const DirectionalShadowReceivers& other) {
        mActive &= other.mActive;
        if (mActive) for (size_t i = 0; i < mFarthest.size(); ++i)
            mFarthest[i] = std::max(mFarthest[i], other.mFarthest[i]);
    }
    bool SameCoverage(const DirectionalShadowReceivers& other) const {
        return mActive && other.mActive && mFarthest == other.mFarthest;
    }

    bool Active() const { return mActive; }
    const Frustum& FrustumBounds() const { return mSlice; }

    // The spatial index has already tested the camera slice in this path.
    void AddVisible(const RenderBounds& receiver) {
        if (!mActive) return;
        Tiles tiles;
        if (!Project(receiver, mGuard, tiles)) { mActive = false; return; }
        if (tiles.x1 - tiles.x0 > 4 || tiles.y1 - tiles.y0 > 4) {
            if (!Project(ClipLargeReceiver(receiver), mGuard, tiles)) { mActive = false; return; }
        }
        Mark(tiles);
    }
    void Add(const RenderBounds& receiver) {
        if (mActive && (!Known(receiver) || IntersectsBounds(mSlice, receiver))) AddVisible(receiver);
    }

    // Positive skin weights place each vertex inside the union's enclosing
    // box. A bind-pose box alone is unsafe when a limb moves across tiles.
    void AddSkinned(const RenderBatch& batch, const EngineMesh& mesh, std::span<const glm::mat4> bones) {
        if (!mActive) return;
        if (batch.boneBaseIndex >= bones.size()) { mActive = false; return; }
        glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
        for (const auto& bone : bones.subspan(batch.boneBaseIndex)) {
            const auto b = MakeRenderBounds(mesh.localAabbMin, mesh.localAabbMax, batch.transform * bone);
            if (!Known(b)) { mActive = false; return; }
            lo = glm::min(lo, b.center - b.halfExtent);
            hi = glm::max(hi, b.center + b.halfExtent);
        }
        Add({(lo + hi) * 0.5f, (hi - lo) * 0.5f});
    }
    bool Intersects(const RenderBounds& caster) const {
        Tiles tiles;
        if (!mActive || !Project(caster, glm::vec3(0), tiles)) return true;
        for (int y = tiles.y0; y <= tiles.y1; ++y) {
            const auto* row = mFarthest.data() + y * Side;
            for (int x = tiles.x0; x <= tiles.x1; ++x)
                if (row[x] >= tiles.nearZ) return true;
        }
        return false;
    }
};

} // namespace engine

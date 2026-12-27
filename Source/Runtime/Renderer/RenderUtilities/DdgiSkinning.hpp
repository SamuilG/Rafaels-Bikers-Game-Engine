#pragma once

#include "RayQueryScene.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include "../../UserState/DdgiSettings.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace engine::ddgi {

// Build the influence boxes once per mesh upload and palette size. For
// nonnegative weights a vertex is a convex combination of the joint images
// of (position,1) * sum(weights). Keeping W in the box also covers quantized
// weights that don't sum to exactly one. See ray_skin.comp for joint clamping.
class PoseBounds {
    struct Influence {
        glm::vec4 lo{std::numeric_limits<float>::max()};
        glm::vec4 hi{-std::numeric_limits<float>::max()};
    };
    std::uint64_t generation{};
    std::vector<Influence> joints;
    bool valid{};

    bool Build(const EngineMesh& mesh, std::uint32_t count) {
        const auto n = mesh.positions.size();
        if (!n || !count || mesh.jointWeights.size() < n || mesh.jointIndices.size() < n) return false;
        joints.assign(count, {});
        for (std::size_t i = 0; i < n; ++i) {
            const auto w = mesh.jointWeights[i];
            const float sum = w.x + w.y + w.z + w.w;
            if (!std::isfinite(sum) || glm::any(glm::lessThan(w, glm::vec4(0)))) return false;
            const auto p = glm::vec4(mesh.positions[i], 1.f) * sum;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
            for (int k = 0; k < 4; ++k) {
                if (!w[k] && (sum || k)) continue; // Zero-weight vertices map to the root.
                auto& box = joints[std::min(mesh.jointIndices[i][k], count - 1u)];
                box.lo = glm::min(box.lo, p);
                box.hi = glm::max(box.hi, p);
            }
        }
        return true;
    }

public:
    RenderBounds Evaluate(const EngineMesh& mesh, std::uint64_t upload, const glm::mat4& world,
                          std::span<const glm::mat4> bones) {
        if (generation != upload || joints.size() != bones.size()) {
            generation = upload;
            valid = Build(mesh, static_cast<std::uint32_t>(bones.size()));
        }
        if (!valid) return {};
        glm::vec3 low(std::numeric_limits<float>::max()), high(-low);
        const glm::mat3 root(world);
        for (std::size_t i = 0; i < joints.size(); ++i) {
            const auto& b = joints[i];
            if (b.lo.x > b.hi.x) continue;
            // The GPU stores pose.xyz before applying the TLAS transform.
            const auto m = root * glm::mat4x3(bones[i]);
            const glm::mat4x3 absolute(glm::abs(m[0]), glm::abs(m[1]), glm::abs(m[2]), glm::abs(m[3]));
            const auto center = m * ((b.lo + b.hi) * .5f);
            const auto half = absolute * ((b.hi - b.lo) * .5f);
            for (int j = 0; j < 3; ++j)
                if (!std::isfinite(center[j]) || !std::isfinite(half[j])) return {};
            low = glm::min(low, center - half);
            high = glm::max(high, center + half);
        }
        return {glm::vec3(world[3]) + .5f * (low + high), .5f * (high - low)};
    }
};

// Owned by the probe volume, not the ray scene. Turning off just this
// consumer must retire its old lighting footprint even if another consumer
// keeps the exact same skeletons resident.
class SkinHistory {
    struct Part {
        PoseBounds bounds;
        RenderBounds previous;
        bool active{};
    };
    std::vector<Part> parts;
    bool primary{};

public:
    template<class Mark>
    void Track(const RayQueryScene::Inputs& surfaces, std::span<const RayQueryGeometry> geometry,
               const EngineModel& model, bool bounce, bool restart, bool opacityChanged, Mark mark, DdgiStatus& status) {
        const auto count = surfaces.skinnedCount;
        const auto first = surfaces.batches.size() - count;
        if (parts.size() < count) parts.resize(count);
        const bool wasPrimary = primary;
        const bool reset = restart || opacityChanged || primary != bounce || surfaces.layoutChanged;
        primary = bounce;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const auto bit = std::uint64_t{1} << i;
            const bool active = i < count && (bounce || (surfaces.skinCasters & bit));
            status.skinnedDraws += active;
            auto& part = parts[i];
            if (!active && !part.active) continue;
            if (!reset && active == part.active && !(surfaces.changedPoses & bit)) continue;
            status.skinnedChanged = true;
            const auto old = part.previous;
            if (part.active && !restart) mark(old, wasPrimary);
            if (active) {
                const auto& draw = *surfaces.batches[first + i];
                part.previous = part.bounds.Evaluate(model.meshes[draw.meshIndex], geometry[draw.meshIndex].generation,
                    draw.transform, surfaces.bones.subspan(draw.boneBaseIndex, draw.boneCount));
                if (!part.active || restart || primary != wasPrimary || old.center != part.previous.center || old.halfExtent != part.previous.halfExtent)
                    mark(part.previous, primary);
            }
            part.active = active;
        }
        parts.resize(count);
    }

    float Reach(glm::vec3 center) const {
        float distance = 0.f;
        for (const auto& part : parts)
            if (part.active && part.previous.Valid())
                distance = std::max(distance, glm::distance(center, part.previous.center) + glm::length(part.previous.halfExtent));
        return distance;
    }
};

} // namespace engine::ddgi

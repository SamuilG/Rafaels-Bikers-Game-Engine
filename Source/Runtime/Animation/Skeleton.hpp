#pragma once

#include "Animator.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>

struct EngineModel;

namespace engine {

// All indices are local to this GLB. Every mesh and every character using
// the same ModelAsset can share this immutable hierarchy and its clips.
struct SkeletonAsset {
    explicit SkeletonAsset(const EngineModel& model);
    std::vector<EngineNode> nodes;
    std::vector<EngineAnimation> clips;
    std::vector<EngineSkin> skins;
    std::vector<LocalPose> rest;
    std::vector<int> parentFirst;
    std::unordered_map<std::string, int> nodeByName;

    int FindNode(const std::string& name) const {
        const auto it = nodeByName.find(name);
        return it == nodeByName.end() ? -1 : it->second;
    }
    bool Valid(int node) const { return node >= 0 && size_t(node) < nodes.size(); }
};

// Positions (including pole) are expressed in model space unless worldSpace is set.
struct TwoBoneIK {
    int root = -1, mid = -1, end = -1;
    glm::vec3 target{0}, pole{0, 1, 0};
    float weight = 1.0f;
    bool stretch = false, worldSpace = false, enabled = true;
};

struct BoneConstraint {
    int node = -1;
    glm::vec3 minDegrees{-180}, maxDegrees{180}; // relative to the rest rotation
    bool enabled = true;
};

// One mutable player per import, one matrix palette per skin, regardless
// of how many mesh primitives reference it. No ECS handles cross worlds.
struct SkeletonInstance {
    explicit SkeletonInstance(std::shared_ptr<const SkeletonAsset> resource);
    std::shared_ptr<const SkeletonAsset> asset;
    Animator animator;
    // Orientation already applied to the entity by this controller. Used to
    // express the next model-space increment in the entity's current axes.
    glm::quat motionBasis{1, 0, 0, 0};
    std::vector<TwoBoneIK> chains;
    std::vector<BoneConstraint> constraints;
    std::vector<LocalPose> pose;
    std::vector<glm::mat4> globals;
    std::vector<std::vector<glm::mat4>> palettes;

    // Editor-only playback never changes the authored graph/starting state.
    std::optional<Animator> preview;
    bool previewPlaying = false;
    bool showSkeleton = false;

    // Per-instance pose edits run after blending and IK, before joint limits
    // and skinning. The callback receives current globals and edits local pose.
    std::function<void(SkeletonInstance&, const glm::mat4&)> poseModifier;
};

// Placed on a single representative mesh for gameplay queries and events.
// SkinComponent also references the instance so any mesh can be inspected.
struct AnimatorComponent {
    std::shared_ptr<SkeletonInstance> instance;
    Animator& Controller() const { return instance->animator; }
};

} // namespace engine

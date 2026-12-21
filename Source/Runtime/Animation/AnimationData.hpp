#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <optional>
#include <string>
#include <vector>

namespace engine {
struct LocalPose {
    glm::vec3 translation{0};
    glm::quat rotation{1, 0, 0, 0};
    glm::vec3 scale{1};
};

} // namespace engine

// One node in the glTF node hierarchy (needed for joint matrix computation)
struct EngineNode {
    int parentIndex = -1;            // -1 for root nodes
    glm::mat4 localTransform = glm::mat4(1.0f); // default local transform from GLTF
    std::string name;
    // Keep authored TRS, including reflected/zero scales. Decomposition
    // cannot reconstruct which axis was negative on a rotation-only track.
    std::optional<engine::LocalPose> authoredPose;
};

// Skin: maps joint nodes to their inverse bind matrices
struct EngineSkin {
    std::vector<int>       joints;              // gltf node indices for each joint
    std::vector<glm::mat4> inverseBindMatrices; // one per joint
    int skeletonRoot = -1;                      // root node index (-1 = not specified)
};

// CUBICSPLINE stores three entries per time (in-tangent, value, out-tangent).
struct EngineAnimSampler {
    std::vector<float>      times;   // keyframe timestamps in seconds
    std::vector<glm::vec4>  values;  // T/S: (x,y,z,0), R: (x,y,z,w) quaternion
    int interp = 0;                  // 0=LINEAR, 1=STEP, 2=CUBICSPLINE
};

// One channel: drives a specific TRS property of one node
struct EngineAnimChannel {
    int samplerIndex = -1;
    int nodeIndex    = -1;
    int path         = -1; // 0=translation, 1=rotation, 2=scale
};

// One animation clip
struct EngineAnimation {
    std::string name;
    std::vector<EngineAnimSampler> samplers;
    std::vector<EngineAnimChannel> channels;
    float duration = 0.0f; // max timestamp across all samplers
};

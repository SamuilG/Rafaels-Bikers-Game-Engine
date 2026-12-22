#pragma once

#include "../Core/System.h"
#include "Skeleton.hpp"
#include <vector>
#include <string>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

// Forward declare to avoid circular include
namespace engine { class SceneManager; class EventSystem; }


// One 2-bone IK chain (shoulder→elbow→hand or hip→knee→foot)
struct IKChainConfig {
    std::string rootBone;               // e.g. "upper_arm.L"
    std::string midBone;                // e.g. "forearm.L"
    std::string endBone;                // e.g. "hand.L"
    glm::vec3   localBikeTarget{0,0,0}; // target position in bike-local space (fallback)
    glm::vec3   localBikePole  {0,1,0}; // pole/elbow hint in bike-local space
    bool        enabled = true;

    // If set, the IK target is derived from this specific bike-part entity's
    // LocalTransform + localTargetOffset (e.g. steer, pedal).
    // Takes priority over localBikeTarget when non-zero.
    uint64_t  targetEntityId   = 0;
    glm::vec3 localTargetOffset{0,0,0}; // offset inside the target entity's local space

    // Filled by SceneManager each frame before AnimationSystem runs
    glm::vec3 worldTarget{0,0,0};
    glm::vec3 worldPole  {0,1,0};
};

// Rider IK component – attach to the character entity
struct RiderIKComponent {
    uint64_t bikeEntityId = 0;
    std::vector<IKChainConfig> chains;

    // Forward lean: degrees the spine tilts toward the handlebars (positive = lean forward).
    // Split evenly across Spine / Spine1 / Spine2 bones before IK is solved.
    float leanAngleDeg = 30.0f;
};

namespace engine {

class AnimationSystem final : public System {
public:
    void Init() override {}
    void Shutdown() override {}
    void Update(float dt) override { Step(dt, false); }
    void UpdateEditor(float dt) { Step(dt, true); }
    static void EvaluatePreview(SkeletonInstance& instance, const glm::mat4& world);
    // Refresh globals after local edits and before solving a dependent chain.
    // SolveChain leaves globals current. Neither operation advances playback.
    static void RefreshGlobals(SkeletonInstance& instance);
    static void SolveChain(SkeletonInstance& instance, const TwoBoneIK& chain, const glm::mat4& world);
    void set_scene_manager(SceneManager* sm) { mSceneManager = sm; }
    void SetEventSystem(EventSystem* events) { mEvents = events; }

private:
    SceneManager* mSceneManager = nullptr;
    EventSystem* mEvents = nullptr;
    void Step(float dt, bool editing);
};

} // namespace engine

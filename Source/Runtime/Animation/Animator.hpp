#pragma once

#include "AnimationData.hpp"
#include <glm/gtc/quaternion.hpp>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace engine {

struct BlendPoint {
    float threshold = 0;
    int animIndex = -1;
};

struct AnimatorState {
    std::string name;
    int animIndex = -1;
    bool looping = true;
    std::string blendParameter;
    // Strictly increasing thresholds. The first clip supplies the phase clock.
    std::vector<BlendPoint> blendTree;
};

enum class AnimatorCompare { Less, LessEqual, Equal, NotEqual, GreaterEqual, Greater };

struct AnimatorCondition {
    std::string parameter;
    AnimatorCompare comparison = AnimatorCompare::Greater;
    float value = 0;
};

struct AnimatorTransition {
    std::string from;
    std::string to;
    float fadeSeconds = 0;
    std::vector<AnimatorCondition> conditions; // AND, empty means unconditional
};

struct AnimationEvent {
    int animIndex = -1;
    float time = 0; // Seconds in the clip
    std::string name;
};

namespace animator_detail {
// A resolved state samples at most two clips, even in a large 1D tree.
struct Motion {
    int first = -1;
    int second = -1;
    float weight = 0;
    float duration = 0;
};

struct Fade {
    Motion source;
    float time = 0;
    bool looping = false;
    float elapsed = 0;
    float duration = 0;
    std::vector<LocalPose> snapshot; // Only needed when interrupting a fade.
};
} // namespace animator_detail

// Instance data. Clip and node indices are local to the bound skeleton asset.
struct Animator {
    int animIndex = -1;
    float currentTime = 0;
    bool looping = true;
    float speed = 1;
    bool playing = true;
    int rootMotionNode = -1; // Extract local translation and pin the node to rest.
    bool extractRootRotation = false;
    std::string currentState; // Empty selects direct clip playback.
    std::map<std::string, float> parameters;
    std::vector<AnimatorState> states;
    std::vector<AnimatorTransition> transitions;
    std::vector<AnimationEvent> events;

    bool Play(const std::vector<EngineAnimation>& clips, int index, float fadeSeconds = 0);
    bool Play(const std::vector<EngineAnimation>& clips, std::string_view name, float fadeSeconds = 0);
    bool PlayState(const std::vector<EngineAnimation>& clips, std::string_view name, float fadeSeconds = 0);
    void Pause() { playing = false; }
    void Resume() { playing = true; }
    void Rewind(const std::vector<EngineAnimation>& clips);
    void SetParameter(std::string name, float value);
    bool Fading() const { return fade.duration > 0; }
    void ResetTransient();

    // Per-evaluation output and transient state. No pointers into the asset.
    glm::vec3 rootDelta{0};
    glm::quat rootRotationDelta{1, 0, 0, 0}; // Delta in the root's parent frame.
    std::vector<std::string> firedEvents;
    animator_detail::Fade fade;
    bool entering = true;
    std::vector<LocalPose> blendScratch, fadeScratch;
    std::vector<std::size_t> eventOrder;
};

// A zero step samples the current pose without advancing or dispatching events.
inline void EvaluateAnimator(Animator& animator, const std::vector<EngineAnimation>& clips,
                             const std::vector<LocalPose>& rest, float dt, std::vector<LocalPose>& output);

} // namespace engine

#include "Animator.inl"

#pragma once

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::animator_detail {

using Clips = std::vector<EngineAnimation>;
using Pose = std::vector<LocalPose>;

inline bool ValidClip(const Clips& clips, int index) {
    return index >= 0 && static_cast<std::size_t>(index) < clips.size();
}

inline float Duration(const Clips& clips, int index) {
    if (!ValidClip(clips, index)) return 0;
    const float seconds = clips[index].duration;
    return seconds > 0 && std::isfinite(seconds) ? seconds : 0;
}

inline const AnimatorState* FindState(const Animator& animator, std::string_view name) {
    if (!name.empty()) {
        for (const auto& state : animator.states)
            if (state.name == name) return &state;
    }
    return nullptr;
}

inline bool ValidState(const Clips& clips, const AnimatorState& state) {
    if (state.blendTree.empty()) return ValidClip(clips, state.animIndex);
    if (state.blendParameter.empty()) return false;
    for (std::size_t i = 0; i < state.blendTree.size(); ++i) {
        const auto& point = state.blendTree[i];
        if (!std::isfinite(point.threshold) || !ValidClip(clips, point.animIndex) ||
            (i > 0 && point.threshold <= state.blendTree[i - 1].threshold)) return false;
    }
    return true;
}

inline Motion Resolve(const Animator& animator, const Clips& clips) {
    const auto* state = FindState(animator, animator.currentState);
    if (!state || !ValidState(clips, *state))
        return {animator.animIndex, -1, 0, Duration(clips, animator.animIndex)};
    if (state->blendTree.empty()) return {state->animIndex, -1, 0, Duration(clips, state->animIndex)};
    const auto& points = state->blendTree;
    const float duration = Duration(clips, points.front().animIndex);
    const auto value = animator.parameters.find(state->blendParameter);
    const float x = value == animator.parameters.end() ? 0 : value->second;
    if (x <= points.front().threshold) return {points.front().animIndex, -1, 0, duration};
    for (std::size_t i = 1; i < points.size(); ++i) {
        const auto& low = points[i - 1];
        const auto& high = points[i];
        if (x < high.threshold)
            return {low.animIndex, high.animIndex, (x - low.threshold) / (high.threshold - low.threshold), duration};
    }
    return {points.back().animIndex, -1, 0, duration};
}

inline bool Start(Animator& animator, const Clips& clips, int index, std::string state,
                  bool looping, float fadeSeconds) {
    if ((index != -1 && !ValidClip(clips, index)) || !std::isfinite(fadeSeconds) || fadeSeconds < 0)
        return false;
    Fade next;
    if (fadeSeconds > 0) {
        next.duration = fadeSeconds;
        if (animator.Fading()) {
            // A manual switch can interrupt a fade. Carry the last blended
            // pose across the cut without nesting an unbounded stack of fades.
            if (animator.fadeScratch.empty()) {
                next = std::move(animator.fade); // No frame sampled between calls.
                next.duration = fadeSeconds;
            } else next.snapshot = std::move(animator.fadeScratch);
        } else {
            next.source = Resolve(animator, clips);
            next.time = animator.currentTime;
            next.looping = animator.looping;
        }
    }
    animator.ResetTransient();
    animator.fade = std::move(next);
    animator.animIndex = index;
    animator.currentState = std::move(state);
    animator.currentTime = animator.speed < 0 ? Duration(clips, index) : 0;
    animator.looping = looping;
    animator.playing = true;
    animator.entering = true;
    return true;
}

inline bool Matches(const Animator& animator, const AnimatorCondition& condition) {
    const auto it = animator.parameters.find(condition.parameter);
    if (it == animator.parameters.end()) return false;
    const float a = it->second, b = condition.value;
    switch (condition.comparison) {
    case AnimatorCompare::Less:         return a < b;
    case AnimatorCompare::LessEqual:    return a <= b;
    case AnimatorCompare::Equal:        return a == b;
    case AnimatorCompare::NotEqual:     return a != b;
    case AnimatorCompare::GreaterEqual: return a >= b;
    case AnimatorCompare::Greater:      return a > b;
    }
    return false;
}

inline void Transition(Animator& animator, const Clips& clips) {
    if (animator.currentState.empty() || animator.Fading()) return;
    for (const auto& edge : animator.transitions) {
        if (edge.from != animator.currentState || edge.from == edge.to) continue;
        if (std::all_of(edge.conditions.begin(), edge.conditions.end(),
                        [&](const auto& condition) { return Matches(animator, condition); }) &&
            animator.PlayState(clips, edge.to, edge.fadeSeconds)) break;
    }
}

// Count signed wraps analytically so reverse playback and long frames retain
// root displacement even when the final sample time equals the initial time.
struct Step {
    float before = 0;
    float after = 0;
    double wraps = 0;
};

inline Step Advance(float time, float duration, bool looping, double delta) {
    if (!(duration > 0)) return {};
    const float before = std::isfinite(time) ? std::clamp(time, 0.f, duration) : 0;
    const double next = before + delta;
    if (!looping || delta == 0)
        return {before, static_cast<float>(std::clamp(next, 0., double(duration))), 0};
    double remainder = std::fmod(next, duration);
    if (remainder < 0) remainder += duration;
    return {before, static_cast<float>(remainder), std::floor(next / duration)};
}

inline Step ClipStep(Step step, float duration, float clock) {
    if (clock == duration) return step;
    if (clock <= 0 || duration <= 0) return {};
    return {step.before / clock * duration, step.after / clock * duration, step.wraps};
}

inline glm::quat Rotation(const glm::vec4& xyzw) {
    const glm::quat q(xyzw.w, xyzw.x, xyzw.y, xyzw.z);
    return glm::dot(q, q) > 1e-12f ? glm::normalize(q) : glm::quat(1, 0, 0, 0);
}

inline glm::vec4 Sample(const EngineAnimSampler& sampler, float t, bool rotation) {
    const auto& times = sampler.times;
    const auto& values = sampler.values;
    const bool cubic = sampler.interp == 2;
    if (t <= times.front()) return values[cubic ? 1 : 0];
    if (t >= times.back()) return values[values.size() - (cubic ? 2 : 1)];
    const auto hi = static_cast<std::size_t>(std::upper_bound(times.begin(), times.end(), t) - times.begin());
    const auto lo = hi - 1;
    if (sampler.interp == 1) return values[lo];
    const float span = times[hi] - times[lo];
    const float u = span > 0 ? (t - times[lo]) / span : 0;
    if (cubic) {
        // glTF stores (in-tangent, value, out-tangent) per key. Tangents
        // are derivatives per second, including the four quaternion terms.
        const float u2 = u * u, u3 = u2 * u;
        return (2 * u3 - 3 * u2 + 1) * values[3 * lo + 1] +
               (u3 - 2 * u2 + u) * span * values[3 * lo + 2] +
               (3 * u2 - 2 * u3) * values[3 * hi + 1] +
               (u3 - u2) * span * values[3 * hi];
    }
    if (rotation) {
        const glm::quat q = glm::slerp(Rotation(values[lo]), Rotation(values[hi]), u);
        return {q.x, q.y, q.z, q.w};
    }
    return glm::mix(values[lo], values[hi], u);
}

struct RootExtraction {
    int node;
    bool rotation;
};

struct RootDelta {
    glm::vec3 translation{0};
    glm::quat rotation{1, 0, 0, 0};
};

inline glm::quat RotationDelta(const EngineAnimSampler& sampler, Step step, float duration, glm::quat after) {
    const auto before = Rotation(Sample(sampler, step.before, true));
    if (step.wraps != 0) {
        // Stitch the two partial cycles at the seam. For N signed wraps the
        // parent-space increment is Q_after * (Q_start^-1 Q_end)^N * Q_before^-1.
        const auto start = Rotation(Sample(sampler, 0, true));
        const auto end = Rotation(Sample(sampler, duration, true));
        auto cycle = glm::normalize(glm::conjugate(start) * end);
        if (step.wraps < 0) cycle = glm::conjugate(cycle);
        for (double n = std::abs(step.wraps); n >= 1; n = std::floor(n / 2)) {
            if (std::fmod(n, 2) != 0) after = glm::normalize(after * cycle);
            if (n >= 2) cycle = glm::normalize(cycle * cycle);
        }
    }
    return glm::normalize(after * glm::conjugate(before));
}

inline RootDelta SampleClip(const EngineAnimation& clip, Step step, const Pose& rest, RootExtraction root, Pose& pose) {
    pose = rest;
    RootDelta delta;
    for (const auto& channel : clip.channels) {
        const int node = channel.nodeIndex, index = channel.samplerIndex;
        if (node < 0 || static_cast<std::size_t>(node) >= pose.size() ||
            index < 0 || static_cast<std::size_t>(index) >= clip.samplers.size()) continue;
        const auto& sampler = clip.samplers[index];
        if (sampler.times.empty() ||
            sampler.values.size() != sampler.times.size() * (sampler.interp == 2 ? 3 : 1)) continue;
        const auto value = Sample(sampler, step.after, channel.path == 1);
        if (channel.path == 0 && node == root.node) {
            // Keep the local pose in place. Only motion within the clip
            // contributes, never the distance between two clips' origins.
            delta.translation = glm::vec3(value - Sample(sampler, step.before, false));
            if (step.wraps != 0) {
                delta.translation += static_cast<float>(step.wraps) *
                    glm::vec3(Sample(sampler, clip.duration, false) - Sample(sampler, 0, false));
            }
        } else if (channel.path == 1 && node == root.node && root.rotation) {
            delta.rotation = RotationDelta(sampler, step, clip.duration, Rotation(value));
        } else if (channel.path == 0) pose[node].translation = glm::vec3(value);
        else if (channel.path == 1) pose[node].rotation = Rotation(value);
        else if (channel.path == 2) pose[node].scale = glm::vec3(value);
    }
    return delta;
}

inline void Blend(Pose& pose, const Pose& other, float weight) {
    for (std::size_t i = 0; i < pose.size(); ++i) {
        pose[i].translation = glm::mix(pose[i].translation, other[i].translation, weight);
        pose[i].rotation = glm::normalize(glm::slerp(pose[i].rotation, other[i].rotation, weight));
        pose[i].scale = glm::mix(pose[i].scale, other[i].scale, weight);
    }
}

inline RootDelta SampleMotion(const Clips& clips, Motion motion, Step step, const Pose& rest,
                              RootExtraction root, Pose& output, Pose& scratch) {
    if (!ValidClip(clips, motion.first)) {
        output = rest;
        return {};
    }
    const auto sample = [&](int index, Pose& pose) {
        return SampleClip(clips[index], ClipStep(step, Duration(clips, index), motion.duration), rest, root, pose);
    };
    const auto delta = sample(motion.first, output);
    if (!ValidClip(clips, motion.second) || motion.weight <= 0) return delta;
    const auto second = sample(motion.second, scratch);
    Blend(output, scratch, motion.weight);
    return {glm::mix(delta.translation, second.translation, motion.weight),
            glm::normalize(glm::slerp(delta.rotation, second.rotation, motion.weight))};
}

// Events belong to the incoming motion's dominant clip. The outgoing side
// of a fade and the other blend-tree clip cannot duplicate footsteps.
inline void CollectEvents(Animator& animator, const Clips& clips, Motion motion, Step step, bool reverse) {
    if (animator.events.empty()) return;
    const int index = motion.weight >= 0.5f ? motion.second : motion.first;
    const float duration = Duration(clips, index);
    if (duration <= 0) return;
    step = ClipStep(step, duration, motion.duration);
    auto& order = animator.eventOrder;
    order.clear();
    for (std::size_t i = 0; i < animator.events.size(); ++i) {
        const auto& event = animator.events[i];
        if (step.wraps == 0 && (reverse ? (event.time > step.before || event.time < step.after)
                                        : (event.time < step.before || event.time > step.after))) continue;
        if (event.animIndex == index && event.time >= 0 && event.time <= duration && !event.name.empty())
            order.push_back(i);
    }
    if (order.empty()) return;
    std::sort(order.begin(), order.end(), [&](auto i, auto j) {
        const float a = animator.events[i].time, b = animator.events[j].time;
        if (a == b) return i < j;
        return reverse ? a > b : a < b;
    });

    // Closed at arrival, open at departure except on entry. Preserve both
    // the outgoing end marker and the incoming start marker at a loop seam.
    // Bound the queue in case of a very short clip or an enormous time step.
    constexpr std::size_t maxEventsPerStep = 4096;
    const double wraps = std::abs(step.wraps);
    for (double cycle = 0; cycle <= wraps; ++cycle) {
        const float from = cycle == 0 ? step.before : (reverse ? duration : 0);
        const float to = cycle == wraps ? step.after : (reverse ? 0 : duration);
        const bool includeFrom = cycle != 0 || (animator.entering && from == (reverse ? duration : 0));
        for (auto i : order) {
            const auto& event = animator.events[i];
            if (event.time == from && !includeFrom) continue;
            if (reverse ? (event.time > from || event.time < to) : (event.time < from || event.time > to)) continue;
            animator.firedEvents.push_back(event.name);
            if (animator.firedEvents.size() == maxEventsPerStep) return;
        }
    }
}

inline RootDelta ApplyFade(Animator& animator, const Clips& clips, Motion motion, float dt,
                           const Pose& rest, Pose& output, RootDelta displacement) {
    auto& fade = animator.fade;
    const RootExtraction root{animator.rootMotionNode, animator.extractRootRotation};
    const float elapsed = (std::min)(dt, fade.duration - fade.elapsed);
    const double delta = std::isfinite(animator.speed) ? double(elapsed) * animator.speed : 0;
    const float startWeight = 1 - fade.elapsed / fade.duration;
    fade.elapsed += elapsed;
    const float endWeight = 1 - fade.elapsed / fade.duration;
    const bool frozen = !fade.snapshot.empty() && fade.snapshot.size() == rest.size();
    RootDelta outgoing;
    if (!frozen) {
        const Step previous = Advance(fade.time, fade.source.duration, fade.looping, delta);
        outgoing = SampleMotion(clips, fade.source, previous, rest, root, animator.fadeScratch, animator.blendScratch);
        fade.time = previous.after;
    }
    if (endWeight > 0) {
        Blend(output, frozen ? fade.snapshot : animator.fadeScratch, endWeight);
        animator.fadeScratch = output;
    }
    // Integrate the mean fade weight over just the overlap. On a long frame
    // any motion after the transition belongs entirely to the incoming clip.
    if (root.node >= 0 && delta != 0) {
        auto incoming = displacement;
        if (elapsed < dt) {
            const Step overlap = Advance(animator.currentTime, motion.duration, animator.looping, delta);
            incoming = SampleMotion(clips, motion, overlap, rest, root, animator.fadeScratch, animator.blendScratch);
        }
        const float weight = (startWeight + endWeight) * .5f;
        displacement.translation += (outgoing.translation - incoming.translation) * weight;
        if (root.rotation) {
            const auto blended = glm::slerp(incoming.rotation, outgoing.rotation, weight);
            const auto remaining = displacement.rotation * glm::conjugate(incoming.rotation);
            displacement.rotation = glm::normalize(remaining * blended);
        }
    }
    if (fade.elapsed >= fade.duration) fade = {};
    return displacement;
}

} // namespace engine::animator_detail

namespace engine {

inline bool Animator::Play(const std::vector<EngineAnimation>& clips, int index, float fadeSeconds) {
    return animator_detail::Start(*this, clips, index, {}, looping, fadeSeconds);
}

inline bool Animator::Play(const std::vector<EngineAnimation>& clips, std::string_view name, float fadeSeconds) {
    if (name.empty()) return false;
    for (std::size_t i = 0; i < clips.size(); ++i)
        if (clips[i].name == name) return Play(clips, static_cast<int>(i), fadeSeconds);
    return false;
}

inline bool Animator::PlayState(const std::vector<EngineAnimation>& clips, std::string_view name, float fadeSeconds) {
    const auto* state = animator_detail::FindState(*this, name);
    if (!state || !animator_detail::ValidState(clips, *state)) return false;
    const int index = state->blendTree.empty() ? state->animIndex : state->blendTree.front().animIndex;
    return animator_detail::Start(*this, clips, index, state->name, state->looping, fadeSeconds);
}

inline void Animator::SetParameter(std::string name, float value) {
    if (!name.empty() && std::isfinite(value)) parameters[std::move(name)] = value;
}

inline void Animator::Rewind(const std::vector<EngineAnimation>& clips) {
    ResetTransient();
    currentTime = speed < 0 ? animator_detail::Resolve(*this, clips).duration : 0;
    entering = true;
}

inline void Animator::ResetTransient() {
    fade = {};
    fadeScratch.clear();
    entering = false;
    rootDelta = glm::vec3(0);
    rootRotationDelta = glm::quat(1, 0, 0, 0);
    firedEvents.clear();
}

inline void EvaluateAnimator(Animator& animator, const std::vector<EngineAnimation>& clips,
                             const std::vector<LocalPose>& rest, float dt, std::vector<LocalPose>& output) {
    using namespace animator_detail;
    animator.firedEvents.clear();
    animator.rootDelta = glm::vec3(0);
    animator.rootRotationDelta = glm::quat(1, 0, 0, 0);
    const bool tick = animator.playing && std::isfinite(dt) && dt > 0;
    if (tick) Transition(animator, clips);
    const double delta = tick && std::isfinite(animator.speed) ? double(dt) * animator.speed : 0;
    const Motion motion = Resolve(animator, clips);
    const Step step = Advance(animator.currentTime, motion.duration, animator.looping, delta);
    const RootExtraction root{animator.rootMotionNode, animator.extractRootRotation};
    auto displacement = SampleMotion(clips, motion, step, rest, root, output, animator.blendScratch);
    if (animator.Fading())
        displacement = ApplyFade(animator, clips, motion, tick ? dt : 0.f, rest, output, displacement);
    if (tick) animator.currentTime = step.after;
    if (delta != 0) {
        animator.rootDelta = displacement.translation;
        animator.rootRotationDelta = displacement.rotation.w < 0 ? -displacement.rotation : displacement.rotation;
        CollectEvents(animator, clips, motion, step, delta < 0);
        animator.entering = false;
    }
}

} // namespace engine

#pragma once

#include "Guard.hpp"
#include "Runtime/Animation/AnimationSystem.hpp"
#include <glm/gtx/quaternion.hpp>

namespace badminton::stroke {

// Measure in player space. Translation of the torso is already supplied
// by the animated shoulder, so it must not be added to the wrist twice.
struct Tangent {
    glm::vec3 velocity{}, spin{};
};
inline Tangent tangent(glm::vec3 from,glm::vec3 to,glm::quat a,glm::quat b,float seconds) {
    auto delta=glm::normalize(b*glm::inverse(a));
    if (delta.w<0) delta=-delta;
    const auto xyz=glm::vec3(delta.x,delta.y,delta.z);
    const float r=glm::length(xyz);
    const float angle=r<1e-6f ? 2.f : 2.f*std::atan2(r,delta.w)/r;
    return {(to-from)/seconds,xyz*(angle/seconds)};
}

// Symmetric filtering of the authored keys has no playback latency. Keep
// each neighbour in the centre key's hemisphere, including across 180°.
inline constexpr size_t upperCount=11;
using UpperPose=std::array<glm::quat,upperCount>;
inline UpperPose soften(const std::vector<UpperPose>& keys,int frame) {
    constexpr std::array weights{1.f,.87f,.56f,.26f,.09f};
    UpperPose out=keys[frame];
    for (int d=1;d<int(weights.size());++d) for (int side : {-1,1}) {
        const auto& other=keys[std::clamp(frame+side*d,0,int(keys.size())-1)];
        for (int j=0;j<int(out.size());++j)
            out[j]+=other[j]*(glm::dot(keys[frame][j],other[j])<0?-weights[d]:weights[d]);
    }
    for (auto& q:out) q=glm::normalize(q);
    return out;
}

class StrokeFlow {
    using Rig=engine::SkeletonInstance;
    static constexpr float hz=60; // authoring rate of the player clips
    static constexpr int shoulder=3,hand=5,pelvis=10;
    struct Curve { std::vector<UpperPose> raw, smooth; };
    std::array<Curve,motionNames.size()> curves;
    std::array<int,upperCount> upper{};
    UpperPose target{}, from{};
    std::vector<engine::LocalPose> outgoing;
    std::string_view guard;
    float changed=0,lastTime=0;
    bool redirected=false;

    void prepare(Rig& rig,const Match& m,float recoveryStart,float join) const {
        const auto& a=rig.animator;
        const auto& curve=curves[int(m.players[0].motion)];
        const auto& keys=curve.smooth;
        const float t=a.currentTime;
        // Leave the strike and any late sweep untouched. Ramp back up
        // relative to the actual crossing, even when it missed the marker.
        const float distance=std::max(m.strokeMarker()-t,t-recoveryStart);
        const float gain=glm::smoothstep(.012f,.076f,t)*
            glm::smoothstep(.016f,.085f,distance);
        if (keys.empty() || (gain<=0 && join<=0)) return;
        const float frame=std::min(t*hz,float(keys.size()-1));
        const int i=int(frame),next=std::min(i+1,int(keys.size())-1);
        for (int j=0;j<int(upper.size());++j) if (upper[j]>=0) {
            auto& q=rig.pose[upper[j]].rotation;
            const auto smooth=glm::slerp(keys[i][j],keys[next][j],frame-i);
            if (a.Fading()) {
                // A retimed arm may already be halfway through a stroke
                // when the guard is still fading. Only filter its share.
                const auto raw=glm::slerp(curve.raw[i][j],curve.raw[next][j],frame-i);
                const float w=gain*a.fade.elapsed/a.fade.duration;
                q=glm::normalize(glm::slerp(glm::quat(1,0,0,0),smooth*glm::inverse(raw),w)*q);
                // A second button already blends the displayed upper body
                // into the attack in blendJoin. Avoid easing it twice.
                if (join>0 && j!=pelvis)
                    q=glm::normalize(glm::slerp(q,glm::slerp(raw,smooth,gain),join));
            } else q=glm::normalize(glm::slerp(q,smooth,gain));
        }
    }
public:
    void bind(Rig& sample,decltype(upper) nodes) {
        upper=nodes;
        const auto& asset=*sample.asset;
        auto& a=sample.animator;
        a.looping=false;
        for (int i=0;i<int(curves.size());++i) {
            if (!isDirect(Motion(i)) || !a.Play(asset.clips,motionNames[i])) continue;
            auto& c=curves[i];
            auto& raw=c.raw;
            raw.clear();
            const float duration=asset.clips[a.animIndex].duration;
            const int last=int(std::ceil(duration*hz));
            raw.reserve(last+1);
            for (int f=0;f<=last;++f) {
                a.currentTime=std::min(f/hz,duration);
                engine::EvaluateAnimator(a,asset.clips,asset.rest,0,sample.pose);
                auto& key=raw.emplace_back();
                for (int j=0;j<int(upper.size());++j)
                    key[j]=upper[j]>=0 ? sample.pose[upper[j]].rotation : glm::quat(1,0,0,0);
            }
            c.smooth.resize(raw.size());
            for (int f=0;f<int(raw.size());++f) c.smooth[f]=soften(raw,f);
        }
    }
    Tangent measure(Rig& sample,int clip,float marker) const {
        sample.animator.Play(sample.asset->clips,clip);
        const auto handAt=[&](float t) {
            sample.animator.currentTime=t;
            engine::AnimationSystem::EvaluatePreview(sample,glm::mat4(1));
            const auto& palm=sample.globals[upper[hand]];
            return std::pair{glm::vec3(palm[3]-sample.globals[upper[shoulder]][3]),
                             glm::normalize(glm::quat_cast(glm::mat3(palm)))};
        };
        const auto [p,q]=handAt(marker-1/hz);
        const auto [r,s]=handAt(marker+1/hz);
        return tangent(p,r,q,s,2/hz);
    }
    void reset() { guard={}; outgoing.clear(); }
    void startFade(engine::Animator& a) {
        // Only the base pose, before foot placement, grip and gaze. Applying
        // those modifiers twice would give a kick on the first idle frame.
        if (!outgoing.empty() && a.Fading()) a.fade.snapshot=outgoing;
        reset();
    }
    void apply(Rig& rig,Rig& sample,const Match& m,bool impact,float join) {
        const auto& h=m.hud;
        if (!isDirect(m.players[0].motion) || impact) { reset(); return; }
        const float t=rig.animator.currentTime;
        const float end=rig.asset->clips[rig.animator.animIndex].duration;
        const float remaining=h.recoveryTotal*Match::swingTempo;
        prepare(rig,m,end-remaining,join);
        const float begin=end-std::min(.25f,remaining*.56f);
        if (h.windingUp() || remaining<=0 || t<=begin) reset();
        else {
            // After the follow-through, return directly to the selected
            // guard. A second change starts at the last displayed posture.
            const auto wanted=guardClip(h.highStance?Motion::ReadyHigh:Motion::ReadyLow,
                                        h.readyGuard(),h.highStance);
            if (guard!=wanted && sample.animator.Play(rig.asset->clips,wanted)) {
                redirected=!outgoing.empty();
                changed=redirected?lastTime:begin;
                guard=wanted;
                engine::AnimationSystem::EvaluatePreview(sample,glm::mat4(1));
                // Pelvis rotation belongs to the active leg cycle.
                for (int j=0;j<pelvis;++j) if (upper[j]>=0) {
                    target[j]=sample.pose[upper[j]].rotation;
                    if (redirected) from[j]=outgoing[upper[j]].rotation;
                }
            }
            if (!guard.empty()) {
                const float weight=glm::smoothstep(changed,std::max(end,changed+.13f),t);
                for (int j=0;j<pelvis;++j) if (upper[j]>=0) {
                    auto& q=rig.pose[upper[j]].rotation;
                    q=glm::normalize(glm::slerp(redirected?from[j]:q,target[j],weight));
                }
                outgoing=rig.pose;
                lastTime=t;
            }
        }
        engine::AnimationSystem::RefreshGlobals(rig);
    }
};

} // namespace badminton::stroke

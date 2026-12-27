#pragma once
#include "StrokeRecovery.hpp"
#include "RunningGuard.hpp"
#include "Runtime/Animation/AnimationSystem.hpp"
#include <glm/gtx/quaternion.hpp>

namespace badminton {

namespace footwork_detail {
// An off-cue Q swing has no strikeTarget until entry, often too late
// for the gather step. Read only the existing flight over the clip's
// remaining sweep. The extended, stationary guard has a fixed local zone.
struct StrokeApproach {
    glm::vec3 cork;
    float marker;
    static constexpr float stepLead=.079f;
    static constexpr float sweepTail=tick*float(Clip{}.sweep.size()/2);
};
inline std::optional<StrokeApproach> focusApproach(const Match& m) {
    const auto& h=m.hud;
    const auto& p=m.players[0];
    if (!h.focused || !h.windingUp() || m.contact || h.phase!=Phase::Rally || h.receiver!=0 ||
        h.pathNet || h.pathNext<=0 || h.pathNext>=int(h.trajectory.size()) ||
        h.jump.active() || p.dash.active() || h.swingGuard==Guard::Neutral ||
        glm::length(zoneShift(h.swingGuard,h.focusOffset))<focusReach-.001f) return {};
    if (glm::distance(h.trajectory[h.pathNext-1],m.shuttle.pos)>.001f) return {};
    const auto zone=reachZone(h.swingGuard,h.focusOffset);
    const auto local=[&](glm::vec3 point) { return rotate(point-p.pos,-p.turn); };
    const float end=m.strokeMarker()+StrokeApproach::sweepTail;
    auto a=local(m.shuttle.pos);
    for (int i=h.pathNext;i<int(h.trajectory.size());++i) {
        const float time=p.elapsed+(i-h.pathNext+1)*tick*p.rate;
        if (time>end+.00001f) break;
        const auto b=local(h.trajectory[i]);
        float enter=0,leave=1;
        if (h.trajectory[i].z>0 && zone.intersect(a,b,enter,leave)) {
            // If live entry leaves enough time, keep the usual plant
            // and take-off untouched. Only anticipate a short approach.
            if (m.strokeMarker()-time>StrokeApproach::stepLead*p.rate) return {};
            if (time+.00001f>=m.strokeMarker() || leave<1) {
                const float u=time>m.strokeMarker()+.00001f ? enter : leave;
                return StrokeApproach{glm::mix(a,b,u),time};
            }
        }
        a=b;
    }
    return {};
}

// Move has two 16-frame halves. SwitchStance plays the right transfer
// first and the left one second. Reading its phase also handles reversal.
struct Support { int foot; float phase; };
inline Support support(Motion motion,float phase) {
    const int first=motion==Motion::Move?1:0;
    return phase<.5f ? Support{first,2*phase} : Support{1-first,2*phase-1};
}
inline float clearance(glm::vec3 pivot,glm::quat rotation) {
    return pivot.y+std::min(0.f,(rotation*glm::vec3(0,0,.262f)).y);
}
} // namespace footwork_detail

// The court transform belongs to Match. This layer moves Hips inside that
// transform. The feet are planned in court space, including during a turn.
class StrokeFootwork {
    using Rig=engine::SkeletonInstance;
    using Animation=engine::AnimationSystem;
    using V=glm::vec3;
    using Q=glm::quat;
    using Base=footwork_detail::Base;
    using Pose=footwork_detail::Pose;
    using Shoe=footwork_detail::Shoe;
    static constexpr V toe=footwork_detail::toe;
    static Q yaw(float a) { return footwork_detail::yaw(a); }
    static Q pitch(float a) { return footwork_detail::pitch(a); }
    footwork_detail::Locomotion walk;
    footwork_detail::OverheadSteps recovery;
    stroke::RunningGuard running;
    // Preserve the last displayed approach through the short crossfade
    // into an authored shot. Take-off and lunge already inherit their feet.
    struct Handoff {
        Pose from{};
        V base{};
        float remaining=0;
    } handoff;
    int lastFeed=-1;
    float feederTime=0;
    bool feeding=false;
    struct Leg {
        int thigh=-1, shin=-1, foot=-1;
        float reach=0;
    } legs[2];
    int pelvis=-1, spine=-1;

    enum class Action { None, Jump, Lunge };
    enum class Finish { Normal, Clear, Smash };
    static Finish overheadFinish(Motion motion) {
        if (motion==Motion::HighUpClear || motion==Motion::LowUpClear) return Finish::Clear;
        if (motion==Motion::HighUpSmash) return Finish::Smash;
        return Finish::Normal;
    }
    struct Step {
        Action action=Action::None;
        std::optional<footwork_detail::StrokeApproach> approach;
        Finish finish=Finish::Normal;
        unsigned swing=0;
        int lead=0;
        bool recoverToDash=false;
        float time=0, leadTime=0, rise=0, landing=0, speed=0;
        Pose from{}, plant{};
        V target{}, localHip{}, endBase{}, takeoff{}, momentum{}, hitHip{};
    } step;
    static constexpr float secondTouch=.026f;
    // A stroke can end before the last return step. Keep the shoe contacts
    // in court space across the handoff to Move and the guard crossfade.
    struct ReturnSteps {
        unsigned swing=0;
        Finish finish=Finish::Normal;
        bool active=false, landed=false, moving=false;
        int next=0, count=0;
        float elapsed=0, lift=0, duration=0, speed=0, still=0, settle=0;
        V offset{}, base{}, velocity{};
        Shoe feet[2], goal{};
        footwork_detail::Locomotion strides;
        bool following() const { return !landed && finish!=Finish::Normal && count==0; }
    } gait;

    void startReturn(const Pose& pose,Base base,int first,float downSpeed) {
        gait={};
        auto& g=gait;
        g.active=true;
        g.landed=downSpeed>0;
        g.speed=downSpeed;
        g.next=first;
        g.swing=step.swing;
        g.finish=step.finish;
        g.offset=pose.hip-base.position;
        g.base=base.position;
        for (int i=0;i<2;++i) {
            g.feet[i]=pose.feet[i];
            g.feet[i].anchor.y=0;
        }
        // Let the forefoot receive the landing before releasing the heel.
        g.lift=g.landed ? (g.finish==Finish::Smash?.103f:.064f) : .018f;
        supportFoot=-1;
    }

    // Forecast from actual court motion, including manual steering and
    // shortened returns. Only the foot in flight can acquire a new target.
    Shoe footfall(const Pose& raw,Base base,bool ready,float remaining) const {
        const auto& g=gait;
        const int i=g.next;
        const float side=i?1.f:-1.f;
        // Late overhead: keep the left pivot under load and step past it
        // with the racket foot. Follow court travel if the return has begun.
        if (g.following()) {
            const auto pivot=base.local(g.feet[0].ankle());
            const auto lead=rotate(g.velocity*remaining,-base.turn);
            const float x=std::max(pivot.x+.16f,.20f+lead.x);
            const float z=std::clamp(pivot.z-.22f,-.46f,-.17f)+lead.z;
            return planted(base.point({x,0,z}),base.turn-.18f);
        }
        if (ready) {
            auto shoe=raw.feet[i];
            shoe.anchor.y=0;
            return shoe;
        }
        if (!g.landed && !g.count)
            return planted(g.base+rotate({.20f*side,0,.16f},base.turn),base.turn-.24f*side);
        const float lead=std::min(.24f,remaining+.073f);
        // On the first push, the court root may still be at rest. Start
        // under the hips, then steer this step as the actual return begins.
        const float push=!g.landed && g.finish==Finish::Normal && g.count==1 ? 1-ramp(.156f,.197f,g.elapsed) : 0.f;
        const auto centre=base.position+glm::mix(g.velocity*lead,-flat(g.offset)*1.26f,push);
        // A clear can walk through. After a smash gather the left foot
        // behind the right unless the player is already running away.
        const bool gather=g.finish==Finish::Smash && !i && g.count<2;
        const float z=gather ? glm::mix(.104f,-.039f,ramp(.3f,2.f,glm::length(g.velocity))) : .039f*side;
        auto shoe=planted(centre+rotate({.194f*side,0,z},base.turn),base.turn-.22f*side);
        const auto across=rotate({side,0,0},base.turn);
        const float separation=glm::dot(shoe.anchor-g.feet[1-i].anchor,across);
        // In a side shuffle the closing foot stays inside the leading foot.
        shoe.anchor+=across*std::max(0.f,.105f-separation);
        return shoe;
    }

    Pose advanceReturn(const Pose& raw,Base base,const Match& match,V delta,float dt) {
        const auto& player=match.players[0];
        auto& g=gait;
        // Preserve P1's first push out of a lunge. Once the other foot
        // has arrived, steering needs the same overlap and release rules
        // as an ordinary run, including a reversal during follow-through.
        // P1's backward push already fits a straight retreat from the
        // net. Lateral cuts and runs towards the net need a different
        // supporting foot. Wait until the direction is established.
        const bool cut=delta.z<-.1f*dt || std::abs(delta.x)>std::max(.1f*dt,std::abs(delta.z));
        // The impact tick can still include the last few millimetres
        // of approach. Do not interpret that as the start of a return.
        if (dt>0 && cut && (g.elapsed>0 || glm::length(player.velocity)>.1f) &&
            !g.landed && g.count && !g.moving && !g.strides.active) {
            const Base last{base.position-delta,base.turn};
            Pose load=previous;
            for (int i=0;i<2;++i) load.feet[i]=g.feet[i];
            g.strides.resume(load,raw,last,delta/dt,g.next,match.hud.stanceBlend);
        }
        if (g.strides.active) {
            auto pose=g.strides.walk(raw,previous,base,base.position-delta,match.hud.stanceBlend,dt);
            g.active=g.strides.active;
            return pose;
        }
        g.elapsed+=dt;
        const float t=g.elapsed;
        if (dt>0) {
            g.velocity=glm::mix(g.velocity,delta/dt,1-std::exp(-dt*64.f));
            const bool idle=(!player.striking() || match.swingId!=g.swing) && player.motion!=Motion::Move &&
                player.motion!=Motion::SwitchStance;
            g.still=idle && glm::length(delta)<.08f*dt ? g.still+dt : 0.f;
            g.base=glm::mix(g.base,base.position,1-std::exp(-dt*32.f));
        }
        const float speed=glm::length(g.velocity);
        const float run=ramp(.2f,2.6f,speed);
        const bool ready=g.still>.033f;
        // A new input can arrive halfway back to the guard. Unwind
        // the pose blend over time instead of clearing it in one sample.
        g.settle=std::max(ramp(.07f,.245f,g.still),g.settle-9.f*dt);
        Pose out;
        const float returnTime=g.landed?.28f:.33f;
        const float transfer=ramp(.012f,returnTime,t);
        const auto direction=speed>.01f ? rotate(g.velocity/speed,-base.turn) : V(0,0,-1);
        const float stance=match.hud.stanceBlend;
        const float hip=glm::mix(glm::mix(.76f,.84f,stance),footwork_detail::pattern(direction,stance).hip,run);
        const V neutral=rotate({.018f,hip,.034f},base.turn);
        out.hip=g.base+glm::mix(g.offset,neutral,transfer);
        if (g.landed) {
            // Match the downward velocity, bend the knees, then push back
            // up into the first stride. Do not rewind to the takeoff pose.
            const float low=.772f-.052f*ramp(1.f,2.6f,g.speed)-(g.finish==Finish::Smash?.026f:0.f);
            out.hip.y=footwork_detail::transfer(g.offset.y,low,-g.speed,0.f,t,.123f)
                      +(hip-low)*ramp(.123f,.287f,t);
        } else {
            out.hip.y-=.028f*footwork_detail::clearanceArc(t/.165f);
            if (g.finish!=Finish::Normal)
                out.hip+=rotate({.064f,0,-.107f},base.turn)*footwork_detail::clearanceArc(t/.38f);
        }
        for (int i=0;i<2;++i) {
            out.feet[i]=g.feet[i];
            if (g.landed && (g.count==0 || (g.count==1 && i==g.next))) {
                const float delay=(!g.count && i==g.next) ? 0.f : secondTouch;
                out.feet[i].anchor.y=g.speed*std::max(0.f,delay-t);
                out.feet[i].roll(-.49f*ramp(delay,delay+.101f,t));
            }
        }

        // Keep a stationary overhead on its front foot until the guard
        // is available. Routing through a running stance adds a false step.
        const bool hold=g.finish!=Finish::Normal && g.count>0 && speed<.08f &&
            !ready && match.swingId==g.swing && player.motion!=Motion::SwitchStance;
        if (!g.moving && t>=g.lift && !hold) {
            const bool settled=g.count>=2 || (!g.landed && g.finish!=Finish::Normal && g.count>0);
            if (ready && settled) {
                const auto error=[&](int i) {
                    return glm::distance(flat(g.feet[i].anchor),flat(raw.feet[i].anchor))+
                        .25f*glm::distance(flat(g.feet[i].ankle()),flat(raw.feet[i].ankle()));
                };
                if (error(g.next)<.009f) g.next=1-g.next;
                if (error(g.next)<.009f && g.settle>=1 && t>returnTime) {
                    g.active=false;
                    return raw;
                }
            }
            const auto target=footfall(raw,base,ready,.10f);
            const float distance=glm::distance(g.feet[g.next].anchor,target.anchor);
            const float turnError=glm::length(flat(g.feet[g.next].ankle()-target.ankle()));
            if (distance+.25f*turnError>.008f || !settled) {
                // A settled pair can wait here for the guard crossfade.
                // Do not carry that idle time into a new step.
                g.lift=std::max(g.lift,t-dt);
                g.moving=true;
                g.duration=glm::mix(.112f,.148f,ramp(.18f,1.04f,distance));
                // Quick lateral changes need a shorter support interval
                // than a straight retreat to avoid dragging the outside foot.
                const float sideways=std::abs(rotate(g.velocity,-base.turn).x);
                g.duration*=1-.16f*ramp(3.2f,4.9f,sideways);
                // After an abrupt reversal the free foot can start well
                // behind the hips. Budget extra flight time for that reach.
                g.duration=std::max(g.duration,std::min(.19f,.109f*distance));
                if (!g.landed && g.finish==Finish::Normal && g.count==1) g.duration=.177f;
                if (g.following()) g.duration=.178f;
                g.goal=target;
            }
        }
        if (g.moving) {
            const int i=g.next;
            const float phase=std::min(1.f,(t-g.lift)/g.duration);
            const float remaining=g.duration*(1-phase);
            if (dt>0 && phase<.79f) {
                const auto next=footfall(raw,base,ready,remaining);
                const auto correction=next.anchor-g.goal.anchor;
                const float weight=1-ramp(.65f,.79f,phase);
                const float tracking=std::min(1-std::exp(-24.f*dt),dt*3.6f/std::max(.001f,glm::length(correction)));
                g.goal.anchor+=correction*(weight*tracking);
                g.goal.rot=glm::slerp(g.goal.rot,next.rot,weight*std::min(1.f,dt*33.f));
            }
            const float height=footwork_detail::clearanceArc(phase);
            const float stride=glm::distance(g.feet[i].anchor,g.goal.anchor);
            const float strideSize=ramp(.008f,.40f,stride);
            const float u=footwork_detail::stride(phase);
            auto& shoe=out.feet[i];
            shoe.anchor=glm::mix(shoe.anchor,g.goal.anchor,u);
            const bool follow=g.following();
            shoe.anchor.y+=(follow?.054f:(.031f+.063f*strideSize)*ramp(.004f,.055f,stride))*height;
            shoe.rot=glm::slerp(shoe.rot,g.goal.rot,u);
            shoe.roll(.235f*height*strideSize);
            // Load the supporting leg before bringing the free foot across.
            const float weight=height*strideSize*ramp(.06f,.24f,t);
            out.hip+=rotate({(i?-1.f:1.f)*.025f*weight,.027f*weight*run,0},base.turn);
            if (phase>=1) {
                g.feet[i]=g.goal;
                g.moving=false;
                ++g.count;
                g.next=1-i;
                g.lift+=g.duration+(follow?.033f:.008f);
            }
        }
        out.hip=glm::mix(out.hip,raw.hip,transfer*g.settle);
        return out;
    }

    Pose returnSteps(const Pose& raw,Base base,const Match& match,float dt) {
        // A rendered frame can contain a touchdown and the start of the
        // next step. Advance the planner at court tick resolution so both
        // events run, with the same amount of lead, even at 30 Hz.
        const V motion=flat(base.position-lastBase);
        const int ticks=gait.elapsed<0 ? 1 : std::max(1,int(std::round(dt/tick)));
        const V delta=motion/float(ticks);
        Pose result=raw;
        for (int i=ticks-1;i>=0 && gait.active;--i) {
            const Base sampleBase{base.position-float(i)*delta,base.turn};
            result=advanceReturn(raw,sampleBase,match,delta,dt/ticks);
        }
        return result;
    }

    // Space starts a jump before there is a swing to plan. Keep its
    // support pose across changes of racket clip, including a whiff.
    Pose pushOff{};
    float jumpFrame=FocusJump::duration;
    V jumpPreview{};
    // A dash can start on either half of Move or SwitchStance. Preserve
    // the actual shoe contacts, including a raised swing foot.
    Pose dashStart{};
    bool returnDash=false;
    int dashFrame=-1;
    V dashVelocity{}, lastBase{};
    float dashTurn=0, dashRecovery=0, dashLoad=0, lean=0;
    Pose previous{};
    unsigned lastStep=0;
    bool havePose=false;
    float load=0, extension=0;
    Guard preparing=Guard::Neutral;
    int supportFoot=-1;
    V supportPoint{}, gatherPoint{};
    std::array<std::optional<Shoe>,2> approachPlant{};
    static V flat(V v) { return {v.x,0,v.z}; }
    static float ramp(float a,float b,float x) { return glm::smoothstep(a,b,x); }
    // Only a raised focus volume can ask for the extra vertical reach.
    // The normal hip target saturates at 1.225 + 1.405 metres.
    static float overheadLift(float reach,float height) {
        return ramp(0,focusReach,reach)*ramp(2.63f,2.88f,height);
    }
    static float arc(float u) { return 4*u*(1-u); }
    static Action classify(Guard guard,V ball) {
        if (guard==Guard::Up && ball.y>2.18f) return Action::Jump;
        if ((guard==Guard::Left || guard==Guard::Right) && glm::length(flat(ball))>1.49f)
            return Action::Lunge;
        return Action::None;
    }
    static Shoe planted(V ankle,float turn) { return footwork_detail::planted(ankle,turn); }
    static Shoe travel(Shoe a,Shoe b,float u,float lift) {
        Shoe out{glm::mix(a.anchor,b.anchor,u),glm::slerp(a.rot,b.rot,u)};
        out.anchor.y+=lift*arc(u);
        out.roll(.18f*arc(u));
        return out;
    }
    Pose sample(const Rig& rig,Base base) const {
        Pose p;
        p.hip=base.point(V(rig.globals[pelvis][3]));
        for(int i=0;i<2;++i) {
            const auto& foot=rig.globals[legs[i].foot];
            p.feet[i]={base.point(V(foot*glm::vec4(toe,1))),
                       yaw(base.turn)*glm::normalize(glm::quat_cast(glm::mat3(foot)))};
        }
        return p;
    }

    // Use the original skimming step and stance transfer on the approach
    // and on recovery. Lock only through weight bearing. Release before
    // lift-off or when the user reverses faster than this leg can reach.
    bool plant(const Rig& rig,const Match& m,Pose& pose) {
        const auto& p=m.players[0];
        if ((p.motion!=Motion::Move && p.motion!=Motion::SwitchStance) ||
            m.hud.readyGuard()==Guard::Neutral || rig.animator.animIndex<0) {
            supportFoot=-1;
            return false;
        }
        const auto& a=rig.animator;
        const auto duration=rig.asset->clips[a.animIndex].duration;
        const float phase=p.motion==Motion::Move ? a.currentTime/std::max(tick,duration) : m.hud.stanceBlend;
        const auto [foot,u]=footwork_detail::support(p.motion,phase);
        auto& shoe=pose.feet[foot];
        if (foot!=supportFoot) {
            supportFoot=foot;
            const float lead=(.48f-u)*.5f*duration/std::max(.5f,p.rate);
            supportPoint=flat(shoe.anchor+p.velocity*lead);
        }
        const float distance=glm::length(flat(supportPoint-shoe.anchor));
        const float weight=ramp(.06f,.29f,u)*(1-ramp(.71f,.96f,u))*
            (1-ramp(.18f,.34f,distance))*(1-ramp(.012f,.07f,shoe.anchor.y));
        shoe.anchor=glm::mix(shoe.anchor,supportPoint,weight);
        return weight>0;
    }

    // Lock the shoe that actually touches down on the approach. Clip
    // phase alone can point at the other foot during a stance crossfade.
    bool holdApproach(Pose& pose,bool moving) {
        bool held=false;
        for (int i=0;i<2;++i) {
            auto& contact=approachPlant[i];
            auto& shoe=pose.feet[i];
            const float y=footwork_detail::clearance(shoe.anchor,shoe.rot);
            if (!moving || y>.057f) { contact.reset(); continue; }
            if (!contact && y<=.001f) contact=shoe;
            if (!contact) continue;
            const auto shift=flat(contact->anchor-shoe.anchor);
            // A long animated stride can put the uncorrected shoe far
            // ahead even though the planted ankle is still under the hips.
            // Release against actual leg reach, lifting before redirecting.
            const float reach=glm::length(flat(pose.hip-contact->ankle()));
            const float lift=ramp(.45f,.65f,reach);
            shoe.anchor.y+=.053f*lift;
            const float weight=(1-ramp(.001f,.057f,y))*(1-ramp(.05f,1.f,lift));
            shoe.anchor+=shift*weight;
            shoe.rot=glm::slerp(shoe.rot,contact->rot,weight);
            held=true;
        }
        return held;
    }

    // A selected direction can load the legs and bring the back foot
    // underneath the player, but only a committed stroke leaves the court.
    void prepare(Pose& pose,const Match& m,Base base,float dt) {
        const auto guard=m.hud.readyGuard();
        const auto& beat=m.hud.beats[int(guard)];
        const auto action=beat.active ? classify(guard,beat.local) : Action::None;
        if (load<=0) { preparing=guard; extension=0; }
        const float want=action!=Action::None && guard==preparing ? 1-ramp(.213f,.365f,beat.seconds) : 0;
        const float lastLoad=load;
        load+=std::clamp(want-load,-dt*8.f,dt*11.f);
        if (load<=0) return;
        const float stance=m.hud.stanceBlend;
        const float crouch=preparing==Guard::Up ? .792f+.033f*stance : .708f+.050f*stance;
        pose.hip.y=glm::mix(pose.hip.y,crouch,load);
        if (preparing==Guard::Up) {
            // Extend the knees through the high contact window, staying
            // planted until a click. A missed window eases out with load.
            if (beat.active && guard==preparing)
                extension=overheadLift(m.hud.focusOffset.y,beat.local.y)*(1-ramp(.13f,.221f,beat.seconds));
            if (extension>0) pose.hip.y=glm::mix(pose.hip.y,.95f,load*extension);
            return;
        }
        const int lead=preparing==Guard::Right?1:0;
        const float side=lead?1.f:-1.f;
        auto& push=pose.feet[1-lead];
        // In SwitchStance the forward shoe changes halfway through the
        // transfer. Shorten the gather step when it is already in front.
        const float gather=lead?1-stance:stance;
        const V spot=base.point({-.088f*side,0,-.338f-.020f*gather});
        if (lastLoad<.94f || glm::distance(spot,gatherPoint)>.24f) gatherPoint=spot;
        push=travel(push,planted(gatherPoint,base.turn-.22f*side),load,.046f+.033f*gather);
        pose.hip+=rotate(V(0,0,-.135f*load),base.turn);
    }

    // Keep authored body proportions. The planned contact is relative to
    // the end of the existing approach, not the root on the input frame.
    void begin(const Match& m,Action action,V ball,const Pose& start,float until) {
        gait={};
        step={};
        auto& s=step;
        s.action=action;
        s.swing=m.swingId;
        s.from=start;
        s.leadTime=until+tick;
        s.time=-until;
        const auto& p=m.players[0];
        const Base end{m.strikeBase(),p.turn};
        s.endBase=end.position;
        if (action==Action::Jump) {
            s.finish=overheadFinish(p.motion);
            s.lead=s.finish==Finish::Normal && m.hud.stanceBlend<.5f?1:0;
            // A late Q may still be extending. Plan take-off for the
            // locked overhead reach at contact, not the first wind-up tick.
            const float reach=m.hud.focused && m.hud.swingGuard==Guard::Up ? focusReach : m.hud.focusOffset.y;
            const float lift=overheadLift(reach,ball.y);
            s.localHip={std::clamp(ball.x*.30f,-.18f,.18f),
                        std::clamp(ball.y-1.405f,1.125f,1.225f+.17f*lift),
                        std::clamp(ball.z+.555f,-.49f,.055f)};
            s.target=end.point(s.localHip);
            // Keep enough of the wind-up for knee extension even when
            // there is less time to rise before a late contact.
            s.rise=std::min(.70f*s.leadTime,std::max(.55f*s.leadTime,s.leadTime-.076f));
            // The raised guard has already begun extending the legs.
            // Use the remaining time to reach the upper strings in flight.
            s.rise+=lift*std::max(0.f,std::min(.135f,s.leadTime-.0125f)-s.rise);
            const float rise=s.rise;
            // Ballistic motion from the last toe-off. Bound the impulse on
            // a late press rather than teleporting to the planned apex.
            s.speed=std::clamp((s.localHip.y-.986f)/rise+4.905f*rise,.85f,2.10f+1.50f*lift);
            s.landing=std::max(.055f,2*s.speed/9.81f-rise);
            s.localHip.y=.986f+rise*(s.speed-4.905f*rise);
            s.target.y=s.localHip.y;
            const V carry=flat(s.target-start.hip);
            s.plant.hip=s.target+carry*std::min(1.f,.115f/std::max(.001f,glm::length(carry)));
            s.plant.hip.y=.986f;
            for (int i=0;i<2;++i) {
                const float sign=i?1.f:-1.f;
                const auto landing=V(sign*.209f,0,i==s.lead?.181f:-.185f);
                auto& shoe=s.plant.feet[i];
                shoe=planted(s.plant.hip+rotate(landing,end.turn),end.turn-.245f*sign);
                shoe.roll(.49f);
            }
        } else {
            s.lead=m.hud.swingGuard==Guard::Right?1:0;
            const float side=s.lead?1.f:-1.f;
            s.localHip={std::clamp(ball.x*.405f,-.48f,.48f),
                        std::clamp(.69f+(ball.y-1.1f)*.18f,.55f,.77f),
                        std::clamp(ball.z+1.11f,-.48f,-.13f)};
            s.target=end.point(s.localHip);
            s.plant.hip=s.target;
            s.plant.feet[s.lead]=planted(s.target+rotate({side*.216f,0,-.255f},end.turn),end.turn-side*.36f);
        }
    }
    void redirect(const Match& m,float dt) {
        auto& s=step;
        // A direction, dash, assistance or stance change can invalidate
        // the cached approach. Move only unplanted targets, and keep the
        // last 40 ms committed so a last-second reversal cannot pop a foot.
        if (s.time>=-.04f) return;
        V delta=flat(m.strikeBase()-s.endBase);
        delta*=std::min(1.f,dt*4.f/std::max(.001f,glm::length(delta)));
        s.endBase+=delta;
        s.target+=delta;
        s.plant.hip+=delta;
        for (int i=0;i<2;++i)
            if (s.action==Action::Jump || i==s.lead) s.plant.feet[i].anchor+=delta;
    }
    // Take off from the toes, exchange the feet in flight, then roll onto
    // the soles and absorb the landing before handing back to Move/Ready.
    Pose jump(const Pose& raw) const {
        const auto& s=step;
        const float t=s.time, rise=s.rise;
        const float push=ramp(-s.leadTime,-rise,t);
        Pose out=s.from;
        const float u=std::clamp(1+t/s.leadTime,0.f,1.f);
        out.hip=glm::mix(s.from.hip,s.target,u);
        for (auto& shoe:out.feet) shoe.roll(.57f*push);
        if (t< -rise) {
            out.hip.y=footwork_detail::transfer(s.from.hip.y,.986f,0.f,s.speed,t+s.leadTime,s.leadTime-rise);
            return out;
        }
        const float air=t+rise;
        const float flight=ramp(0,s.landing+rise,air);
        if (t>0) out.hip=glm::mix(s.target,s.plant.hip,t/s.landing);
        out.hip.y=.986f+air*(s.speed-4.905f*air);
        for (int i=0;i<2;++i) {
            auto& shoe=out.feet[i];
            shoe=travel(shoe,s.plant.feet[i],flight,i==s.lead?.112f:.056f);
            shoe.anchor.y+=std::max(0.f,out.hip.y-.986f);
            // The rear foot touches first. The other foot completes the
            // same descent while the support knee starts to bend.
            if (i!=s.lead && !s.recoverToDash)
                shoe.anchor.y+=secondTouch*s.speed*ramp(s.landing-.092f,s.landing,t);
        }
        if (t<=s.landing) return out;
        const float after=t-s.landing;
        const float settle=ramp(0,.088f,after);
        out=s.plant;
        out.hip.y=glm::mix(.986f,.733f,settle);
        for(int i=0;i<2;++i) out.feet[i].roll(-.49f*settle);
        // Ordinary landings hand off to the court-space stride planner.
        // This branch only runs when a dash took over during the jump.
        return recover(out,raw,after*1.6f,s.lead,V{},.085f);
    }

    // The clock is shared with the swept volume. It describes one jump,
    // including the rise normally provided by the automatic P2 step.
    static constexpr float airTime=(FocusJump::landing-FocusJump::takeoff)*tick;
    static constexpr float upSpeed=4.905f*airTime;
    static float elevation(const FocusJump& j) {
        return (.25f*upSpeed*airTime)*arc(j.air());
    }
    V jumpHip(const FocusJump& j,Base base,V rest,V lead) const {
        const float t=j.frame;
        const float up=ramp(0,11,t);
        const float down=ramp(FocusJump::landing+10,FocusJump::duration,t);
        auto hip=glm::mix(pushOff.hip,base.point({0,.986f,0}),up);
        hip=glm::mix(hip,rest,down);
        hip.y=glm::mix(hip.y,.716f,j.load())+elevation(j);
        // Match the vertical velocity at the two ends of the ballistic
        // arc, rather than pausing at straight knees before and after it.
        constexpr float push=FocusJump::takeoff-11.f;
        const float a=std::clamp((t-11)/push,0.f,1.f);
        const float b=std::clamp((t-FocusJump::landing)/10,0.f,1.f);
        hip.y-=upSpeed*tick*(push*a*a*(1-a)+10*b*(1-b)*(1-b));
        return hip+lead*ramp(0,.22f,j.air())*(1-ramp(.72f,1,j.air()));
    }
    Pose focusJump(const Match& m,Base base,const Pose& raw,const FocusJump& j,bool impact) {
        if (jumpFrame>j.frame) pushOff=havePose ? previous : raw;
        jumpFrame=j.frame;
        const auto ball=m.strikeTarget();
        V lead{};
        if (ball) {
            lead=rotate({std::clamp(ball->x*.30f,-.20f,.20f),0,
                         std::clamp(ball->z+.54f,-.38f,.10f)},base.turn);
            jumpPreview=base.local(jumpHip(m.strikeJump(),base,raw.hip,lead));
            if (!impact) lead*=m.contact ? 1-ramp(0,.19f,m.players[0].elapsed-m.contact->elapsed)
                                          : m.reachWeight();
        }
        Pose out=pushOff;
        out.hip=jumpHip(j,base,raw.hip,lead);
        const float u=j.air(), after=j.frame-FocusJump::landing;
        const float push=ramp(11,FocusJump::takeoff,j.frame)*(1-ramp(0,10,after));
        const float fold=ramp(0,.43f,u)*(1-ramp(.52f,1,u));
        for (int i=0;i<2;++i) {
            auto& shoe=out.feet[i];
            // Roll on the original toe contacts. Draw the trailing heel
            // higher in flight, then extend both legs before touchdown.
            shoe.anchor.y*=1-ramp(0,11,j.frame);
            shoe.roll(.57f*push);
            const float sign=i?1.f:-1.f;
            Shoe tucked{out.hip+rotate({.205f*sign,i?-.59f:-.735f,i?.45f:.125f},base.turn),
                        yaw(base.turn-.20f*sign)*pitch(i?-1.16f:-.87f)};
            shoe.anchor.y+=elevation(j);
            shoe.anchor=glm::mix(shoe.anchor,tucked.anchor,fold);
            shoe.rot=glm::slerp(shoe.rot,tucked.rot,fold);
            // Stagger the recovery so at least one shoe stays down
            // while the landing is absorbed.
            const float recovery=ramp(i?10.f:5.f,FocusJump::duration-FocusJump::landing,after);
            const float stride=glm::length(flat(raw.feet[i].anchor-shoe.anchor));
            // A small adjustment inherited from the last walking step
            // still needs clearance, even if Q was pressed mid-stride.
            if (stride>.015f) shoe=travel(shoe,raw.feet[i],recovery,
                std::max(.012f,.035f*ramp(.015f,.16f,stride)));
            else shoe.rot=glm::slerp(shoe.rot,raw.feet[i].rot,recovery);
        }
        return out;
    }
    // The gameplay root can already be running back at landing. Lead the
    // blend by a fraction of a stride rather than catching it in one frame.
    static constexpr float release=.335f;
    static Pose recover(Pose pose,const Pose& raw,float elapsed,int first,V velocity,float hurry=0) {
        const float blend=ramp(.018f,release,elapsed);
        pose.hip=glm::mix(pose.hip,raw.hip,blend)+flat(velocity)*(.078f*arc(blend));
        for(int i=0;i<2;++i) {
            const float delay=i==first?.047f-.30f*hurry:.177f-hurry;
            const float u=ramp(delay,delay+.158f,elapsed);
            pose.feet[i]=travel(pose.feet[i],raw.feet[i],u,.062f);
            pose.feet[i].anchor+=flat(velocity)*(.046f*arc(u));
        }
        return pose;
    }
    Pose lunge(const Pose& raw) const {
        const auto& s=step;
        const float t=s.time;
        // Absorb the final few millimetres of the reach before changing
        // direction. The contact posture remains the original lunge.
        const float shift=ramp(-s.leadTime,0,t)*ramp(-s.leadTime,.012f,0);
        const float plant=ramp(-s.leadTime,-.019f,t);
        Pose out;
        out.hip=glm::mix(s.from.hip,s.target,shift);
        out.hip.y-=.048f*arc(shift);
        out.feet[s.lead]=travel(s.from.feet[s.lead],s.plant.feet[s.lead],plant,.122f);
        auto& push=out.feet[1-s.lead];
        if (s.recoverToDash) {
            push=raw.feet[1-s.lead];
            out.hip=glm::mix(out.hip,raw.hip,ramp(0,.263f,t));
            out.feet[s.lead]=travel(out.feet[s.lead],raw.feet[s.lead],ramp(.015f,.238f,t),.095f);
            return out;
        }
        push=s.from.feet[1-s.lead];
        push.roll(.70f*ramp(-s.leadTime,-.014f,t));
        return out;
    }

    // Distances include the court clamp. Use world-space plants so the
    // accelerating root passes over each foot instead of dragging it.
    Pose dashPose(const Dash& d,const Pose& raw,Base base,float t) const {
        const auto& start=dashStart;
        Pose out=start;
        const auto foot=[&](V at,float x,float z,float angle) {
            return planted(at+rotate({x,0,z},dashTurn),dashTurn+angle);
        };
        // Finish horizontal travel before the sole touches. The same
        // clearance and toe-off profile is used for both chasse steps.
        const auto swingFoot=[t](Shoe from,Shoe to,float a,float b,float lift) {
            const float phase=(t-a)/(b-a);
            const float u=footwork_detail::stride(phase);
            const float height=footwork_detail::clearanceArc(phase);
            Shoe shoe{glm::mix(from.anchor,to.anchor,u),glm::slerp(from.rot,to.rot,u)};
            shoe.anchor.y+=lift*height;
            shoe.roll(.18f*height);
            return shoe;
        };
        const V travelDir=rotate(flat(d.end-d.start),-dashTurn);
        const float load=ramp(0,.23f,t);
        const float settle=ramp(.76f,1,t);
        V offset=start.hip-d.start;
        if (!d.high) {
            const float strength=ramp(0,.8f,glm::length(travelDir));
            // Keep a racket-foot lunge to the front. For a wide left
            // intercept open on the outside foot so the knees never cross.
            const int lead=travelDir.x<-.35f*std::abs(travelDir.z)?0:1;
            const int trail=1-lead;
            const float side=lead?1.f:-1.f;
            const float angle=std::atan2(-travelDir.x,std::max(.001f,-travelDir.z));
            const float reach=ramp(.23f,.69f,t)*strength;
            offset=glm::mix(offset,V(.026f*side,.703f,.067f),load)
                   +rotate(V(.066f*side,-.107f,-.17f),angle*.58f)*reach;
            auto front=planted(d.end+rotate({.204f*side,0,-.36f},dashTurn+angle*.38f),
                               dashTurn+angle*.75f-.10f*side);
            auto back=planted(d.end+rotate({-.215f*side,0,.215f+.24f*strength},dashTurn+angle*.33f),
                              dashTurn+angle*.34f+.50f*side);
            auto push=start.feet[trail];
            push.anchor.y*=1-ramp(0,.13f,t);
            push.roll(.65f*ramp(.07f,.28f,t));
            back.roll(.46f*strength);
            const float peel=returnDash?.055f:.14f;
            out.feet[trail]=swingFoot(push,back,peel,.66f,.075f);
            // Rock the sole down around a fixed heel on arrival.
            constexpr V rear{0,0,.262f};
            const V heel=front.anchor+front.rot*rear;
            front.roll(-.22f*ramp(.31f,.60f,t)*(1-ramp(.68f,.75f,t)));
            front.anchor=heel-front.rot*rear;
            out.feet[lead]=swingFoot(start.feet[lead],front,0,.73f,.134f);
            // During a follow-through crossfade, aim for the settled
            // guard instead of chasing its moving ankles.
            auto finish=raw;
            if (returnDash) {
                finish.feet[0]=foot(d.end,-.271f,.215f,.559f);
                finish.feet[1]=foot(d.end,.257f,-.268f,-.122f);
            }
            out.feet[trail]=swingFoot(out.feet[trail],finish.feet[trail],.655f,.97f,.055f);
            out.feet[lead]=swingFoot(out.feet[lead],finish.feet[lead],.81f,1,.04f);
        } else {
            // Open with the outside foot on a diagonal retreat so the
            // chasse never crosses the supporting leg. Keep this choice
            // in the take-off frame even as the shoulders track the cork.
            const int lead=travelDir.x<-.03f ? 0 : 1;
            const int trail=1-lead;
            const float side=lead ? 1.f : -1.f;
            const V middle=glm::mix(d.start,d.end,.52f);
            const auto open=foot(middle,side*.142f,.105f,-side*.78f);
            const auto close=foot(middle,-side*.132f,-.112f,side*.06f);
            const float spring=arc(ramp(.13f,.51f,t))+arc(ramp(.51f,.88f,t));
            offset=glm::mix(offset,V(side*.028f,.803f,.045f),load)
                   +V(side*.025f,.088f,0)*spring;
            auto finish=raw;
            if (returnDash) {
                finish.feet[0]=foot(d.end,-.236f,-.225f,-.105f);
                finish.feet[1]=foot(d.end,.236f,.275f,-.96f);
            } else for (auto& shoe:finish.feet) shoe.anchor+=d.end-base.position;
            out.feet[lead]=swingFoot(start.feet[lead],open,0,.35f,.09f);
            out.feet[trail]=swingFoot(start.feet[trail],close,.15f,.49f,.075f);
            out.feet[lead]=swingFoot(out.feet[lead],finish.feet[lead],.51f,.86f,.10f);
            out.feet[trail]=swingFoot(out.feet[trail],finish.feet[trail],.57f,1,.082f);
        }
        out.hip=glm::mix(base.position+offset,raw.hip,settle);
        return out;
    }

    void solve(Rig& rig,Base base,Pose& pose,float dt) {
        V hip=base.local(pose.hip);
        const V current=V(rig.globals[pelvis][3]);
        // After a reversal a fully extended leg can regain its reach in
        // one sample. Let the hips come back up through the next stride.
        const bool stepping=gait.active && gait.elapsed>.20f && havePose;
        if (stepping || walk.active || recovery.landed()) hip.y=std::min(hip.y,previous.hip.y+1.65f*dt);
        // Intersect the two reachable leg spheres before knee IK. When a
        // manual reversal takes a foot beyond reach, release that anchor.
        for(int i=0;i<2;++i) {
            const auto& leg=legs[i];
            auto& shoe=pose.feet[i];
            const V joint=V(rig.globals[leg.thigh][3])-current;
            const V separation=flat(base.point(hip+joint)-shoe.ankle());
            const float dist=glm::length(separation);
            // On a reverse dash the trailing shoe can be travelling
            // away from a committed lunge. Shorten that step first.
            float rise=.39f;
            if ((gait.active && !gait.strides.active) || (!recovery.active() && (dashFrame>=0 || step.recoverToDash))) {
                // Keep the original contact even on an extreme reach.
                // Blend the knee-height floor in as the rear foot unloads.
                const float correction=gait.active ? ramp(0,.092f,gait.elapsed) : 1.f;
                const float floor=stepping?std::max(.728f,previous.hip.y-1.8f*dt):.728f;
                const float minRise=std::min(hip.y,floor)+joint.y-shoe.ankle().y;
                rise=glm::mix(rise,std::max(rise,minRise),correction);
            }
            const float maxStride=std::sqrt(std::max(0.f,leg.reach*leg.reach-rise*rise));
            if (dist>maxStride) {
                shoe.anchor+=separation*(1-maxStride/dist);
                // A forced release must not pull the foot back to its old
                // anchor when the player reverses or the heel rises.
                if (gait.active && (!gait.moving || gait.next!=i))
                    gait.feet[i].anchor=flat(shoe.anchor);
            }
            const float horizontal=std::min(dist,maxStride);
            hip.y=std::min(hip.y,shoe.ankle().y-joint.y+
                std::sqrt(std::max(0.f,leg.reach*leg.reach-horizontal*horizontal)));
        }
        rig.pose[pelvis].translation+=hip-current;
        pose.hip=base.point(hip);
        Animation::RefreshGlobals(rig);
        for(int i=0;i<2;++i) {
            const auto& leg=legs[i];
            const auto& shoe=pose.feet[i];
            const Q desired=yaw(-base.turn)*shoe.rot;
            engine::TwoBoneIK chain{leg.thigh,leg.shin,leg.foot};
            chain.target=base.local(shoe.ankle());
            chain.pole=V(rig.globals[leg.thigh][3])+desired*V(0,0,-1);
            Animation::SolveChain(rig,chain,glm::mat4(1));
            auto parent=glm::normalize(glm::quat_cast(glm::mat3(rig.globals[leg.shin])));
            rig.pose[leg.foot].rotation=glm::normalize(glm::inverse(parent)*desired);
        }
        Animation::RefreshGlobals(rig);
    }
public:
    void bind(const Rig& rig) {
        const auto& a=*rig.asset;
        legs[0]={a.FindNode("LeftUpperLeg"),a.FindNode("LeftLowerLeg"),a.FindNode("LeftFoot")};
        legs[1]={a.FindNode("RightUpperLeg"),a.FindNode("RightLowerLeg"),a.FindNode("RightFoot")};
        for (auto& leg:legs) {
            if (!a.Valid(leg.thigh) || !a.Valid(leg.shin) || !a.Valid(leg.foot)) return;
            leg.reach=glm::length(rig.pose[leg.shin].translation)+glm::length(rig.pose[leg.foot].translation)-.007f;
        }
        pelvis=a.FindNode("Hips");
        spine=a.FindNode("Spine");
    }
    void reset() {
        running={};
        step={}; gait={}; walk={}; handoff={}; recovery={}; approachPlant={}; havePose=false; load=0; supportFoot=-1; jumpFrame=FocusJump::duration;
        dashFrame=-1; returnDash=false; dashLoad=dashRecovery=lean=0;
    }
    std::optional<V> previewCork() const {
        return recovery.loading()?recovery.anticipated:std::nullopt;
    }
    std::optional<footwork_detail::StrokeApproach> approach(const Match& m) const {
        if (step.swing!=m.swingId || !m.hud.windingUp() || m.contact) return {};
        return step.approach;
    }
    void preview(Rig& rig) const {
        const bool manual=jumpFrame<FocusJump::duration;
        if (!manual && step.action==Action::None && !recovery.loading()) return;
        const V target=manual?jumpPreview:recovery.loading()?recovery.previewHip:step.localHip;
        rig.pose[pelvis].translation+=target-V(rig.globals[pelvis][3]);
        Animation::RefreshGlobals(rig);
    }
    void modify(Rig& rig,const Match& m,bool impact) {
        if (pelvis<0) return;
        const auto& p=m.players[0];
        const auto& jumpState=impact ? m.contact->jump : m.hud.jump;
        const unsigned now=impact?m.contact->step:m.simulationStep;
        const auto& dash=p.dash;
        const Base base=impact?Base{m.contact->base,m.contact->turn}:Base{p.pos,p.turn};
        const bool feed=m.hud.phase==Phase::Feeding;
        const bool newFeed=feed && (!feeding || m.players[1].elapsed<feederTime);
        if (now<lastStep || (havePose && (m.hud.feed!=lastFeed || newFeed ||
            glm::distance(base.position,lastBase)>.55f))) reset();
        lastFeed=m.hud.feed;
        feeding=feed;
        feederTime=m.players[1].elapsed;
        const float dt=havePose?(now-lastStep)*tick:tick;
        const bool afterContact=havePose && m.contact && m.contact->step==lastStep && now>lastStep;
        lastStep=now;
        Pose out=sample(rig,base);
        // Q and a follow-up swing can start before the last footfall.
        // Keep that plant until a new leg action actually takes ownership.
        if (gait.active && (jumpState.active() || dash.active() ||
            glm::distance(base.position,lastBase)>.55f)) gait={};
        const bool overhead=m.contact ? footwork_detail::forehandOverhead(m.contact->motion) &&
            (m.lastShot==Shot::Smash || m.lastShot==Shot::Clear) : footwork_detail::forehandOverhead(p.motion) && !m.hud.swingPrecision;
        // A second input during the outgoing flight can start a whiff.
        // It must not reset the contacts of the previous landing.
        const bool incoming=m.hud.receiver==0 && m.hud.phase==Phase::Rally;
        const bool startDash=dash.active() && (dashFrame<0 || dash.frame<dashFrame);
        if (startDash) returnDash=recovery.active() || (m.contact && (overhead || dash.high));
        const bool newAction=(recovery.swing!=m.swingId && incoming) || startDash ||
            (jumpState.active() && jumpState.frame<FocusJump::landing) ||
            (recovery.loading() && !p.striking());
        if (recovery.active() && (newAction || (recovery.settled() && (m.hud.phase==Phase::Feeding ||
            p.motion==Motion::Move || p.motion==Motion::SwitchStance)))) {
            recovery={};
        }
        const bool outgoing=m.hud.phase==Phase::Rally && m.hud.receiver==1;
        const bool returning=outgoing && p.motion==Motion::Move;
        // An empty-court swing has no contact step to take over the legs.
        // Keep the planted shoe in court space instead of sliding both
        // feet with the standing stroke while the player keeps running.
        const bool freeSwing=isDirect(p.motion) && !m.contact &&
            (m.hud.phase==Phase::Practice || m.hud.recoveryTotal>0);
        const bool walking=havePose && !recovery.active() && !gait.active && !dash.active() && !jumpState.active() &&
            !impact && (freeSwing || (!p.striking() && !m.hud.swinging) || (outgoing && !m.contact)) && step.action==Action::None &&
            dashFrame<0 && dashRecovery<=0 && !(returning && m.contact && !overhead) &&
            (p.motion==Motion::Move || walk.active || glm::length(flat(base.position-lastBase))>.0001f);
        if (!walking && walk.active) {
            handoff={previous,lastBase,.084f};
            walk.active=false;
        }
        if (walking || impact) handoff.remaining=0;
        handoff.remaining=std::max(0.f,handoff.remaining-dt);
        float carry=ramp(0,.084f,handoff.remaining);
        if (carry>0 && p.striking())
            carry*=ramp(0,.046f,(m.strokeMarker()-p.elapsed)/std::max(.001f,p.rate));
        bool adjust=!walking && !recovery.active() && !gait.active && plant(rig,m,out);
        if (jumpState.active() || (step.action!=Action::None && step.swing!=m.swingId)) step={};
        if (!jumpState.active()) jumpFrame=FocusJump::duration;
        if (step.action!=Action::None) {
            step.time+=dt;
            if (impact) {
                step.time=0;
                step.takeoff=step.plant.hip;
                step.hitHip=step.target;
                // Joining a second button changes the finish, not the flight.
                step.finish=overheadFinish(m.contact->motion);
            }
            redirect(m,dt);
            if (step.time>=step.landing+release) step={};
        } else if (!jumpState.active() && !m.contact && m.hud.windingUp()) {
            auto ball=m.strikeTarget();
            const auto preview=ball ? std::nullopt : footwork_detail::focusApproach(m);
            if (preview) ball=preview->cork;
            const auto action=ball ? classify(m.hud.swingGuard,*ball) : Action::None;
            const float marker=preview ? preview->marker : m.strokeMarker();
            const float until=(marker-p.elapsed)/std::max(.001f,p.rate);
            if (action!=Action::None && until>footwork_detail::StrokeApproach::stepLead) {
                begin(m,action,*ball,havePose?previous:out,until);
                step.approach=preview;
            }
        }
        if (step.action!=Action::None && recovery.loading()) recovery={};
        const bool driving=overhead && step.action==Action::None && !jumpState.active() &&
            !dash.active() && dashRecovery<=0 && p.striking() && !gait.active &&
            (impact || (incoming && !m.contact && (m.hud.windingUp() || recovery.loading())));
        const bool leavingDash=dashFrame>=0 && !dash.active();
        float tilt=0;
        if (jumpState.active()) {
            dashFrame=-1;
            dashRecovery=0;
            load=0;
            supportFoot=-1;
            out=focusJump(m,base,out,jumpState,impact);
            if (overhead && m.contact && !recovery.landed()) {
                const float flight=FocusJump::landing-m.contact->jump.frame;
                const float left=FocusJump::landing-jumpState.frame;
                const float phase=1-ramp(0,std::max(1.f,flight),left);
                const auto target=footwork_detail::OverheadSteps::landingTarget(base,base.point({.036f,.986f,-.046f}));
                for (int i=0;i<2;++i) {
                    auto& shoe=out.feet[i];
                    const auto& to=target.feet[i];
                    shoe.anchor+=flat(to.anchor-shoe.anchor)*phase;
                    if (i) shoe.anchor.y+=upSpeed*secondTouch*(1-ramp(0,19,left));
                    shoe.rot=glm::slerp(shoe.rot,to.rot,phase);
                }
                if (left<=0) recovery.receive(target,m,base,upSpeed,-left*tick-dt);
            }
            adjust=true;
        } else if (dash.active()) {
            if (startDash) {
                dashStart=havePose?previous:out;
                dashTurn=base.turn;
            }
            dashVelocity=p.velocity;
            dashFrame=dash.frame;
            dashRecovery=0;
            supportFoot=-1;
            load=0;
            const float t=std::max(0.f,dash.phase()-float(m.simulationStep-now)/dash.duration());
            out=dashPose(dash,out,base,t);
            if (auto ball=m.strikeTarget(); ball && step.action==Action::None) {
                const float effort=m.contact?1-ramp(0,.16f,p.elapsed-m.contact->elapsed):m.reachWeight();
                const auto shift=V(.13f*ball->x,0,std::clamp(ball->z+1.f,-.17f,0.f));
                out.hip+=rotate(shift,base.turn)*(effort*ramp(0,.15f,t)*(1-ramp(.76f,1,t)));
            }
            if (!p.striking() && step.action==Action::None)
                tilt=(dash.high?.092f:-.143f)*ramp(0,.31f,t)*(1-ramp(.70f,1,t));
            adjust=true;
        } else if (dashFrame>=0 || dashRecovery>0) {
            // Q stops the simulation immediately. Let the raised foot
            // finish its arc and the hips settle under the close-up.
            if (dashFrame>=0 && dash.frame<0 && m.hud.focused) {
                dashStart=previous;
                dashRecovery=release;
            }
            dashFrame=-1;
            if (dashRecovery>0) {
                dashRecovery=std::max(0.f,dashRecovery-dt*1.8f);
                const int first=dashStart.feet[1].anchor.y>dashStart.feet[0].anchor.y?1:0;
                out=recover(dashStart,out,release-dashRecovery,first,p.velocity,.08f);
                const float u=std::min(1.f,(release-dashRecovery)/.18f);
                out.hip+=dashVelocity*(.1f*u*(1-u)*(1-u));
                adjust=true;
            }
        } else if (driving) {
            load=0;
            gait={};
            out=recovery.drive(m,base,havePose?previous:out,lastBase,dt,impact);
            adjust=true;
        } else if (!recovery.active() && (!m.hud.swinging || walking || freeSwing) && step.action==Action::None && !gait.active) {
            if (walking) {
                supportFoot=-1;
                out=walk.walk(out,previous,base,lastBase,m.hud.stanceBlend,dt);
                adjust=true;
            }
            if (freeSwing) load=0;
            else prepare(out,m,base,dt);
            adjust|=load>0;
        } else load=0;
        if (startDash) dashLoad=0;
        // Arrive low enough to push off again. Keep the knee compression
        // through frame 60, even when the next render skips the plant.
        // If Shift is released late, finish extending over several ticks.
        const float loadTarget=!p.striking() && dash.chain ? .078f*ramp(.74f,1.f,dash.phase()) : 0.f;
        dashLoad+=std::clamp(loadTarget-dashLoad,-dt*1.28f,dt*1.28f);
        if (dashLoad>0 && !impact && !jumpState.active() && step.action==Action::None) {
            out.hip.y-=dashLoad;
            adjust=true;
        }
        if (returnDash && !dash.active()) {
            if (dash.frame<0 || p.motion!=(dash.high?Motion::ReadyHigh:Motion::ReadyLow) || walking ||
                jumpState.active() || glm::length(flat(base.position-lastBase))>.0001f) returnDash=false;
            else {
                for (int i=0;i<2;++i) out.feet[i]=previous.feet[i];
                adjust=true;
            }
        }
        if (step.action!=Action::None) {
            // Keep the same recovery curve when Shift ends mid-stroke.
            // While still airborne the landing can follow the run back.
            step.recoverToDash|=dash.active();
            if (overhead && m.contact && step.action==Action::Jump) step.recoverToDash=false;
            if (step.action==Action::Jump && step.time>0 && overhead && m.contact && !step.recoverToDash) {
                const float u=ramp(.0f,.95f,step.time/step.landing);
                // Project to touchdown, not the end of a display frame.
                const V moving=dt>0 ? flat(base.position-lastBase)/dt : V{};
                const float extra=std::max(0.f,step.time-step.landing);
                const V aim=rotate({.016f,.986f,-.044f},base.turn);
                step.momentum=glm::mix(step.momentum,moving,1-std::exp(-dt*33.f));
                const V centre=base.position+aim+step.momentum*.045f-moving*extra;
                const V advance=flat(base.position-m.contact->base);
                const V shift=glm::mix(advance,flat(centre-step.takeoff),u);
                step.target=step.hitHip+shift;
                step.plant=footwork_detail::OverheadSteps::landingTarget(base,step.takeoff+shift);
            } else if (step.action==Action::Jump && step.time>0 && step.time<=step.landing+dt) {
                // A normal return can begin before touchdown. Keep the
                // flight inertial unless a dash or manual run outruns it.
                const float travel=glm::length(flat(base.position-step.endBase));
                const float chase=step.recoverToDash ? 1.f : ramp(.32f,.49f,travel);
                const auto displacement=(base.position-lastBase)*chase;
                step.target+=displacement;
                step.plant.hip+=displacement;
                for (auto& shoe:step.plant.feet) shoe.anchor+=displacement;
            }
            const bool airborne=step.action==Action::Jump;
            if (!step.recoverToDash && step.time>=step.landing-(airborne && overhead?.001f:0.f)) {
                const Pose contacts=airborne ? step.plant : lunge(out);
                const float offset=step.time-step.landing-dt;
                if (airborne && overhead && m.contact) {
                    recovery.receive(contacts,m,base,step.speed,offset);
                } else {
                    startReturn(contacts,base,airborne?step.lead:1-step.lead,airborne?step.speed:0);
                    gait.elapsed=offset;
                }
                step={};
            } else out=airborne?jump(out):lunge(out);
            adjust=true;
        }
        if (recovery.active() && !driving && !recovery.loading()) {
            out=recovery.advance(base,lastBase,m,dt);
            adjust=true;
        }
        // Only a confirmed grounded overhead gets a follow step. Never
        // start a second jump or move the impact pose to catch a late ball.
        if (afterContact && !recovery.active() && !gait.active && step.action==Action::None && !dash.active() &&
            !jumpState.active() && dashRecovery<=0 && m.contact->swing==m.swingId &&
            overheadFinish(m.contact->motion)!=Finish::Normal && m.contact->cork.y>1.80f &&
            base.local(m.contact->cork).z<0 && base.local(lastBase).z>-1.5f*dt &&
            previous.feet[0].anchor.y<.025f &&
            base.local(previous.feet[1].ankle()).z>base.local(previous.feet[0].ankle()).z-.10f) {
            startReturn(previous,{lastBase,base.turn},1,0);
            gait.feet[1]=previous.feet[1];
            gait.swing=m.swingId;
            gait.finish=overheadFinish(m.contact->motion);
            gait.lift=0;
        }
        // Short contacts and a dash that outlasts the swing can both
        // resume a run without a lunge. Keep the shoe already in flight.
        if (!recovery.active() && !walking && !gait.active && step.action==Action::None && havePose && !impact && m.contact &&
            ((isDirect(p.motion) && p.striking()) || returning) && !dash.active() && !jumpState.active() &&
            dashRecovery<=0 && glm::length(base.position-lastBase)>.001f) {
            const auto travel=base.position-lastBase;
            const auto between=previous.feet[1].anchor-previous.feet[0].anchor;
            const int next=std::abs(between.y)>.01f ? int(between.y>0) : int(glm::dot(between,travel)<0);
            startReturn(previous,{lastBase,base.turn},next,0);
            gait.feet[next]=previous.feet[next];
            gait.swing=m.swingId;
            gait.count=2; // start in the normal running cadence
            gait.lift=0;
        }
        if (gait.active) {
            out=returnSteps(out,base,m,dt);
            adjust=true;
        }
        adjust|=holdApproach(out,!walking && !recovery.active() && p.motion==Motion::Move && !gait.active && !dash.active() &&
            dashRecovery<=0 && !jumpState.active() && step.action==Action::None);
        if (carry>0 && p.striking() && !recovery.active() && !gait.active && step.action==Action::None &&
            !dash.active() && !jumpState.active() && !leavingDash && dashRecovery<=0) {
            const auto& from=handoff.from;
            out.hip=glm::mix(out.hip,from.hip+(base.position-handoff.base),carry);
            // Finish the raised shoe first. Share the short horizontal
            // crossfade but never add a second hop to a grounded stroke.
            const int first=from.feet[1].anchor.y>from.feet[0].anchor.y?1:0;
            const float u=1-carry;
            for (int i=0;i<2;++i) {
                const auto dist=glm::distance(from.feet[i].anchor,out.feet[i].anchor);
                const auto target=out.feet[i];
                const float phase=i==first ? std::min(1.f,u*2) : std::max(0.f,u*2-1);
                const float lift=footwork_detail::clearanceArc(phase)*ramp(.005f,.20f,dist)*
                    (1-ramp(.002f,.023f,from.feet[i].anchor.y));
                Shoe shoe{glm::mix(from.feet[i].anchor,target.anchor,u),
                          glm::slerp(from.feet[i].rot,target.rot,u)};
                shoe.anchor.y=glm::mix(from.feet[i].anchor.y,target.anchor.y,phase)+.023f*lift;
                shoe.roll(.13f*lift);
                out.feet[i]=shoe;
            }
            adjust=true;
        }
        const auto travel=havePose ? base.position-lastBase : V{};
        lastBase=base.position;
        // A crossfade between a planted and a rolled foot can sink the
        // sole even when both source clips have correct ground contacts.
        if (adjust || leavingDash || (m.hud.readyGuard()!=Guard::Neutral && !p.striking())) {
            for (int i=0;i<2;++i) {
                auto& shoe=out.feet[i];
                // During recovery the next skimming step can already be
                // underway. Keep the transition within a swing-foot speed
                // budget, skipping discontinuities such as a practice reset.
                if (havePose && !walking && !recovery.active() && !gait.active && (!p.striking() || dashFrame>=0 || leavingDash || step.recoverToDash) && dt>0) {
                    const auto delta=flat(shoe.anchor-previous.feet[i].anchor);
                    const float dist=glm::length(delta);
                    if (dist>9.f*dt) {
                        shoe.anchor-=delta*(1-9.f*dt/dist);
                        // An early contact during a dash can consume the
                        // lunge clock before the lead leg reaches its mark.
                        // Keep that foot in flight for the remaining travel.
                        if (step.action==Action::Lunge && step.recoverToDash && i==step.lead) {
                            const float lift=std::min(previous.feet[i].anchor.y,.4f*(dist-9.f*dt));
                            shoe.anchor.y=std::max(shoe.anchor.y,lift);
                        }
                        adjust=true;
                    }
                }
                const float height=footwork_detail::clearance(shoe.anchor,shoe.rot);
                if (height<-.0001f) {shoe.anchor.y-=height;adjust=true;}
            }
        }
        // Drive the chest independently of the leg IK, yielding to the
        // authored stroke before its contact frame.
        lean+=std::clamp(tilt-lean,-dt*3.f,dt*3.f);
        if (impact) lean=0;
        if (spine>=0 && lean!=0) {
            auto& rotation=rig.pose[spine].rotation;
            const auto parent=glm::normalize(glm::quat_cast(glm::mat3(rig.globals[pelvis])));
            rotation=glm::normalize(glm::inverse(parent)*pitch(lean)*parent*rotation);
            adjust=true;
        }
        if (impact) running={};
        else running.advance(out,base,travel,m.hud.stanceBlend,m.hud.readyGuard(),dt,
            !p.striking() && !jumpState.active() && !m.hud.focused,
            m.hud.phase==Phase::Rally || m.hud.phase==Phase::Feeding);
        // The hip follows the forward leg before leg IK. A directional
        // guard uses the same stride for its opposing shoulder turn.
        const float weight=walk.blend*(walk.active ? (p.striking() && !freeSwing ? 0.f : 1.f) : carry);
        if (weight>0 && spine>=0) {
            auto& root=rig.pose[pelvis].rotation;
            auto& back=rig.pose[spine].rotation;
            const auto guard=root*back;
            const auto bank=glm::angleAxis(walk.bank,V(0,0,1));
            const float neutral=walk.twist*(1-running.weight);
            const float hip=walk.pelvis+running.facing.hips.offset(walk.pelvis)
                            -.135f*neutral-.116f*running.drive*running.weight;
            const auto turn=bank*yaw(walk.chest+.102f*neutral)*pitch(walk.lean);
            root=glm::slerp(root,yaw(hip),weight);
            const float torso=freeSwing ? 1-ramp(0,.084f,rig.animator.currentTime) : 1;
            back=glm::normalize(glm::inverse(root)*glm::slerp(Q(1,0,0,0),turn,weight*torso)*guard);
            Animation::RefreshGlobals(rig);
        }
        if (recovery.square>0 && spine>=0) {
            auto& root=rig.pose[pelvis].rotation;
            auto& back=rig.pose[spine].rotation;
            const auto guard=root*back;
            root=glm::slerp(root,yaw(.145f),recovery.square);
            back=glm::normalize(glm::inverse(root)*guard);
            Animation::RefreshGlobals(rig);
        }
        if (adjust) solve(rig,base,out,dt);
        previous=out;
        havePose=true;
    }
    const stroke::RunningGuard& runningGuard() const { return running; }
};

} // namespace badminton

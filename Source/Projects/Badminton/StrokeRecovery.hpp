#pragma once
#include "StrokeLocomotion.hpp"

namespace badminton::footwork_detail {

// Cubic height in metres with endpoint velocities in metres per second.
// The same ballistic speed arrives at toe-off and returns at landing.
inline float transfer(float from,float to,float startSpeed,float endSpeed,float t,float duration) {
    const float u=std::clamp(t/duration,0.f,1.f);
    return glm::mix(from,to,u*u*(3-2*u))+
        duration*u*(1-u)*((1-u)*startSpeed-u*endSpeed);
}

inline bool forehandOverhead(Motion motion) {
    return motion==Motion::HighUpClear || motion==Motion::HighUpSmash || motion==Motion::LowUpClear;
}

// Right-handed overhead footwork. All clocks here are presentation clocks.
// A successful return starts only from Match's actual contact receipt.
class OverheadSteps {
    enum class Phase { Idle, Drive, Follow, Landing, Return, Ready };
    Phase phase=Phase::Idle;
    bool smash=false;
    Pose start{}, landing{};
    float time=0, speed=0, roll=0, split=0;
    V origin{}, velocity{}, supportHip{};
    Locomotion strides;

    static float ramp(float a,float b,float t) { return glm::smoothstep(a,b,t); }

    // A forehand finishes square to the net, with a slight right lead.
    // Do not blend back into the half-metre left lead of the wind-up.
    Pose ready(Base base,float high) const {
        Pose result;
        result.hip=base.point({.026f,glm::mix(.759f,.867f,high),.016f});
        const float lead=glm::mix(.122f,.081f,high);
        result.feet[0]=planted(base.point({-.253f,0,lead}),base.turn+.33f);
        result.feet[1]=planted(base.point({ .253f,0,-lead}),base.turn-.16f);
        return result;
    }

    Pose follow(Base base) const {
        // Ground stroke. Drive through the back toe, pass the left ankle,
        // then set the right foot down ahead of the left. A late hit still
        // gets this transfer even when there was no time for a jump.
        const float t=std::clamp(time/(smash?.161f:.178f),0.f,1.f);
        Pose out=start;
        const float depth=glm::mix(rotate(start.feet[0].ankle()-origin,-base.turn).z,-.135f,
            ramp(.002f,.026f,start.feet[0].anchor.y));
        const float z=std::clamp(depth-(smash?.386f:.340f),-.555f,-.217f);
        auto to=planted(base.point({.218f,0,z}),base.turn-.16f);
        // Commit the final centimetres before contact even if the return
        // to centre has already begun under this ground stroke.
        const V motion=flat(base.position-origin);
        to.anchor-=motion*ramp(.6f,.9f,t);
        const float u=stride(t);
        auto& right=out.feet[1];
        right={glm::mix(right.anchor,to.anchor,u),glm::slerp(right.rot,to.rot,u)};
        right.anchor.y+=.099f*clearanceArc(t);
        right.roll(.31f*clearanceArc(t));
        auto& left=out.feet[0];
        const float plant=ramp(0,.48f,t);
        auto level=glm::normalize(Q(left.rot.w,0,left.rot.y,0));
        left.rot=glm::slerp(left.rot,level,plant);
        left.anchor.y*=1-plant;
        left.anchor.y+=.027f*ramp(.001f,.026f,start.feet[0].anchor.y)*clearanceArc(t/.48f);
        const float swing=ramp(.002f,.026f,start.feet[0].anchor.y);
        const V adjust=flat(base.point({-.197f,0,-.135f})-start.feet[0].ankle());
        left.anchor+=(adjust-motion)*swing*ramp(0,.35f,t);
        out.hip=glm::mix(start.hip,base.point({.05f,.852f,.46f*z}),ramp(0,1,t));
        return out;
    }

public:
    unsigned swing=0;
    bool active() const { return phase!=Phase::Idle; }
    bool loading() const { return phase==Phase::Drive; }
    bool landed() const { return phase==Phase::Landing || phase==Phase::Return || phase==Phase::Ready; }
    bool settled() const { return phase==Phase::Ready; }
    float square=0;
    V previewHip{};

    // Estimate load during an off-cue overhead without asking gameplay
    // for a wider hit zone. The actual cork wins as soon as it is known.
    std::optional<V> anticipated;
    static std::optional<V> estimate(const Match& m,Base base) {
        if (auto aim=m.strikeTarget()) return aim;
        const auto& h=m.hud;
        if (!h.pathNext || h.receiver!=0 || !h.windingUp()) return {};
        const auto& p=m.players[0];
        const float remaining=std::max(0.f,m.strokeMarker()-p.elapsed);
        const auto start=h.pathNext-1+std::lround(remaining/std::max(tick*p.rate,.0001f));
        // An early swing may still be waiting for the descending cork.
        // Preview only. Match remains the sole source of impact receipts.
        const auto zone=reachZone(Guard::Up,h.zoneOffset());
        for (size_t i=start;i<h.trajectory.size() && i<=start+16;++i) {
            const V point=base.local(h.trajectory[i]);
            if (zone.contains(point)) return point;
        }
        return {};
    }

    static V driveHip(V ball) {
        // Fit the high or far edge of the overhead reach to the torso,
        // before the original shoulder, elbow and racket solve. For a
        // far forward interception the last step has to go forward, too.
        const float rise=ramp(2.05f,2.58f,ball.y);
        const float depth=ramp(.65f,1.45f,-ball.z);
        return {std::clamp(.24f*ball.x,-.13f,.15f),.90f+.162f*rise,
                -.083f-.249f*depth-.051f*rise};
    }

    static float withdrawal(const Match& m) {
        return m.hud.windingUp()?1.f:1-ramp(0,.158f,m.hud.recoveryTotal-m.hud.recoveryLeft);
    }

    Pose drive(const Match& m,Base base,Pose last,V lastBase,float dt,bool impact) {
        const auto& p=m.players[0];
        if (!loading()) {
            *this={};
            swing=m.swingId;
            phase=Phase::Drive;
            start=last;
            previewHip=driveHip({.15f,2.14f,-.59f});
        }
        smash=p.motion==Motion::HighUpSmash;
        const float high=m.hud.stanceBlend;
        const auto delta=flat(base.position-lastBase);
        if (dt>0) velocity=glm::mix(velocity,delta/dt,1-std::exp(-dt*32.f));
        if (strides.active || glm::length(delta)>.0001f)
            start=strides.walk(ready(base,high),last,base,lastBase,high,dt);
        const float mark=std::max(tick,m.strokeMarker());
        const float u=impact?1.f:ramp(.04f,1,p.elapsed/mark)*withdrawal(m);
        Pose out=start;
        // A prediction may expire one sample before a miss. Withdraw the
        // reach from the last loaded pose, without inventing a contact.
        if (auto target=estimate(m,base)) {
            anticipated=target;
            previewHip=driveHip(*target);
        }
        out.hip=glm::mix(out.hip,base.point(previewHip),u);
        out.feet[1].roll(.49f*u);
        // As the trailing knee extends, let the heel finish its roll and
        // the toe leave the floor before exceeding the leg's reach.
        for (int i=0;i<2;++i) {
            auto& shoe=out.feet[i];
            const auto joint=out.hip+rotate({i?.095f:-.095f,0,0},base.turn);
            const auto offset=flat(joint-shoe.ankle());
            const float d=glm::length(offset);
            const float extension=glm::length(joint-shoe.ankle());
            const float tuck=ramp(.32f,.72f,d)*u;
            shoe.anchor+=offset*(.29f*tuck*ramp(.897f,1.055f,extension));
            const V span=flat(joint-shoe.ankle());
            const float lift=joint.y-shoe.ankle().y-std::sqrt(std::max(.25f,.887f*.887f-glm::dot(span,span)));
            shoe.anchor.y+=std::max(0.f,lift);
        }
        if (impact) {
            phase=Phase::Follow;
            time=0;
            origin=base.position;
            start=out;
        }
        return out;
    }

    // Airborne contacts can be redirected until touchdown. Use a common
    // translation for both feet and pelvis so the scissor exchange and
    // the height of the original P1 trajectory are unchanged.
    static Pose landingTarget(Base base,V hip) {
        Pose pose;
        pose.hip=hip;
        for (int i=0;i<2;++i) {
            const float side=i?1.f:-1.f;
            pose.feet[i]=planted(hip+rotate({.209f*side,0,-.188f*side},base.turn),base.turn-.245f*side);
            pose.feet[i].roll(.49f);
        }
        return pose;
    }

    void receive(Pose contact,const Match& m,Base base,float downSpeed,float elapsed) {
        phase=Phase::Landing;
        swing=m.swingId;
        smash=m.contact && m.contact->motion==Motion::HighUpSmash;
        time=elapsed;
        origin=base.position;
        supportHip=flat(contact.hip);
        landing=contact;
        speed=downSpeed;
        roll=downSpeed>0?.49f:0.f;
        split=downSpeed>0?.026f:0.f;
        for (auto& shoe:landing.feet) {
            shoe.anchor.y=0;
            shoe.roll(-roll);
        }
    }

    Pose advance(Base base,V lastBase,const Match& m,float dt) {
        const float high=m.hud.stanceBlend;
        const auto neutral=ready(base,high);
        if (phase==Phase::Ready) {
            if (glm::length(flat(base.position-lastBase))<.0001f) return neutral;
            // A repeat press can start a second wind-up while the court
            // is still returning us to base. Resume on displacement even
            // if the motion name has not switched back to Move yet.
            phase=Phase::Return;
            landing=ready({lastBase,base.turn},high);
            strides={};
        }
        if (dt>0)
            velocity=glm::mix(velocity,flat(base.position-lastBase)/dt,1-std::exp(-dt*32.f));
        time+=dt;
        if (phase==Phase::Follow) {
            const auto pose=follow(base);
            const float duration=smash?.161f:.178f;
            if (time<duration) return pose;
            receive(pose,m,base,0,time-duration);
        }

        const float elapsed=std::max(0.f,time);
        square=ramp(.065f,.325f,elapsed);
        Pose out=landing;
        const float braking=ramp(0,.055f,elapsed);
        supportHip=glm::mix(supportHip,flat(base.position),1-std::exp(-dt*18.f*braking));
        const float moved=glm::length(flat(base.position-origin));
        if (phase==Phase::Landing) {
            const float delay=smash?.137f:.129f;
            // Commit the right foot under the follow-through. When
            // steering hard, the trailing leg must start its catch step
            // sooner, while the right toe remains under load.
            if (elapsed>=delay || (elapsed>.103f && moved>.505f)) {
                phase=Phase::Return;
                auto initial=landing;
                initial.hip.y=smash?.735f:.766f;
                initial.hip+=supportHip-flat(landing.hip);
                const int first=velocity.z>1.f && velocity.x<.8f?1:0;
                strides.resume(initial,neutral,base,velocity,first,high);
            }
        }
        if (phase==Phase::Return) {
            out=strides.walk(neutral,landing,base,lastBase,high,dt);
            if (!strides.active) phase=Phase::Ready;
        }
        if (elapsed<.32f) {
            const float bottom=smash?.735f:.766f;
            const float bend=transfer(landing.hip.y,bottom,-speed,0.f,elapsed,.123f);
            const float rise=ramp(.123f,.286f,elapsed);
            out.hip.y=glm::mix(bend,out.hip.y,rise);
            const float travel=phase==Phase::Landing?0.f:ramp(.105f,.224f,elapsed);
            out.hip+=(supportHip-flat(out.hip))*(1-travel);
            for (int i=0;i<2;++i) {
                const float since=elapsed-(i?split:0.f);
                auto& shoe=out.feet[i];
                shoe.anchor.y+=speed*std::max(0.f,-since);
                shoe.roll(roll*(1-ramp(0,.102f,since)));
            }
        }
        return out;
    }
};

} // namespace badminton::footwork_detail

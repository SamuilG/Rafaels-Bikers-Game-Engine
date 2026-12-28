#pragma once

#include "RacketMatch.hpp"
#include "StrokeLocomotion.hpp"
#include "Runtime/Animation/AnimationSystem.hpp"
#include <stdexcept>

namespace badminton::racket {

// Mix the court's existing split-step planner with a lower, asymmetric
// fighting stance. Feet are contact points in court space, not a run cycle
// played faster on top of a rotating root.
class DuelFeet {
    using V=glm::vec3;
    using Q=glm::quat;
    using Rig=engine::SkeletonInstance;
    using Animation=engine::AnimationSystem;
    using Plant=footwork_detail::Pose;
    using Base=footwork_detail::Base;
    footwork_detail::Locomotion gait;
    engine::TwoBoneIK legs[2];
    int hip=-1,spine=-1;
    float scale=1;
    bool placed=false;
    Plant previous{};
    Base last{};
    float stepTime=0,duck=0,weight=0;
    float legReach[2]{};

    static Q rotation(const Rig& rig,int i) {
        return glm::normalize(glm::quat_cast(glm::mat3(rig.globals[i])));
    }

    void init(const Rig& rig) {
        const auto& a=*rig.asset;
        hip=a.FindNode("Hips");
        spine=a.FindNode("Spine");
        legs[0]={a.FindNode("LeftUpperLeg"),a.FindNode("LeftLowerLeg"),a.FindNode("LeftFoot")};
        legs[1]={a.FindNode("RightUpperLeg"),a.FindNode("RightLowerLeg"),a.FindNode("RightFoot")};
        if (!a.Valid(hip) || !a.Valid(spine)) throw std::runtime_error("Badminton: missing hip or spine");
        for (int i=0;i<2;++i) {
            const auto& leg=legs[i];
            if (!a.Valid(leg.root) || !a.Valid(leg.mid) || !a.Valid(leg.end))
                throw std::runtime_error("Badminton: missing leg joints");
            legReach[i]=glm::length(rig.pose[leg.mid].translation)+glm::length(rig.pose[leg.end].translation)-.009f;
        }
        scale=std::clamp(legReach[0]/.90f,.89f,1.08f);
    }
public:
    void apply(Rig& rig,const Fighter& p,float dt) {
        using footwork_detail::yaw;
        using footwork_detail::planted;
        if (hip<0) init(rig);
        const Base root{p.pos,p.yaw};
        const float t=p.duration()?float(p.age)/p.duration():0.f;
        const float strike=p.attacking()?float(p.untilHit())/hz:0.f;
        const float dip=p.move==Move::Slip?std::sin(glm::pi<float>()*t)*.133f:
            p.move==Move::Stagger?.099f*std::sin(glm::pi<float>()*t):
            p.move==Move::Recoil?.053f:p.move==Move::Caught?.074f:
            p.move==Move::Out?.41f*glm::smoothstep(.03f,.76f,t):
            p.tired?.092f:p.winding()?.049f*(1-glm::smoothstep(.04f,.33f,strike)):0;
        const float ease=placed?1.f-std::exp(-dt*24):1.f;
        duck=glm::mix(duck,dip,ease);
        weight=glm::mix(weight,p.attacking()?1-glm::smoothstep(.005f,.23f,std::abs(strike)):0.f,ease);
        stepTime=std::fmod(stepTime+dt*3.9f,glm::two_pi<float>());

        Plant neutral;
        neutral.hip=root.point(V(.025f,.848f+.007f*std::sin(stepTime),.038f)*scale);
        neutral.feet[0]=planted(root.point(V(-.244f,0,-.238f)*scale),p.yaw+.11f);
        neutral.feet[1]=planted(root.point(V(.269f,0,.244f)*scale),p.yaw-.69f);
        if (!placed || glm::distance(p.pos,last.position)>.94f) {
            placed=true;
            gait={};
            previous=neutral;
            last=root;
        }
        auto stance=gait.walk(neutral,previous,root,last.position,.46f,dt);
        if (!gait.active && std::abs(angleDelta(p.yaw-last.turn))>.0001f) {
            // Pivot on one foot while the other turns under the body.
            const int support=angleDelta(p.yaw-last.turn)>0?0:1;
            auto& foot=stance.feet[support];
            if (glm::distance(previous.feet[support].anchor,foot.anchor)<.16f) foot=previous.feet[support];
        }
        const float out=p.move==Move::Out?glm::smoothstep(.05f,.83f,t):0;
        if (out>0) {
            auto& rear=stance.feet[1];
            rear.anchor=glm::mix(rear.anchor,root.point({.225f,0,.56f}),out);
            rear.roll(1.04f*out);
        }
        // Preserve the source spine rotation so the lower-body corrections
        // cannot twist the wrist out of its authored plane during a cut.
        const Q source=rotation(rig,spine);
        const float run=gait.active?gait.blend:0.f;
        const auto hipTurn=yaw(glm::mix(-.35f,gait.pelvis,run)+.067f*gait.twist);
        rig.pose[hip].rotation=hipTurn;
        rig.pose[spine].rotation=glm::normalize(glm::inverse(hipTurn)*source);
        V centre=root.local(stance.hip);
        centre.x=std::clamp(centre.x,-.148f,.148f);
        centre.z=std::clamp(centre.z,-.14f,.15f)-weight*.068f;
        centre.y=std::min(centre.y,.88f*scale)-duck;
        centre.y=std::min(centre.y,previous.hip.y+2.1f*dt);
        // Intersect the reachable sphere of each knee and ankle. In a sudden
        // reversal recover the foot, never stretch a leg or tunnel a sole.
        for (int i=0;i<2;++i) {
            auto& foot=stance.feet[i];
            // The gait anchors the toe. When landing on a tilted heel the
            // opposite end of the sole can touch the floor first.
            const float heel=(foot.rot*V(0,0,.262f)).y;
            foot.anchor.y=std::max(foot.anchor.y,std::max(0.f,-heel));
            const auto joint=hipTurn*rig.pose[legs[i].root].translation;
            const auto offset=footwork_detail::flat(root.point(centre+joint)-foot.ankle());
            const float radius=legReach[i];
            const float reach=glm::length(offset);
            const float rise=std::max(0.f,.694f*scale+joint.y-foot.ankle().y);
            const float limit=std::sqrt(std::max(.04f,radius*radius-rise*rise));
            if (reach>limit) foot.anchor+=offset*(1.f-limit/reach);
            const float horizontal=std::min(reach,limit);
            centre.y=std::min(centre.y,foot.ankle().y-joint.y+
                std::sqrt(std::max(0.f,radius*radius-horizontal*horizontal)));
        }
        rig.pose[hip].translation+=centre-V(rig.globals[hip][3]);
        Animation::RefreshGlobals(rig);
        for (int i=0;i<2;++i) {
            const auto& shoe=stance.feet[i];
            auto& leg=legs[i];
            leg.target=root.local(shoe.ankle());
            const auto q=yaw(-root.turn)*shoe.rot;
            const auto pole=glm::slerp(yaw(i?-.33f:.23f),q,.48f);
            leg.pole=V(rig.globals[leg.root][3])+pole*V(0,0,-1);
            Animation::SolveChain(rig,leg,glm::mat4(1));
            rig.pose[leg.end].rotation=glm::normalize(glm::inverse(rotation(rig,leg.mid))*q);
        }
        Animation::RefreshGlobals(rig);
        last=root;
        previous=stance;
        previous.hip=root.point(centre);
    }
};

} // namespace badminton::racket

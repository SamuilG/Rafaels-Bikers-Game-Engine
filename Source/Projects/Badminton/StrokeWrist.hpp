#pragma once

#include "Match.hpp"
#include <glm/gtx/quaternion.hpp>

namespace badminton::stroke {

// Swing styles are visual. None of the values in this file feed back into
// the input sweep, shot selection or shuttle launch.
struct Style {
    float side;       // racket side (+1) or backhand (-1)
    float reserve;    // fraction of the arm kept in flexion at a normal hit
    float recovery;   // seconds of the clip over which the correction fades
    bool net, lift, overhead, brush;
    bool clear=false;
};

inline Style style(const Match& m) {
    const auto& h=m.hud;
    const auto motion=m.players[0].motion;
    const bool lift=motion==Motion::LowLeftLift || motion==Motion::HighLeftLift ||
                    motion==Motion::LowRightLift || motion==Motion::HighRightLift;
    const bool high=motion==Motion::HighUpSmash || motion==Motion::HighUpClear || motion==Motion::LowUpClear;
    const bool brush=m.contact ? m.lastShot==Shot::SpinNet : h.swingSpin;
    const bool net=brush || (h.swingGuard!=Guard::Up && !lift && !h.swingAttack);
    return {h.swingGuard==Guard::Left?-1.f:1.f,
            net?.075f:lift?.113f:high?.018f:.054f,
            net?.221f:lift?.178f:high?.145f:.128f,net,lift,high,brush,
            motion==Motion::HighUpClear || motion==Motion::LowUpClear};
}

// Rotate the racket around the cork. Keeping the wrist on the sphere of
// radius |lever| is what lets us change elbow flexion without losing contact.
inline glm::quat aim(const Style& style,glm::vec3 ray,glm::vec3 lever,float length) {
    const float d=glm::length(ray), r=glm::length(lever);
    const glm::quat identity(1,0,0,0);
    if (d<.001f || r<.001f) return identity;
    const float nearLimit=glm::smoothstep(length+r-.13f,length+r,d);
    const float spare=glm::mix(style.reserve,.006f,nearLimit);
    const float arm=length*(1-spare);
    const float limit=std::acos(std::clamp((d*d+r*r-arm*arm)/(2*d*r),-1.f,1.f));
    const auto align=glm::rotation(lever/r,ray/d);
    const float angle=glm::angle(align);
    if (angle<.001f) return identity;
    // For an overhead, reach up through the shuttle. Elsewhere allow an
    // already bent elbow to stay bent on close feeds.
    const float extend=style.overhead ? glm::smoothstep(.74f,.98f,d)*glm::smoothstep(0.f,.16f,angle) : 0.f;
    const float adjust=std::clamp(angle-limit,-.26f*extend,1.50f);
    return glm::angleAxis(adjust,glm::axis(align));
}

// Anchor the tangent to the strike, then hand control back to the clip.
// Angular velocity is expressed in the player's frame (rad / clip second).
inline glm::quat release(glm::quat pose,glm::quat grip,glm::vec3 spin,float phase,float weight=1) {
    const float amount=weight*(1-glm::smoothstep(0.f,.072f,std::abs(phase)));
    const float speed=glm::length(spin);
    if (amount<=0 || speed<.001f) return pose;
    const auto target=glm::angleAxis(speed*phase,spin/speed)*grip;
    return glm::normalize(glm::slerp(pose,target,amount));
}

inline glm::vec3 arc(glm::vec3 pose,glm::vec3 wrist,glm::vec3 travel,float influence) {
    const auto direction=glm::mix(pose,wrist+travel,influence);
    const float d=glm::length(direction);
    if (d<.001f) return glm::mix(pose,wrist,influence);
    const float radius=glm::mix(glm::length(pose),glm::length(wrist),influence);
    return direction*(radius/d);
}

// Residual axial rotation belongs mostly to the forearm. Decompose the
// delta from the already animated grip, so the clip's pronation is applied once.
inline float roll(glm::quat delta,glm::vec3 axis) {
    if (delta.w<0) delta=-delta;
    const float s=glm::dot(glm::vec3(delta.x,delta.y,delta.z),axis);
    if (std::abs(s)+delta.w<1e-6f) return 0;
    return .90f*std::tanh(1.6f*std::atan2(s,delta.w));
}

// Express the forearm in the palm frame. -Z points from the wrist towards
// the grip, +Y along the shaft. Soften flexion and deviation separately.
// The offset of the handle in this rig makes the neutral deviation nonzero.
inline glm::quat limitWrist(glm::quat palm,glm::vec3 axis,float strength) {
    if (strength<=0) return palm;
    const glm::vec3 local=glm::inverse(palm)*axis;
    const auto limit=[](float value,float free,float band) {
        const float x=std::max(0.f,std::abs(value)-free);
        return std::copysign(std::min(std::abs(value),free)+band*std::tanh(x/band),value);
    };
    const float flex=limit(std::asin(std::clamp(local.x,-1.f,1.f)),.58f,.22f);
    const float dev=.43f+limit(std::atan2(local.y,-local.z)-.43f,.57f,.17f);
    const glm::vec3 adjusted{std::sin(flex),std::cos(flex)*std::sin(dev),-std::cos(flex)*std::cos(dev)};
    const auto correction=glm::rotation(palm*adjusted,axis);
    return glm::normalize(glm::slerp(glm::quat(1,0,0,0),correction,strength)*palm);
}

} // namespace badminton::stroke


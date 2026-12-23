#pragma once
#include "Match.hpp"
#include <glm/gtx/quaternion.hpp>

namespace badminton::stroke {

// Receiver-space targets. Arm and balance are wrist offsets from the
// corresponding shoulders. The pole steers the loaded elbow, shaft is
// socket +Y and face is the open (-Z) side of the strings.
struct ReceivePose {
    glm::vec3 arm, pole, shaft, face, balance;
    float turn, reach;
    glm::quat grip() const {
        const auto y=glm::normalize(shaft);
        const auto x=glm::normalize(glm::cross(face,y));
        return glm::normalize(glm::quat_cast(glm::mat3(x,y,glm::cross(x,y))));
    }
};

// A player can still lift, brush, kill or change their mind. Only the
// selected guard and reachable crossing are known before the click.
inline ReceivePose receivingPose(Guard guard,glm::vec3 ball,glm::vec3 shoulder,float high,float focus) {
    using V=glm::vec3;
    const auto mix=[high](V low,V raised){return glm::mix(low,raised,high);};
    if (guard==Guard::Up) {
        // Keep the low intercept in front of the chest. At the back
        // of the court sight with the free hand and open the racket elbow.
        const float rise=glm::smoothstep(1.32f,2.54f,ball.y);
        const float drop=std::max(0.f,1.96f-ball.y);
        const float side=std::clamp((ball.x-.45f)*.23f,-.14f,.14f);
        return {
            mix({.085f+side+.15f*rise,.114f+.152f*rise-.19f*drop,-.48f+.214f*rise},
                {.264f+side,.138f+.16f*rise-.24f*drop,-.127f-.17f*drop}),
            mix({.84f,-.53f,.38f},{1.f,.05f,.86f}),
            mix({-.15f+.21f*rise,.95f,-.29f+.48f*rise},{.13f,1.f,.36f*rise}),
            mix({-.29f,.04f,-1.f},{-.34f,.18f,-1.f}),
            mix({-.18f,-.14f,-.40f},{.084f,.13f+.196f*rise,-.413f}),
            glm::mix(.04f,-.14f,high),0.f
        };
    }

    const bool left=guard==Guard::Left;
    const float side=left?-1.f:1.f;
    // The same low guard supports a neutral net reply or a Q brush.
    // Open the bed early, but leave room for the player's last stroke.
    const float soft=focus*(1-high);
    // Keep lowering the elbow through knee-height rescues. The old
    // waist-height floor made the racket turn back up before zone exit.
    const float lift=std::clamp((ball.y-1.13f)*.39f-.14f*std::max(0.f,.90f-ball.y),-.43f,.19f);
    const float lateral=std::clamp((std::abs(ball.x)-.85f)*.25f,-.12f,.13f);
    const float slope=glm::mix(.185f+lift,.37f+lift,high);
    const V shaft=glm::normalize(V(side*(left?.88f:.75f),
        glm::mix(slope,left?-.056f:-.018f,soft),left?-.47f:-.65f));
    const V face{-side*.49f,.12f+.17f*soft,-1.f};
    const V reach=ball-shoulder-shaft*.462f;
    V arm=left?mix({-.334f,.03f+lift,-.391f},{-.268f,.085f+lift,-.391f})
              :mix({.201f,.027f+lift,-.452f},{.235f,.12f+lift,-.344f});
    arm.x+=side*lateral;
    // The focus extension is already in the shoulder position. Replace
    // the arm target instead of adding that extension a second time.
    if (glm::length(reach)>.08f)
        arm=glm::mix(arm,glm::normalize(reach)*(left?.542f:.565f),.22f+.78f*soft);
    if (glm::length(arm)>.565f) arm=glm::normalize(arm)*.565f;
    const V pole=left?mix({.33f,-1.f,.18f},{.21f,-.52f,-.60f})
                     :mix({.54f,-.86f,.21f},{.86f,-.21f,.49f});
    const V freeArm=left?mix({-.34f,-.19f,.11f},{-.31f,-.12f,-.13f})
                        :mix({-.40f,-.21f,.15f},{-.32f,-.09f,-.27f});
    return {arm,pole,shaft,face,freeArm,(left?.16f:-.083f)*(1-.74f*soft),
            glm::mix(.53f,.24f,high)*(1-.8f*soft)};
}

// The green cue is a click window, not the lifetime of a receive pose.
// Track the cork until it leaves the actual selected reach volume.
struct Preparation {
    unsigned step=0;
    Guard guard=Guard::Neutral;
    glm::vec3 ball{}, travel{};
    float weight=0, high=0, focus=0, switching=0;
    float untilEntry=0;
    float strideLead=0, strideTime=0;
    struct Exit {
        glm::vec3 lastInside;
        float weight, elapsed;
    };
    std::optional<Exit> release;

    void follow(glm::vec3 target,float dt) {
        const auto previous=ball;
        ball=weight==0 ? target : glm::mix(ball,target,1-std::exp(-dt*42.f));
        if (weight>0) travel+=ball-previous;
    }

    void advance(const Match& m,bool crossing) {
        const auto& h=m.hud;
        const auto& p=m.players[0];
        // On landing GM goes straight to Practice. Let the arm ease
        // back there too, only clear immediately for a fresh feed/reset.
        if (m.simulationStep<step || h.phase==Phase::Feeding) *this={};
        const float dt=std::min(.10f,(m.simulationStep-step)*tick);
        step=m.simulationStep;
        if (p.striking()) {
            weight=switching=untilEntry=strideTime=0;
            travel={};
            release.reset();
            return;
        }
        if (dt<=0) return;
        const auto selected=h.readyGuard();
        const auto& beat=h.beats[int(selected)];
        const bool incoming=h.phase==Phase::Rally && h.receiver==0 && selected!=Guard::Neutral && !crossing;
        // Match::endFrame already accounts for player turn, the net,
        // Q extension and jump height. Never use the larger slow zone.
        const bool inside=incoming && h.inRange==selected;
        const bool preview=incoming && !h.pathNet && !h.jump.active();
        // Manual movement can briefly take the assisted approach out
        // of the prediction. Keep loading the same guard for part of a
        // stride; no direction switch, simulated entry or extra cue.
        const bool running=p.motion==Motion::Move || glm::length(p.velocity)>.1f;
        if (!preview || inside || h.focused || h.queued || p.dash.active() || guard!=selected)
            strideTime=0;
        else if (beat.active) {
            strideLead=beat.seconds;
            strideTime=std::clamp(strideLead-.211f,0.f,.15f);
        } else if (strideTime>0) {
            strideTime=running ? std::max(0.f,strideTime-dt) : 0;
            strideLead-=dt;
        }
        // On a descending feed the cue can disappear 15 ticks before
        // entry. Keep the last prediction only until its crossing time.
        if (inside || !preview || selected!=guard) untilEntry=0;
        else untilEntry=std::max(0.f,untilEntry-dt);
        // Let the guard clip lead a reversal. Pulling towards the new
        // pole while the wrist is still crossing the chest doubles its speed.
        if (selected!=guard && weight>0) switching=.18f;
        else switching=std::max(0.f,switching-dt);
        const bool active=inside || (preview && (beat.active || untilEntry>0 || strideTime>0));
        if (release && !active && selected==guard && !crossing) {
            // Stop sampling the shuttle on exit. Finish the last few
            // centimetres of the filtered motion before easing back.
            follow(release->lastInside,dt);
            release->elapsed+=dt;
            weight=release->weight*(1-glm::smoothstep(0.f,.20f,release->elapsed));
            if (weight==0) { travel={}; release.reset(); }
            return;
        }
        release.reset();
        float want=0;
        if (active && (guard==selected || weight==0)) {
            guard=selected;
            want=1;
            if (inside) {
                const auto local=rotate(m.shuttle.pos-p.pos,-p.turn);
                follow(local,dt);
                release=Exit{local,0,0};
            } else if (beat.active) {
                travel={};
                ball=weight==0 ? beat.local : glm::mix(ball,beat.local,1-std::exp(-dt*15.f));
                untilEntry=beat.ready ? beat.seconds+tick : 0;
                // Complete the read before the earliest green cue (25 ticks).
                want=1-glm::smoothstep(.211f,.52f,beat.seconds);
            } else if (strideTime>0) {
                want=std::max(weight,std::min(.50f,1-glm::smoothstep(.211f,.52f,strideLead)));
            }
            high=h.stanceBlend;
            focus=glm::smoothstep(0.f,focusReach,glm::length(h.focusOffset));
            // Q can shift the predicted crossing back in time as the
            // reach sphere extends. Don't unload an already raised elbow.
            if (h.focused) want=std::max(weight,want);
            want*=1-glm::smoothstep(0.f,.15f,switching);
            if (p.dash.active()) want*=.72f;
        }
        weight+=std::clamp(want-weight,-dt*9.f,dt*8.f);
        if (release) release->weight=weight;
        if (weight<=0) travel={};
    }

    // Extended high guards are already posed by extendGuard. Feed the
    // travel since entry into that chain, without a second Q extension.
    glm::vec3 focusFollow() const {
        const float amount=focus*weight*(guard==Guard::Up ? 1.f : high);
        const auto follow=travel*glm::vec3(.20f,.22f,.12f);
        return follow*(amount/std::max(1.f,glm::length(follow)/.18f));
    }
};

} // namespace badminton::stroke

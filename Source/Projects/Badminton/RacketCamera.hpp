#pragma once

#include "RacketMatch.hpp"
#include <glm/gtc/matrix_transform.hpp>

namespace badminton::racket {

// The rig lives on the viewing peer. The orbit, shake and lens never feed
// into hit detection. Only camera-relative free movement crosses the wire.
class DuelCamera {
    glm::vec3 anchor{};
    float bearing=0,azimuth=0,elevation=0;
    float yaw=0, gap=0,orbit=0,tilt=.23f,freeBlend=0,gait=0,speed=0;
    float side=1,requestedSide=1;
    float lens=46.f;
    int lastRound=0,oldSide=-1;
public:
    float fov() const { return lens; }
    float orbitYaw() const { return orbit; }
    float orbitPitch() const { return tilt; }

    void reset() {
        lastRound=0;
    }
    void swapShoulder() { requestedSide=-requestedSide; }
    void turn(glm::vec2 travel) {
        orbit=angleDelta(orbit-.0033f*travel.x);
        tilt=std::clamp(tilt+.0027f*travel.y,-.28f,.81f);
    }
    glm::vec2 worldDirection(glm::vec2 direction) const {
        const auto f=forwardOf(orbit);
        auto w=f*direction.y+rightOf(f)*direction.x;
        return {w.x,-w.z};
    }

    glm::mat4 update(const Match& game,int local,float dt,float aspect,bool freeView) {
        const auto& me=game.players[local];
        const auto& rival=game.players[1-local];
        const auto delta=rival.pos-me.pos;
        const auto range=std::max(glm::length(delta),.01f);
        const auto normal=delta/range;
        const bool snap=lastRound!=game.round || oldSide!=local;
        lastRound=game.round;
        oldSide=local;
        dt=std::clamp(dt,0.f,.15f);
        const auto blend=[&](float rate){return snap?1.f:1-std::exp(-dt*rate);};
        const bool fight=game.stage==Stage::Fight;
        const bool loose=freeView && fight;
        if (snap) {
            orbit=yaw=facing(normal);
            tilt=.23f;
            gait=0;
        }
        const float alpha=blend(me.move==Move::Slip?25.f:19.f);
        gap=glm::mix(gap,range,blend(12));
        const float error=angleDelta(facing(normal)-yaw);
        yaw=angleDelta(yaw+error*blend(23.f));
        // Cap the lag on close pivots. A spring without this limit can hide
        // the enemy behind the player's head for a whole dodge.
        yaw=angleDelta(facing(normal)-std::clamp(angleDelta(facing(normal)-yaw),-.115f,.115f));
        if (!loose) orbit=yaw;
        anchor=glm::mix(anchor,me.pos,alpha);
        const float lag=glm::length(anchor-me.pos);
        if (lag>.155f) anchor=me.pos+.155f*(anchor-me.pos)/lag;
        freeBlend=glm::mix(freeBlend,loose?1.f:0.f,blend(loose?9.f:15.f));
        side=glm::mix(side,requestedSide,blend(11));
        speed=glm::mix(speed,std::min(glm::length(me.velocity),4.75f),blend(11));
        if (!game.stop) gait=std::fmod(gait+dt*speed*6.2f,6.283185f);
        const auto toward=forwardOf(yaw);
        const auto right=rightOf(toward);
        const float closeIn=1-glm::smoothstep(1.10f,3.42f,gap);
        const float opening=game.stage==Stage::Countdown?
            glm::smoothstep(.02f,2.23f,float(game.stageTicks)/hz):0.f;
        const float finish=game.winner>=0 ? glm::smoothstep(.06f,1.35f,3.f-float(game.stageTicks)/hz) : 0.f;
        const float running=me.sprinting?1.f:0.f;
        const float swing=me.winding()?glm::smoothstep(.0f,.64f,float(me.age)/hz):0;
        const float dashing=me.move==Move::Slip?std::sin(glm::pi<float>()*std::clamp(float(me.age)/me.duration(),0.f,1.f)):0.f;
        const float aspectPenalty=std::max(0.f,1.64f-aspect);

        // Offset from the local shoulder, never from the midpoint. Preserve
        // enough horizontal parallax to distinguish both hands at point blank.
        const float back=1.52f-.40f*closeIn+.36f*aspectPenalty+opening*1.95f;
        const float across=(1.09f+.19f*closeIn+opening*1.58f)*side;
        const float bob=std::sin(gait)*.013f*std::min(speed,1.7f);
        const float height=1.69f-.06f*closeIn+.63f*opening+bob-.09f*dashing;
        // Orbit on the horizontal arc. A linear interpolation between opposite
        // camera positions would run straight through the local athlete.
        const float lockedYaw=yaw+std::atan2(across,back);
        const float freeBack=2.48f*std::cos(tilt);
        const float freeOffset=std::atan2(.41f*side,freeBack);
        const float goal=loose?orbit+freeOffset:lockedYaw;
        const float arc=angleDelta(goal-bearing)*blend(loose?47.f:36.f);
        bearing=angleDelta(snap?goal:bearing+std::clamp(arc,-8.75f*dt,8.75f*dt));
        const float radius=glm::mix(std::hypot(back,across),std::hypot(freeBack,.41f*side),freeBlend);
        auto eye=anchor-forwardOf(bearing)*radius;
        const float base=glm::mix(height,1.22f+2.48f*std::sin(tilt),freeBlend);
        const float clearance=1-glm::smoothstep(.39f,1.30f,glm::distance(eye,rival.pos));
        eye.y=base+clearance*std::max(0.f,2.20f-base);

        const float requestedFov=46.f+closeIn*1.8f+running*7.f+dashing*2.65f-swing*2.2f+12.f*aspectPenalty;
        lens=glm::mix(lens,requestedFov,blend(11.f));
        const auto lockedEye=anchor-toward*back+right*across;
        const float rivalYaw=facing(rival.pos-lockedEye);
        const float separation=angleDelta(facing(me.pos-lockedEye)-rivalYaw);
        const float limit=std::atan(.74f*aspect*std::tan(glm::radians(.5f*lens)));
        const float offset=side*glm::mix(.129f,.112f,closeIn)*std::min(aspect/1.4f,1.f);
        // Keep both heads inside the crop even in a narrow editor viewport.
        const float bias=separation-std::clamp(separation-offset,-limit,limit);
        const float eyeBias=glm::mix(angleDelta(rivalYaw+bias-lockedYaw),-freeOffset,freeBlend);
        float ahead=bearing+eyeBias;
        float down=glm::mix(.211f+.033f*closeIn+.048f*opening,tilt,freeBlend)+
                   std::atan2(eye.y-base,radius);

        if (finish>0) {
            const auto centre=glm::mix(me.pos,rival.pos,.48f);
            const auto end=centre-toward*(1.98f+.40f*gap)+right*(3.44f*side)+glm::vec3(0,1.12f,0);
            eye=glm::mix(eye,end,finish);
            ahead+=angleDelta(facing(centre-eye)-ahead)*finish;
            down=glm::mix(down,.04f,finish);
        }
        azimuth=angleDelta(snap?ahead:azimuth+std::clamp(angleDelta(ahead-azimuth),-9.8f*dt,9.8f*dt));
        elevation=snap?down:elevation+std::clamp(down-elevation,-5.4f*dt,5.4f*dt);
        float pitch=elevation,pan=azimuth;

        // A single, damped impulse tied to actual contact. Misses never shake.
        const float t=float(game.eventAge)/hz;
        float kick=0;
        if (t<.31f) {
            switch (game.event) {
            case Event::Hit: kick=game.impactMove==Move::Drive?.82f:.45f; break;
            case Event::Line: case Event::Smash: kick=1.14f; break;
            case Event::Parry: kick=.83f; break;
            case Event::Block: case Event::Clash: case Event::Tech: kick=.38f; break;
            case Event::Break: case Event::Throw: kick=.72f; break;
            default: break;
            }
        }
        const float strength=kick*std::exp(-t*14)*(local==game.source?.76f:1.f);
        const float sign=game.impactLane==Guard::Left?-1.f:1.f;
        const float roll=sign*strength*.025f*std::cos(t*60.f);
        pitch-=strength*.032f*std::cos(t*53.f);
        pan+=sign*strength*.016f*std::sin(t*74.f);
        const auto facingDir=forwardOf(pan);
        const auto look=facingDir*std::cos(pitch)-glm::vec3(0,std::sin(pitch),0);
        const auto cameraPos=eye-look*(strength*.072f);
        const auto up=glm::vec3(0,1,0)+rightOf(facingDir)*roll;
        return glm::inverse(glm::lookAt(cameraPos,cameraPos+look,up));
    }
};

} // namespace badminton::racket

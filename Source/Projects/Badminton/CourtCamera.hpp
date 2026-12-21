#pragma once

#include "Match.hpp"
#include <glm/gtc/matrix_transform.hpp>

namespace badminton {

// Both views run continuously so a mid-rally cut can ease into a moving target.
class CourtCamera {
    glm::vec3 anchor{};
    float cameraX=0, lift=0, retreat=0;
    float yaw=0, pitch=0, distance=0, height=0, offset=0;
    float blend=0;
    bool initialized=false;

public:
    static constexpr float fov=48.5f;

    glm::mat4 update(const Match& m,float dt,float aspect) {
        const auto& h=m.hud;
        const auto player=m.players[0].pos;
        const auto ball=m.shuttle.pos;
        const bool rally=h.phase==Phase::Rally;
        const bool snap=!initialized || (dt>0 && glm::distance(player,anchor)>1.5f);
        const auto follow=[dt,snap](auto& value,auto target,float speed) {
            value=glm::mix(value,target,snap?1.f:1.f-std::exp(-speed*dt));
        };

        // Keep the original elevated view and its baseline clearance.
        follow(cameraX,player.x*.43f,5.f);
        follow(retreat,std::max(0.f,player.z-5.86f)*.85f,6.f);
        const float high=ball.y+.12f*std::max(0.f,m.shuttle.vel.y);
        follow(lift,std::clamp((high-3.35f)*.81f,0.f,2.8f),6.f);
        const glm::vec3 wideEye(1.18f+cameraX,8.1f+.45f*lift,12.95f+retreat);
        const glm::vec3 wideAim(cameraX*.57f,lift,1.62f+retreat*.88f);

        // Follow the feet, independent of the animation's shoulder rotation.
        // Keep the near player to the left of the shuttle with a level horizon.
        follow(anchor,player,13.f);
        const auto base=glm::mix(anchor,player,.66f);
        const float net=1.f-glm::smoothstep(.8f,3.2f,base.z);
        const auto ahead=[&](int ticks) {
            if (!rally || h.trajectory.empty()) return ball;
            return h.trajectory[std::clamp(h.pathNext-1+ticks,0,int(h.trajectory.size())-1)];
        };
        const auto lead=ahead(13);
        const auto future=ahead(36);
        const auto aim=glm::mix(ball,lead,.72f);
        const float centre=std::atan2(-.75f*base.x-.62f,base.z+4.7f);
        const float bearing=std::atan2(aim.x-base.x,std::max(3.5f,base.z-aim.z+2.5f));
        const float pan=rally?std::clamp((bearing-centre)*.56f,-.21f,.21f):0.f;
        follow(yaw,centre+pan,6.5f);
        const glm::vec3 front(std::sin(yaw),0,-std::cos(yaw));
        const glm::vec3 right(-front.z,0,front.x);
        const auto depth=[&](glm::vec3 point){return glm::dot(point-base,front);};
        const float side=rally?std::clamp(glm::dot(aim-base,right),-1.6f,1.6f):0.f;
        follow(offset,.86f+.21f*side,7.f);

        // Dolly out before clears cross the player's head or wide shots pass
        // the side of the frame. Use court-space samples even when F8 is off.
        const float loft=rally?glm::smoothstep(2.35f,5.f,std::max(aim.y,future.y)):0.f;
        const float narrow=std::clamp(1.6f/std::max(1.f,aspect),1.f,1.45f);
        float boom=2.40f*narrow+.46f*net+1.05f*loft;
        if (rally) for (auto sample:{ball,lead,future}) {
            const float forward=std::max(-3.6f,depth(sample));
            const float across=std::abs(glm::dot(sample-base,right)-offset);
            // Fit the vertical span between the waist and a high cork.
            // A low return behind a stationary player also needs room below.
            const float upper=1.52f*(sample.y-.90f)-.50f*forward;
            const float lower=1.38f*(2.4f-sample.y)-forward;
            boom=std::max({boom,upper,lower,across/(.36f*std::max(1.f,aspect))-forward});
        }
        follow(distance,std::min(boom,7.2f),boom>distance?6.8f:3.8f);
        follow(height,2.12f+.42f*net+.20f*loft+.06f*(distance-2.4f),6.f);
        const auto eye=base+right*offset-front*distance+glm::vec3(0,height,0);

        // A soft centre keeps low drives steady. The top and bottom margins
        // start a stronger tilt only when the shuttle approaches a frame edge.
        const float rest=glm::radians(-11.5f-3.f*net);
        float tilt=rest;
        if (rally) {
            const auto elevation=[&](glm::vec3 point) {
                return std::atan2(point.y-eye.y,std::max(1.2f,depth(point)+distance));
            };
            const float angle=elevation(aim);
            tilt=std::clamp(glm::mix(rest,angle,.24f),angle-glm::radians(17.8f),angle+glm::radians(15.f));
            tilt=std::clamp(tilt,glm::radians(-23.f),glm::radians(12.f));
        }
        follow(pitch,tilt,9.f);
        const auto shoulderAim=eye+4.f*(front+glm::vec3(0,std::tan(pitch),0));

        if (!initialized) blend=h.shoulderView?1.f:0.f;
        initialized=true;
        blend=std::clamp(blend+(h.shoulderView?dt:-dt)/.55f,0.f,1.f);
        const float t=glm::smoothstep(0.f,1.f,blend);
        return glm::inverse(glm::lookAt(glm::mix(wideEye,eye,t),
            glm::mix(wideAim,shoulderAim,t),glm::vec3(0,1,0)));
    }
};
} // namespace badminton

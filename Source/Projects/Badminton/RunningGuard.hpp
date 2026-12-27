#pragma once

#include "StrokeLocomotion.hpp"
#include "StrokeDetail.hpp"

namespace badminton::stroke {

// Track a partial turn in the player's frame. The head picks up the
// direction before the ribs and hips. Filtering the weighted goal keeps
// a reversal continuous even when velocity passes through zero.
struct TravelFacing {
    struct Turn {
        float angle=0, weight=0;
        glm::vec2 velocity{};
        void follow(float target,float amount,float rate,float dt) {
            // Critically damped response to this frame's goal. Releasing
            // a key cannot instantly reverse the speed of a turn.
            const glm::vec2 goal{target*amount,amount};
            const auto error=glm::vec2(angle,weight)-goal;
            const auto slope=velocity+rate*error;
            const float decay=std::exp(-rate*dt);
            const auto next=goal+(error+dt*slope)*decay;
            velocity=(velocity-rate*dt*slope)*decay;
            angle=next.x;
            weight=next.y;
            if (amount==0 && weight<.001f && glm::length(velocity)<.025f) *this={};
        }
        float offset(float current) const { return angle-weight*current; }
    } eyes, chest, hips;

    void advance(glm::vec3 heading,float speed,float high,Guard guard,float dt,bool tracking) {
        const float pace=glm::smoothstep(.12f,3.25f,speed);
        const float left=-heading.x;
        const float back=std::max(0.f,heading.z);
        const float across=std::abs(left);
        // Retreat side-on. A straight retreat opens the racket shoulder
        // unless preparing a backhand. Never turn away from the net.
        const float open=guard==Guard::Left ? 1.f : -1.f;
        const float rear=open*back*(1-glm::smoothstep(0.f,.7f,across));
        const float side=left*(1.f+.40f*back);
        const float target=std::clamp(side*.88f+rear*(.73f+.47f*high),-1.14f,1.14f);
        // The separate shuttle look supplies most of the gaze in a rally.
        eyes.follow((.83f*side+.39f*rear)*(tracking?.24f:1.f),pace*.90f,32.f,dt);
        chest.follow(target,pace*(.39f+.39f*std::max(across,back)),22.f,dt);
        hips.follow(.80f*target,pace*(.26f+.56f*std::max(across,back)),18.f,dt);
    }
};

// The Move clips loop independently of the feet. Read the final shoe
// positions instead, including shortened steps and the run back to base.
struct RunningGuard {
    using V=glm::vec3;
    TravelFacing facing;
    V direction{}, guard{};
    float weight=0, drive=0, arm=0, spread=0, load=0, spring=0;

    void advance(const footwork_detail::Pose& pose,footwork_detail::Base base,V travel,
                 float stance,Guard selected,float dt,bool moving,bool tracking=false) {
        if (dt<=0) return;
        const auto gain=[dt](float rate){ return 1-std::exp(-dt*rate); };
        const V choice{float(selected==Guard::Up),float(selected==Guard::Left),float(selected==Guard::Right)};
        guard=weight<.001f && facing.chest.weight==0 ? choice : glm::mix(guard,choice,gain(16));
        const V velocity=rotate(footwork_detail::flat(travel),-base.turn)/dt;
        const float speed=glm::length(velocity);
        const V heading=speed>.001f ? velocity/speed : V{};
        facing.advance(heading,moving?speed:0.f,stance,selected,dt,tracking);
        const float run=moving && selected!=Guard::Neutral ? glm::smoothstep(.15f,3.6f,speed) : 0;
        weight=glm::mix(weight,run,gain(run>weight?21.f:17.f));
        if (weight<.001f && run==0) {
            weight=drive=arm=spread=load=spring=0;
            direction={};
            return;
        }
        if (run==0) return;

        direction=glm::mix(direction,heading,gain(21));
        const auto step=footwork_detail::pattern(heading,stance);
        const V between=rotate(pose.feet[1].ankle()-pose.feet[0].ankle(),-base.turn);
        const float wide=std::clamp((between.x-2*step.width)/.42f,-1.f,1.f);
        const float lead=std::clamp((between.z-2*step.stagger)/.58f,-1.f,1.f);
        // Left foot forward carries the racket shoulder forward. In a
        // chasse use the opening/closing distance, not a forward jog.
        const float lateral=heading.x*heading.x;
        const float turn=lead*(1-lateral)-.68f*heading.x*wide;
        drive=glm::mix(drive,turn,gain(43));
        arm=glm::mix(arm,drive,gain(33));
        spread=glm::mix(spread,wide*lateral,gain(31));
        load=glm::mix(load,std::clamp(-between.y/.13f,-1.f,1.f),gain(31));
        const float air=pose.feet[0].anchor.y+pose.feet[1].anchor.y;
        spring=glm::mix(spring,2*glm::smoothstep(.004f,step.lift,air)-1,gain(29));
    }

    // Model-space degrees. Keep the elbow mobile and let the forearm
    // counter-rotate so the string bed still reads as up, left or right.
    Detail pose(float stance,float fade) const {
        Detail d;
        const float w=weight*fade;
        if (w<=0) return d;
        const float up=guard.x, left=guard.y, right=guard.z;
        const float raised=up*stance;
        const float rear=std::max(0.f,direction.z);
        const float side=std::abs(direction.x);
        const float swing=arm*(1-.32f*left-.20f*raised*rear);
        const float open=spread+.35f*side;
        const V twist{1.9f*spring-1.5f*(1-rear),8.f*drive,3.7f*direction.x*spread-4.4f*load};
        d.spine=.42f*w*twist;
        d.chest=.58f*w*twist;
        d.neck=-.78f*w*twist;
        d.collar=w*V(0,2.6f*drive,1.8f*spring-2.f*load);
        d.freeCollar=w*V(0,2.8f*drive,-1.7f*spring-2.f*load);

        // Carry a raised elbow slightly forward on the run. A backhand
        // stays across the chest and a forehand folds closer to the ribs.
        const V tuck{-9.f+5.f*raised+4.f*right, -4.f+12.f*raised+2.f*right,-3.f-5.f*up-3.f*right};
        const V pump{10.f*swing+2.f*spring,5.f*swing-4.f*open,4.f*open};
        d.upper=w*(tuck+pump);
        d.lower=w*(V(5.f-6.f*up+4.f*swing,4.f-4.f*raised,3.f+2.f*right)-.68f*pump);
        d.hand=w*(V(4.f+4.f*up+2.f*right,-8.f*raised,4.f*up)
            +V(4.f*(arm-drive),-5.f*drive,-2.f*spread));
        // Low overhead: recover some elbow bend rather than running
        // with the shaft at arm's length. Keep the head above the grip.
        const float fold=w*(up-raised);
        d.upper+=fold*V(-21,-2,-18);
        d.lower+=fold*V(32,6,17);
        d.hand-=fold*V(8,4,-2);
        // Bring the high elbow forward when chasing a short ball, then
        // open it and raise the sighting hand on the way to the rear court.
        const float forward=w*raised*(1-rear);
        d.upper+=forward*V(-3,7,-11);
        d.lower+=forward*V(1,6,5);
        d.hand+=forward*V(2,-11,5);
        d.upper+=w*left*glm::mix(V(-5,-4,0),V(-2,1,2),stance);
        d.lower+=w*left*glm::mix(V(10,2,-7),V(8,10,-4),stance);
        d.hand+=w*left*glm::mix(V(-4,2,5),V(-4,-9,2),stance);
        d.upper+=w*right*glm::mix(V(-1,-1,-5),V(-7,-2,-8),stance);
        d.lower+=w*right*glm::mix(V(11,7,1),V(3,5,1),stance);
        d.hand+=w*right*glm::mix(V(-2,-5,9),V(5,-3,7),stance);

        // The free arm swings farther, folding on the way forward and
        // opening out for balance when the feet split laterally.
        const float free=-arm*(1-.18f*left);
        const V balance{22.f*free, -11.f*free+7.f*open, -9.f*open};
        d.freeUpper=w*(V(-14.f-10.f*raised+5.f*left,8.f+3.f*left,3.f)+balance);
        d.freeLower=w*(V(6.f,-5.f,-2.f)-.50f*balance);
        d.freeUpper+=w*raised*rear*V(9,-5,0);
        // Keep the free hand below the cross-body shaft on the way right.
        d.freeLower.x-=w*left*std::max(0.f,direction.x)*24.f;
        d.freeHand=w*V(3.f*(arm-drive),-3.f*free,2.f*spring);
        return d;
    }
};

} // namespace badminton::stroke

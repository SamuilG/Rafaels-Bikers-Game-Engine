#pragma once

#include "Match.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace badminton {

// World-space measurements from the displayed pose, including a sub-tick hit.
struct FocusFrame {
    glm::vec3 hand, face, ball;
    bool impact=false;
    glm::vec3 head{}, chest{};
};

// Both views run continuously so a mid-rally cut can ease into a moving target.
class CourtCamera {
    glm::vec3 anchor{};
    float cameraX=0, lift=0, retreat=0;
    // Critically damped response. Keep the velocity when a shot changes
    // direction or lands, including the return from a close-up.
    struct Spring {
        float value=0, velocity=0;
        float track(float goal,float speed,float dt,bool snap) {
            if (snap) { value=goal; velocity=0; }
            else if (dt>0) {
                const float delta=value-goal, drift=(velocity+speed*delta)*dt;
                const float decay=std::exp(-speed*dt);
                value=goal+(delta+drift)*decay;
                velocity=(velocity-speed*drift)*decay;
            }
            return value;
        }
    };
    Spring turn, tilt, arm, elevation, shoulder, lens;
    float landingHold=0;
    float blend=0;
    bool initialized=false;

    glm::vec3 focusEye{}, focusAim{};
    glm::vec3 eyeVelocity{}, aimVelocity{};
    float focusBlend=0, focusSide=0, focusTilt=0, focusDistance=0;
    float crossHold=0, crossProgress=0;
    bool leftView=false, focusing=false, framingStroke=false;
    struct Framing { glm::vec3 eye, aim; float degrees, eyeWeight; };
    Framing lastStroke{}, releaseFrom{};
    float displayedFov=fov;
    float releaseTime=0, releaseDuration=0, headroom=0;

    // Free look is local to this lens. Neither a grip close-up nor a serve
    // edits the direction to resume after the mouse returns to the camera.
    static constexpr float yawLimit=78.f;
    glm::vec2 freeLook{0,-9}, gaze{};
    glm::vec3 headOffset{};
    float eyeBlend=0, eyeRate=0, focusRate=0, passSide=0;

    // Carry the velocity through a reversal. The smoothstep on the resulting
    // progress provides the ease at each end of an uninterrupted transition.
    static void advanceBlend(float& progress,float& rate,bool enter,float duration,float dt) {
        const float target=(enter?1.f:-1.f)/duration;
        const float change=2.f*dt/(.11f*duration);
        rate=progress==0 || progress==1 ? target : rate+std::clamp(target-rate,-change,change);
        progress=std::clamp(progress+rate*dt,0.f,1.f);
    }

    void blendEyes(const Match& m,const FocusFrame* frame,float dt,float aspect,bool snap,
                   float weight,glm::vec3& origin,glm::vec3& look) {
        const auto& h=m.hud;
        const auto base=m.players[0].pos;
        // Only damp motion relative to the feet. A world-space filter would
        // put the lens inside the skull during a fast forward lunge. The
        // displayed head already includes crouch, jump and sub-tick IK.
        const auto head=frame && frame->head.y>frame->chest.y
            ? frame->head+glm::vec3(0,.085f,0)
            : base+glm::vec3(0,1.47f+.20f*h.stanceBlend+h.jump.height()-.08f*h.jump.load(),-.12f);
        const auto offset=head-base;
        headOffset=glm::mix(headOffset,offset,snap?1.f:1-std::exp(-18.f*dt));
        const auto lag=headOffset-offset;
        headOffset=offset+lag*(.035f/std::max(.035f,glm::length(lag)));
        const auto pivot=base+headOffset;

        auto goal=freeLook;
        const float turn=glm::degrees(m.players[0].turn);
        if (h.ownServe())
            goal={std::clamp(glm::degrees(std::atan2(-base.x,base.z+1.f))+turn,-yawLimit,yawLimit),-12.f};
        if (snap) gaze=goal;
        else if (dt>0) {
            const auto delta=goal-gaze;
            const float speed=h.ownServe()?12.f:38.f;
            gaze+=delta*std::min(1-std::exp(-speed*dt),620.f*dt/std::max(.001f,glm::length(delta)));
        }
        if (weight==0 || weight==1) passSide=0;
        if (weight<=0) return;
        const auto angles=glm::radians(gaze-glm::vec2(turn,0));
        const glm::vec3 front(std::sin(angles.x)*std::cos(angles.y),std::sin(angles.y),
                             -std::cos(angles.x)*std::cos(angles.y));
        const auto eye=pivot+front*std::max(.14f,.125f+glm::dot(head-pivot,front));
        displayedFov=glm::mix(displayedFov,std::clamp(86.f+20.f*(1.7f-aspect),84.f,100.f),weight);
        const auto dir=glm::normalize(look-origin);
        const float yaw=angles.x+(1-weight)*std::remainder(std::atan2(dir.x,-dir.z)-angles.x,glm::two_pi<float>());
        const float pitch=glm::mix(std::atan2(dir.y,std::hypot(dir.x,dir.z)),angles.y,weight);

        // Leave the eye tangentially, then draw back past the shoulder.
        // A single quadratic arc avoids a corner directly above the head.
        const glm::vec3 right(std::cos(angles.x),0,std::sin(angles.x));
        const auto up=glm::cross(right,front);
        // Keep the chosen side through reversals and changes of guard.
        if (passSide==0 && weight<1)
            passSide=glm::dot(origin-head,right)<0 ? -1.f : 1.f;
        const auto bend=.14f*front+.72f*passSide*right+.24f*up;
        const float travel=1-weight;
        origin=glm::mix(eye,origin,travel*travel)+2.f*travel*weight*bend;
        look=origin+glm::vec3(std::sin(yaw)*std::cos(pitch),std::sin(pitch),-std::cos(yaw)*std::cos(pitch));
    }

    static float ease(float t) { return t*t*t*(10.f+t*(6.f*t-15.f)); }

    void closeUp(const FocusFrame& frame,Guard guard,float dt,float aspect,bool snap) {
        const bool left=guard==Guard::Left;
        const float side=left?0.f:1.f;
        // Both regular views start on the right. A fresh Q only needs
        // to cross the body if the left guard is still blending in.
        if (snap) crossHold=crossProgress=0;
        const bool crossing=snap ? left && frame.face.x>frame.chest.x-.05f : left!=leftView;
        if (crossing && frame.head.y>frame.chest.y) crossHold=.22f;
        leftView=left;
        // The racket hand clears the backhand side earlier on its way back.
        const float rise=left?.14f:.11f;
        crossProgress=std::clamp(crossProgress+(crossHold>0 ? dt/rise : -dt/.18f),0.f,1.f);
        crossHold=std::max(0.f,crossHold-dt);
        const float arc=glm::smoothstep(0.f,1.f,crossProgress);
        if (snap) focusSide=crossHold>0?1.f:side;
        else focusSide+=std::clamp(side-focusSide,-dt/.34f,dt/.34f);
        const float azimuth=glm::radians(45.f)*(2*glm::smoothstep(0.f,1.f,focusSide)-1);
        const auto delta=frame.ball-frame.hand;
        const float elevation=std::atan2(delta.y,std::max(1.f,std::hypot(delta.x,delta.z)));
        const float tilt=std::clamp(.11f-.67f*elevation,-.56f,.41f);
        focusTilt=glm::mix(focusTilt,tilt,snap?1.f:1-std::exp(-11.f*dt));
        // Reserve space above the cork at close range. A high feed needs
        // a shallower arc to keep both subjects in a tight shot.
        const float ballAngle=std::atan2(delta.y-1.f,std::max(1.f,1.4f-delta.z));
        const float extra=std::clamp(frame.head.y-frame.hand.y-.26f,0.f,.20f)*.20f;
        const float clearance=std::min(.46f+extra,.45f+extra-ballAngle);
        const float angle=glm::mix(focusTilt,std::max(focusTilt,clearance),arc);
        const glm::vec3 right(std::cos(azimuth),0,-std::sin(azimuth));
        const glm::vec3 back(std::sin(azimuth)*std::cos(angle),std::sin(angle),
                             std::cos(azimuth)*std::cos(angle));
        const auto up=glm::cross(back,right);

        // Fit the grip, entire string bed and cork inside the lens. In the
        // hand plane a subject farther down court has more room to move.
        const float slope=std::tan(glm::radians(fov*.5f));
        const glm::vec2 margin=slope*glm::vec2(.74f*std::max(.25f,aspect),.68f+.20f*arc);
        glm::vec2 lo(-.10f), hi(.10f);
        const auto include=[&](glm::vec3 p,float radius) {
            const auto v=p-frame.hand;
            const glm::vec2 centre(glm::dot(v,right),glm::dot(v,up));
            const auto extent=radius+margin*glm::dot(v,back);
            lo=glm::min(lo,centre-extent);
            hi=glm::max(hi,centre+extent);
        };
        include(frame.face,.17f);
        include(frame.ball,.075f);
        const auto middle=.5f*(hi+lo);
        const auto size=.5f*(hi-lo)/margin;
        // Leave space for the racket to rise from the extended ready
        // pose without having to move the camera during the wind-up.
        const float boom=std::max({guard==Guard::Up?1.35f:1.50f,size.x,size.y});
        // Use spare space below the grip to see over the shoulder.
        const float aimY=glm::mix(middle.y,lo.y+boom*margin.y,arc);
        const auto target=frame.hand+right*middle.x+up*aimY;
        // Bound lag in screen space and retreat immediately for a wide grip.
        const auto lag=(focusAim-target)*(snap?0.f:std::exp(-17.f*dt));
        const auto error=glm::clamp(glm::vec2(glm::dot(lag,right),glm::dot(lag,up)),
                                    -.15f*margin*boom,.15f*margin*boom);
        focusAim=target+right*error.x+up*error.y*(1-arc);
        focusDistance=snap?boom:std::max(boom,glm::mix(focusDistance,boom,1-std::exp(-8.f*dt)));
        focusEye=focusAim+back*focusDistance;
        // A narrow viewport can pull a low-angle shot below the court.
        focusEye.y=std::max(.3f,focusEye.y);
    }

    void trackFocus(const FocusFrame& frame,Guard guard,float dt,float aspect,bool start,bool stroke) {
        if (start || !stroke) {
            const auto oldEye=focusEye, oldAim=focusAim;
            closeUp(frame,guard,dt,aspect,start);
            // A fixed-step pose may be repeated on high refresh displays.
            const float weight=std::min(1.f,dt/tick);
            eyeVelocity=start ? glm::vec3{} : glm::mix(eyeVelocity,(focusEye-oldEye)/dt,weight);
            aimVelocity=start ? glm::vec3{} : glm::mix(aimVelocity,(focusAim-oldAim)/dt,weight);
            return;
        }
        // Retain the framing established before the swing. Integrate the
        // incoming camera velocity to rest instead of following wrist IK.
        constexpr float brake=26.f;
        const float decay=std::exp(-brake*dt);
        focusEye+=eyeVelocity*((1-decay)/brake);
        focusAim+=aimVelocity*((1-decay)/brake);
        eyeVelocity*=decay;
        aimVelocity*=decay;
    }

    void releaseStroke(glm::vec3& origin,glm::vec3& look,float& eyeWeight,float dt) {
        releaseTime+=dt;
        if (releaseTime>=releaseDuration) return;
        // Orbit the last composition. Interpolating look-at points of
        // different lengths would front-load the pan into the impact.
        const float progress=std::clamp(ease(releaseTime/releaseDuration),0.f,1.f);
        const float courtWeight=progress*(1-eyeWeight);
        const auto& [strokeEye,strokeAim,strokeFov,strokeWeight]=releaseFrom;
        eyeWeight=glm::mix(strokeWeight,eyeWeight,progress);
        const float u=courtWeight>0 ? courtWeight/(courtWeight+(1-progress)*(1-strokeWeight)) : 0.f;
        displayedFov=glm::mix(strokeFov,displayedFov,u);
        const auto endBack=glm::normalize(origin-look);
        const auto startBack=glm::normalize(strokeEye-strokeAim);
        const float endDistance=std::max(1.f,glm::dot(origin-strokeAim,endBack));
        const auto back=glm::slerp(glm::quat(1,0,0,0),glm::quat(startBack,endBack),u)*startBack;
        const float radius=glm::mix(glm::distance(strokeEye,strokeAim),endDistance,u);
        look=glm::mix(strokeAim,origin-endBack*endDistance,u);
        // Make room for a climbing lift without pitching after the cork.
        look.y+=headroom*ease(std::min(1.f,releaseTime/.14f))*(1-u);
        origin=look+back*radius;
    }

public:
    static constexpr float fov=48.5f;
    float verticalFov() const { return displayedFov; }
    bool inCloseUp() const { return focusBlend>0 || releaseTime<releaseDuration; }
    bool focused() const { return focusing; }
    bool blendingEyes() const { return eyeBlend>0; }

    void mouseLook(const HudView& h,glm::vec2 delta) {
        if (!h.firstPerson || h.ownServe() || h.focused || h.paused || h.needsFocus) return;
        freeLook.x=std::clamp(freeLook.x+.15f*delta.x,-yawLimit,yawLimit);
        freeLook.y=std::clamp(freeLook.y-.15f*delta.y,-72.f,78.f);
    }

    glm::mat4 update(const Match& m,float dt,float aspect,const FocusFrame* focus=nullptr) {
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
        const auto base=glm::mix(anchor,player,.35f);
        const float net=1.f-glm::smoothstep(.8f,3.2f,base.z);
        // Drive the dolly and lens from the same animated transfer. The low
        // camera closes further than the wider lens alone would compensate.
        const float stance=glm::smoothstep(0.f,1.f,h.stanceBlend);
        const auto ahead=[&](int ticks) {
            if (!rally || h.trajectory.empty()) return ball;
            return h.trajectory[std::clamp(h.pathNext-1+ticks,0,int(h.trajectory.size())-1)];
        };
        const auto lead=ahead(13);
        const auto future=ahead(36);
        const auto aim=glm::mix(ball,lead,.72f);
        const bool incoming=rally && !h.receiver && h.showLanding && !h.pathNet;
        // A GM feed already has a destination during the opponent's wind-up.
        // Once in flight, sample up to 2/3 s ahead to recognise a rising
        // clear early, then ease out with its descent. Ignore flat drives.
        const bool preparing=h.phase==Phase::Feeding && h.showLanding;
        const float deep=(preparing || incoming) ? glm::smoothstep(4.8f,5.9f,h.landing.z) : 0.f;
        const float arc=preparing ? deep : deep*glm::smoothstep(1.5f,4.8f,
                                               std::max({aim.y,future.y,ahead(80).y}));
        const float shortBall=incoming ? 1.f-glm::smoothstep(2.f,3.3f,h.landing.z) : 0;
        // Let the shuttle settle in the same composition before returning
        // to idle. A new flight or a reset takes priority over the hold.
        if (incoming) landingHold=.16f;
        else if (rally || snap || h.verdict==Verdict::None) landingHold=0;
        else landingHold=std::max(0.f,landingHold-dt);
        const bool hold=!incoming && landingHold>0;
        // A rear-court landing and a high cork share a tight vertical
        // budget. Ease towards the tracking lens before the shuttle rises.
        const auto profile=[&](float low,float high,float tracking) {
            return glm::mix(glm::mix(low,high,stance),tracking,.90f*deep);
        };
        const float shoulderFov=lens.track(hold?lens.value:profile(55.f,44.f,fov),13.f,dt,snap);
        const float slope=std::tan(glm::radians(.5f*shoulderFov))/std::tan(glm::radians(.5f*fov));
        const float readyDistance=profile(1.48f,3.80f,2.40f);
        // Open the diagonal service box above the racket shoulder. Frame
        // the court, not the moving marker, so fine adjustments stay steady.
        const bool serving=h.ownServe();
        const float readyHeight=serving ? glm::mix(2.14f,2.54f,stance) : profile(1.83f,2.18f,2.12f);
        const float readySide=serving ? glm::mix(.78f,1.28f,stance) : profile(.64f,.92f,.86f);
        const float centre=serving ? std::atan2(-base.x,base.z)-.055f :
                                   std::atan2(-.75f*base.x-.62f,base.z+4.7f);
        const float bearing=std::atan2(aim.x-base.x,std::max(3.5f,base.z-aim.z+2.5f));
        const float pan=rally?std::clamp((bearing-centre)*(.56f-.20f*shortBall),-.21f,.21f):0.f;
        // The camera starts over the right shoulder. Turn slightly across
        // the court for a deep right corner. For the left, slide inwards
        // so the outside edge of the ring clears even a narrow viewport.
        const auto toLanding=h.landing-base;
        const float orbit=arc*glm::smoothstep(0.f,1.3f,toLanding.x)
                             *glm::smoothstep(1.4f,2.6f,toLanding.z)
                             *glm::smoothstep(1.8f,5.1f,ball.y);
        const float yaw=turn.track(hold?turn.value:centre+pan+glm::radians(19.f)*orbit,12.f,dt,snap);
        const glm::vec3 front(std::sin(yaw),0,-std::cos(yaw));
        const glm::vec3 right(-front.z,0,front.x);
        const auto depth=[&](glm::vec3 point){return glm::dot(point-base,front);};
        const float side=rally?std::clamp(glm::dot(aim-base,right),-1.6f,1.6f):0.f;
        const float left=deep*glm::smoothstep(.2f,1.9f,-toLanding.x);
        const float inset=glm::mix(-.40f,.23f,glm::smoothstep(1.3f,1.76f,aspect));
        const float offset=shoulder.track(hold?shoulder.value:glm::mix(readySide+.21f*side,inset,left),13.f,dt,snap);

        // Frame the floor even with both overlays off. Only the receiving
        // view needs the predicted landing on this side of the net.
        const float loft=rally?glm::smoothstep(2.35f,5.f,std::max(aim.y,future.y)):0.f;
        const float narrow=std::clamp(1.6f/std::max(1.f,aspect),1.f,1.45f);
        float boom=readyDistance*narrow+.46f*net+1.05f*loft;
        if (rally) for (auto sample:{ball,lead,future}) {
            const float forward=std::max(-3.6f,depth(sample));
            const float across=std::abs(glm::dot(sample-base,right)-offset);
            boom=std::max(boom,across/(.36f*slope*std::max(1.f,aspect))-forward);
            if (!incoming) {
                boom=std::max({boom,1.52f*(sample.y-.90f)/slope-.50f*forward,1.38f*(2.4f-sample.y)/slope-forward});
            }
        }
        const float restDistance=snap ? std::min(boom,7.2f) : arm.value;
        float rise=readyHeight+.42f*net+.20f*loft+.06f*(restDistance-readyDistance);
        float floorDepth=0;
        const auto margin=[&](float degrees){return std::atan(slope*std::tan(glm::radians(degrees)));};
        const float sky=margin(19.5f), ground=margin(16.6f);
        // Pitch interval that fits the upper sample and the near edge of
        // the ground markers. The bottom strip belongs to the controls.
        const auto frame=[&](float d,float y,bool plan) {
            float top=std::atan2(1.70f-y,d);
            const auto angle=[&](glm::vec3 p){return std::atan2(p.y-y,std::max(.25f,d+depth(p)));};
            top=std::max(top,angle(lead));
            if (plan) top=std::max({top,angle(ball),angle(future)});
            return glm::vec2(top-sky,ground-std::atan2(y,std::max(.20f,d+floorDepth)));
        };
        float response=boom>arm.value?12.f:7.5f;
        if (incoming) {
            rise=profile(1.96f,2.62f,2.59f)+.17f*shortBall-.45f*loft;
            floorDepth=depth(h.landing)-h.landingRadius;
            const auto sideFit=[&](glm::vec3 point,float radius) {
                const float edge=std::abs(glm::dot(point-base,right)-offset)+radius;
                return edge/(.35f*slope*std::max(1.f,aspect))-depth(point)+radius;
            };
            boom=std::max(boom,sideFit(h.landing,h.landingRadius));
            // Keep a strip of floor at the player's feet for judging depth.
            floorDepth=glm::mix(floorDepth,std::min(floorDepth,glm::mix(.60f,.23f,stance)),shortBall);
            if (shortBall>0 && h.showIntercept) {
                // Allow for the last step towards the net during camera lag.
                const float step=std::clamp(glm::dot(m.players[0].velocity,front)*.10f,0.f,.38f);
                const float nearEdge=depth(h.intercept)-h.interceptRadius-step;
                floorDepth=glm::mix(floorDepth,std::min(floorDepth,nearEdge),shortBall);
                boom=std::max(boom,sideFit(h.intercept,h.interceptRadius));
            }
            // Use the shortest dolly that fits. A distant landing behind a
            // stationary receiver must not shrink the player indefinitely.
            const float behind=glm::smoothstep(.45f,2.4f,-floorDepth);
            const float passed=glm::smoothstep(-.6f,1.4f,-depth(lead));
            float lo=std::max(boom,profile(2.06f,3.1f,3.1f)*narrow/slope);
            float hi=std::max(lo,6.32f/slope+.45f*behind*passed);
            for (int i=0;i<9;++i) {
                const float mid=.5f*(lo+hi);
                const auto range=frame(mid,rise,true);
                if (range.x>range.y || range.y<glm::radians(-22.f)) lo=mid;
                else hi=mid;
            }
            boom=hi;
            response=glm::mix(16.f-3.f*shortBall,8.f,glm::smoothstep(4.6f,6.4f,boom));
        }
        // At a low eye height the near baseline moves up in the frame
        // faster than the distant shuttle. Recover the higher view as the
        // receiver moves back. Reserve the full boom for an overhead pass.
        if (arc>0) {
            const float behind=h.landingRadius+toLanding.z;
            const float lower=glm::smoothstep(.10f,2.65f,behind);
            const float stretch=glm::smoothstep(1.7f,2.8f,behind);
            const float apex=preparing ? 0.f : glm::smoothstep(3.55f,5.1f,lead.y);
            rise=glm::mix(rise,glm::mix(1.35f,.64f-.26f*apex,lower),arc);
            if (preparing) boom=glm::mix(boom,(3.85f+.60f*left)/slope,arc);
            else {
                boom+=arc*(-.44f+apex*(.30f*lower+.40f*stretch));
                // Move in while there is spare room above and below the
                // subjects. Preserve the side margin on a wide diagonal.
                const auto fit=frame(boom,rise,false);
                const float spare=glm::smoothstep(-2.f,2.f,glm::degrees(fit.y-fit.x));
                boom-=.42f*arc*spare*(1.f-stretch);
            }
        }
        boom=std::min(boom,7.2f/slope);
        const float distance=arm.track(hold?arm.value:boom,response,dt,snap);
        const float height=elevation.track(hold?elevation.value:rise,12.f,dt,snap);
        const auto eye=base+right*offset-front*distance+glm::vec3(0,height,0);

        // A soft centre keeps low drives steady. The top and bottom margins
        // start a stronger tilt only when the shuttle approaches a frame edge.
        const float rest=glm::radians(serving ? -14.f : profile(-9.f,-13.5f,-11.5f)-3.f*net);
        float target=rest;
        if (rally) {
            const float angle=std::atan2(aim.y-eye.y,std::max(1.2f,depth(aim)+distance));
            target=std::clamp(glm::mix(rest,angle,.24f),angle-margin(17.8f),angle+margin(15.f));
            if (incoming) {
                const auto range=frame(std::max(distance,boom),rise,false);
                target=std::max(range.x,std::min(range.y,target));
                target=std::max(target,frame(distance,height,false).x);
                // A deep serve starts below eye level. Avoid dipping down
                // towards its landing before tilting up into the arc.
                const float climbing=glm::smoothstep(.10f,1.25f,future.y-ball.y);
                target=glm::mix(target,std::max(target,rest),climbing);
                if (arc>0) {
                    // Match the lead sample to the camera's position after
                    // the tilt spring's lag. Spend the spare vertical margin
                    // on the near rim while keeping the upper HUD clear.
                    const float d=Spring(arm).track(boom,response,.10f,false);
                    const float y=Spring(elevation).track(rise,12.f,.10f,false);
                    const auto predicted=frame(d,y,false);
                    const float pitchGoal=std::max(predicted.x-glm::radians(.63f),
                                                    std::min(predicted.y+glm::radians(2.4f),rest));
                    target=glm::mix(target,pitchGoal,arc);
                }
            }
            target=std::clamp(target,glm::radians(-23.f),glm::radians(12.f+6.f*arc));
        }
        if (preparing) target=glm::mix(rest,glm::radians(-3.f),arc);
        const float pitchSpeed=incoming ? 17.f+2.f*deep-4.f*shortBall : (rally ? 13.f : 8.f);
        const float pitch=tilt.track(hold?tilt.value:target,pitchSpeed,dt,snap);
        const auto shoulderAim=eye+4.f*(front+glm::vec3(0,std::tan(pitch),0));

        if (!initialized) {
            blend=h.shoulderView?1.f:0.f;
            eyeBlend=h.firstPerson?1.f:0.f;
        }
        const bool startEyes=eyeBlend==0;
        advanceBlend(eyeBlend,eyeRate,h.firstPerson,.46f,dt);
        initialized=true;
        blend=std::clamp(blend+(h.shoulderView?dt:-dt)/.55f,0.f,1.f);
        const float t=glm::smoothstep(0.f,1.f,blend);
        displayedFov=glm::mix(fov,shoulderFov,t);
        auto origin=glm::mix(wideEye,eye,t);
        auto look=glm::mix(wideAim,shoulderAim,t);
        // The displayed impact still belongs to the close-up, even when
        // flight speed and the simulation have already switched back.
        focusing=focus && (h.focused || (focusing && focus->impact));
        const bool stroke=focusing && (h.swinging || m.players[0].striking() || focus->impact);
        const bool release=framingStroke && !stroke && dt>0;
        if (release) {
            // Reacquire the ready pose after a miss, or open out to the
            // running court view. A fresh Q can ease in during either move.
            releaseFrom=lastStroke;
            releaseTime=0;
            releaseDuration=focusing?.22f:glm::mix(.66f,.50f,t);
            headroom=0;
            if (!focusing && h.receiver==1) {
                if (m.lastShot==Shot::Lift) headroom=.40f;
                if (m.lastShot==Shot::Precision)
                    headroom=.40f*glm::smoothstep(5.f,12.f,m.shuttle.vel.y);
            }
            if (!focusing) focusBlend=0;
        }
        if (dt>0 && focus && (focusing || (focusBlend>0 && !h.swinging)))
            trackFocus(*focus,h.swinging?h.swingGuard:h.readyGuard(),dt,aspect,
                       snap || release || focusBlend==0,stroke);
        const float push=crossProgress>0?.16f:.30f;
        const float duration=glm::mix(focusing ? push : .37f,.42f,eyeBlend);
        advanceBlend(focusBlend,focusRate,focusing,duration,dt);
        const float close=glm::smoothstep(0.f,1.f,focusBlend);
        // Q overrides either ordinary view. Factor out the eye contribution
        // so a push from first person never detours via the wide camera.
        const float eyes=glm::smoothstep(0.f,1.f,eyeBlend);
        float eyeWeight=(1-close)*eyes;
        if (focusBlend>0) {
            const float weight=close/(close+(1-close)*(1-eyes));
            displayedFov=glm::mix(displayedFov,fov,weight);
            // Match the sight lengths so the pan and dolly ease together.
            look=origin+glm::distance(focusAim,focusEye)*glm::normalize(look-origin);
            origin=glm::mix(origin,focusEye,weight);
            look=glm::mix(look,focusAim,weight);
        }
        if (releaseTime<releaseDuration) releaseStroke(origin,look,eyeWeight,dt);
        if (dt>0) {
            framingStroke=stroke;
            // Save the actual displayed pose, including a partial Q push.
            if (stroke) lastStroke={origin,look,displayedFov,eyeWeight};
        }
        if (eyeBlend>0 || eyeWeight>0)
            blendEyes(m,focus,dt,aspect,snap || startEyes,eyeWeight,origin,look);
        else {
            passSide=0;
            freeLook={0,-9};
        }
        return glm::inverse(glm::lookAt(origin,look,glm::vec3(0,1,0)));
    }
};
} // namespace badminton

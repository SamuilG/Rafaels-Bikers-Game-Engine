#pragma once
#include "Match.hpp"
#include "StrokeFootwork.hpp"
#include "StrokeDetail.hpp"
#include "StrokePreparation.hpp"
#include "StrokeFlow.hpp"
#include "Runtime/Animation/AnimationSystem.hpp"
#include <glm/gtx/quaternion.hpp>

namespace badminton {

// The racket mesh is rigidly skinned to the socket. The string bed is XY;
// its -Z side faces the incoming shuttle in the authored strokes.
inline constexpr glm::vec3 bedCenter{0,.462f,0};
struct BedContact {
    glm::vec3 point; // cork in socket axes, relative to the string centre
    float gap;
    bool touching;
};
inline BedContact measureBed(const glm::mat4& socket,glm::vec3 cork) {
    const auto q=glm::vec3(glm::inverse(socket)*glm::vec4(cork,1))-bedCenter;
    const glm::vec2 uv(q.x/.085f,q.y/.110f); // inside the rim and grommets
    const float gap=std::abs(std::abs(q.z)-flight_detail::radius);
    return {q,gap,q.z<0 && glm::dot(uv,uv)<=1.f && gap<=.005f};
}

// Plan from the incoming cork, pin the real crossing and follow through
// along the stroke's own arc. Never chase the shuttle after impact.
class StrokePoseSolver {
    using Rig=engine::SkeletonInstance;
    using Animation=engine::AnimationSystem;
    enum Joint { Spine, Chest, Clavicle, Shoulder, Elbow, Hand, Count };
    std::array<int,Count> joints{};
    std::array<glm::quat,Count> offsets{};
    int socket=-1;
    engine::TwoBoneIK counterArm{};
    std::unique_ptr<Rig> sample;
    StrokeFootwork footwork;
    stroke::StrokeFlow flow;
    stroke::Tangent tangent{};
    stroke::Rhythm rhythm;
    int freeCollar=-1;
    std::array<int,5> digits{};
    unsigned swing=0;
    Motion plannedMotion=Motion::Ready;
    Guard previousGuard=Guard::Neutral;
    std::optional<unsigned> crossing;
    glm::vec3 reachDirection{};
    unsigned reachStep=0;
    float regain=1;
    bool planned=false;
    float before=0;

    static glm::quat orientation(const Rig& rig,int node) {
        return glm::normalize(glm::quat_cast(glm::mat3(rig.globals[node])));
    }
    static void orient(Rig& rig,int node,glm::quat rotation) {
        const int parent=rig.asset->nodes[node].parentIndex;
        rig.pose[node].rotation=glm::normalize(glm::inverse(orientation(rig,parent))*rotation);
    }
    // Lead the jump with the free arm, then let the authored downswing
    // draw it back. This chain is independent of the contact solve.
    void balance(Rig& rig,const FocusJump& jump,const Athlete& p) {
        if (!jump.active() || counterArm.root<0 || counterArm.mid<0 || counterArm.end<0) return;
        const float t=jump.air();
        counterArm.weight=glm::smoothstep(10.f,37.f,jump.frame)*(1-glm::smoothstep(.53f,.90f,t));
        if (p.striking()) counterArm.weight*=1-glm::smoothstep(0.f,.15f,p.elapsed);
        else counterArm.weight*=glm::smoothstep(0.f,1.f,regain);
        if (counterArm.weight<=0) return;
        Animation::RefreshGlobals(rig);
        const auto shoulder=glm::vec3(rig.globals[counterArm.root][3]);
        counterArm.target=shoulder+glm::vec3(-.248f,.225f,-.474f);
        counterArm.pole=shoulder+glm::vec3(-.62f,-.80f,.15f);
        Animation::SolveChain(rig,counterArm,glm::mat4(1));
    }
    // Rotate the shoulder chain in model space without moving the root
    // or either of the planted feet.
    void lean(Rig& rig,Joint pivot,glm::vec3 point,float effort,float degrees) const {
        const auto origin=glm::vec3(rig.globals[joints[pivot]][3]);
        const auto from=glm::vec3(rig.globals[joints[Shoulder]][3])-origin, to=point-origin;
        if (effort<=0 || glm::length(from)<.001f || glm::length(to)<.001f) return;
        const auto q=glm::rotation(glm::normalize(from),glm::normalize(to));
        const auto turn=glm::slerp(glm::quat(1,0,0,0),q,
            std::min(1.f,glm::radians(degrees)*effort/std::max(.0001f,glm::angle(q))));
        orient(rig,joints[pivot],turn*orientation(rig,joints[pivot]));
        Animation::RefreshGlobals(rig);
    }
    // Guide the extended strings towards the incoming cork. Stay behind
    // it while waiting for input, leaving contact to the stroke solver.
    void trackCork(const Rig& rig,const Match& m) {
        const auto& h=m.hud;
        const auto& p=m.players[0];
        const float dt=m.simulationStep>reachStep ? (m.simulationStep-reachStep)*tick : 0;
        if (m.simulationStep<reachStep || h.focusOffset==glm::vec3{}) reachDirection={};
        reachStep=m.simulationStep;
        if (dt<=0) return;
        // A whiff can finish while Q still holds the extended guard.
        // Ease the extra arm reach back in alongside the guard clip.
        if (p.striking()) {
            if (h.focused || h.jump.active()) regain=0;
            return;
        }
        regain=std::min(1.f,regain+dt/.14f);
        glm::vec3 target{};
        if (h.focused && h.phase==Phase::Rally && h.receiver==0 && !crossing) {
            const auto cork=rotate(m.shuttle.pos-p.pos,-p.turn);
            const auto bed=glm::vec3(rig.globals[socket]*glm::vec4(bedCenter,1))+h.focusOffset;
            const auto delta=cork-bed;
            const float d=glm::length(delta);
            const float approach=(1-glm::smoothstep(1.3f,4.8f,d))*glm::smoothstep(0.f,.6f,-cork.z);
            target=delta*(approach/std::max(.55f,d));
        }
        reachDirection=glm::mix(reachDirection,target,1-std::exp(-8.f*dt));
    }
    void extendGuard(Rig& rig,glm::vec3 shift,glm::vec3 reach) const {
        const auto pos=[&](Joint i){return glm::vec3(rig.globals[joints[i]][3]);};
        const auto shoulder=pos(Shoulder),elbow=pos(Elbow),wrist=pos(Hand);
        auto grip=orientation(rig,joints[Hand]);
        const auto target=wrist+shift+.12f*reach+prep.focusFollow();
        // The wrist contributes a small rotation for the component
        // across the shaft, even when the elbow is already straight.
        const auto bed=glm::vec3(rig.globals[socket]*glm::vec4(bedCenter,1));
        const auto axis=glm::cross(bed-wrist,reach);
        const float amount=glm::length(axis);
        if (amount>.0001f) grip=glm::angleAxis(.50f*amount,axis/amount)*grip;
        const float arm=glm::distance(shoulder,elbow)+glm::distance(elbow,wrist);
        const float need=glm::distance(shoulder,target)-arm;
        const float effort=glm::smoothstep(0.f,focusReach,glm::length(shift))*glm::smoothstep(-.10f,.16f,need);
        // Protract the racket shoulder first. Share the remaining reach
        // with the torso, leaving the arm lengths unchanged.
        lean(rig,Clavicle,target,effort,55);
        lean(rig,Spine,target,effort,14);
        lean(rig,Chest,target,effort,13);
        const auto root=pos(Shoulder);
        if (glm::distance(wrist,shoulder)<.001f || glm::distance(target,root)<.001f) return;
        // Carry the elbow plane with the arm to avoid a pole flip on reversal.
        const auto turn=glm::rotation(glm::normalize(wrist-shoulder),glm::normalize(target-root));
        engine::TwoBoneIK chain{joints[Shoulder],joints[Elbow],joints[Hand]};
        chain.target=target;
        chain.pole=root+turn*(elbow-shoulder);
        Animation::SolveChain(rig,chain,glm::mat4(1));
        orient(rig,joints[Hand],grip);
    }
    // The contact solve supplies the anchor, including on a late reach.
    // A short out-to-in brush replaces the drive's long follow-through.
    struct Brush {
        glm::vec3 wrist{}, pole{};
        glm::quat grip{}, bed{};
    } brush;
    void captureBrush(Rig& rig) {
        Animation::RefreshGlobals(rig);
        brush={glm::vec3(rig.globals[joints[Hand]][3]),glm::vec3(rig.globals[joints[Elbow]][3]),
               orientation(rig,joints[Hand]),orientation(rig,socket)};
    }
    static float brushPhase(float t) {
        return 2*glm::smoothstep(-.056f,.056f,t)-1;
    }
    static glm::vec3 brushPath(float u,bool overhead) {
        return overhead ? glm::vec3(-.028f*u,0,.018f*u*u) : glm::vec3(0,-.065f*u,.026f*u*u);
    }
    void spinNet(Rig& rig,Guard guard,float elapsed) const {
        const float blend=1-glm::smoothstep(.014f,.118f,std::abs(elapsed));
        if (blend<=0) return;
        const bool overhead=guard==Guard::Up;
        const float side=guard==Guard::Left?-1.f:1.f;
        const float u=brushPhase(elapsed);
        // Draw the shaft back in on either side. At full overhead reach
        // the same cut runs across the strings instead, led by the wrist.
        const auto path=brushPath(u,overhead);
        const float sweep=overhead ? .17f*u : side*(.062f*u+.050f*u*u);
        const auto turn=glm::angleAxis(sweep,brush.bed*glm::vec3(0,0,1))*
                        glm::angleAxis(side*.155f*u,brush.bed*glm::vec3(0,1,0));
        const int arm=joints[Shoulder],forearm=joints[Elbow],hand=joints[Hand];
        const auto upper=rig.pose[arm].rotation,lower=rig.pose[forearm].rotation,grip=rig.pose[hand].rotation;
        Animation::RefreshGlobals(rig);
        engine::TwoBoneIK chain{arm,forearm,hand};
        chain.target=brush.wrist+brush.bed*path;
        chain.pole=brush.pole;
        Animation::SolveChain(rig,chain,glm::mat4(1));
        // Roll the forearm about its own axis, keeping wrist position
        // and the racket's rigid grip independent of the elbow swivel.
        const auto axis=glm::normalize(glm::vec3(rig.globals[hand][3]-rig.globals[forearm][3]));
        orient(rig,forearm,glm::angleAxis(side*.13f*u,axis)*orientation(rig,forearm));
        Animation::RefreshGlobals(rig);
        orient(rig,hand,turn*brush.grip);
        rig.pose[arm].rotation=glm::slerp(upper,rig.pose[arm].rotation,blend);
        rig.pose[forearm].rotation=glm::slerp(lower,rig.pose[forearm].rotation,blend);
        rig.pose[hand].rotation=glm::slerp(grip,rig.pose[hand].rotation,blend);
    }

    // Guide is captured on the predicted stroke marker and refreshed on
    // the actual crossing. Store offsets from the shoulder so the approach,
    // lunge and jump continue to move the entire arm together.
    struct Guide {
        glm::vec3 wrist{}, pole{}, target{};
        glm::quat grip{1,0,0,0}, localGrip{1,0,0,0};
    } guide;

    void setGrip(Rig& rig,glm::quat desired,float softLimit,float share=0) const {
        const int elbow=joints[Elbow],hand=joints[Hand];
        const auto axis=glm::normalize(glm::vec3(rig.globals[hand][3]-rig.globals[elbow][3]));
        desired=stroke::limitWrist(desired,axis,softLimit);
        const float turn=stroke::roll(desired*glm::inverse(orientation(rig,hand)),axis);
        auto forearm=glm::angleAxis(turn,axis)*orientation(rig,elbow);
        if (share>0) {
            // Remove excess twist relative to the solved strike. Use sin
            // of the axial rotation so a quaternion sign change is harmless.
            const auto delta=desired*glm::inverse(forearm*guide.localGrip);
            const float twist=2*delta.w*glm::dot(glm::vec3(delta.x,delta.y,delta.z),axis);
            forearm=glm::angleAxis(share*twist,axis)*forearm;
        }
        orient(rig,elbow,forearm);
        Animation::RefreshGlobals(rig);
        orient(rig,hand,desired);
    }

    void solve(Rig& rig,glm::vec3 ball,const stroke::Style& style) {
        const auto pos=[&](Joint i){return glm::vec3(rig.globals[joints[i]][3]);};
        std::array<glm::quat,Count> local;
        for(int i=0;i<Count;++i) local[i]=rig.pose[joints[i]].rotation;
        const auto grip=orientation(rig,joints[Hand]);
        const auto racket=rig.globals[socket];
        const auto wrist=pos(Hand);
        const float length=glm::distance(pos(Shoulder),pos(Elbow))+glm::distance(pos(Elbow),wrist);
        const float reach=length+glm::distance(wrist,glm::vec3(racket*glm::vec4(bedCenter,1)));

        // Share the distance and elevation adjustment before solving the
        // elbow. The original gait and planted toes stay authoritative.
        const float distance=glm::distance(pos(Shoulder),ball);
        const float effort=glm::smoothstep(reach-.22f,reach+.19f,distance);
        lean(rig,Spine,ball,effort,18);
        lean(rig,Chest,ball,effort,16);
        lean(rig,Clavicle,ball,effort,34);
        float reserve=.050f;
        if (style.brush) {
            const float edge=glm::distance(pos(Shoulder),ball)-reach;
            lean(rig,Clavicle,ball,glm::smoothstep(.095f,.12f,edge),6);
            // At full overhead reach, bring the chest under the shuttle
            // and spend part of the elbow reserve before using the rim.
            const float overhead=glm::smoothstep(2.30f,2.75f,ball.y)*glm::smoothstep(.012f,.06f,edge);
            lean(rig,Spine,ball,overhead,13);
            reserve-=.028f*overhead;
        }

        const auto shoulder=pos(Shoulder), ray=ball-shoulder;
        const float extra=std::clamp(glm::length(ray)-reach+reserve,0.f,.095f);
        const auto onBed=bedCenter+glm::vec3(0,extra,-flight_detail::radius);
        const auto lever=glm::vec3(racket*glm::vec4(onBed,1))-wrist;
        const auto localLever=glm::inverse(grip)*lever;
        // Open the strings for a high net interception and keep the
        // racket below the hand on a low scoop. Change pose, never launch.
        const float elevation=std::clamp(ray.y,-.32f,.40f);
        const float tilt=style.net?.42f:style.lift?.23f:0.f;
        auto desired=glm::angleAxis(style.side*elevation*tilt,glm::vec3(0,0,1))*grip;
        engine::TwoBoneIK chain{joints[Shoulder],joints[Elbow],joints[Hand]};
        const auto pole=pos(Elbow)-shoulder;
        const auto from=glm::normalize(pos(Hand)-shoulder);
        // After limiting the wrist, back-solve the grip position once
        // more. A final rotation about the hand alone would miss the cork.
        for (int i=0;i<2;++i) {
            desired=glm::normalize(stroke::aim(style,ray,desired*localLever,length)*desired);
            chain.target=ball-desired*localLever;
            const auto to=chain.target-shoulder;
            chain.pole=shoulder+(glm::length(to)>.001f?glm::rotation(from,glm::normalize(to))*pole:pole);
            Animation::SolveChain(rig,chain,glm::mat4(1));
            if (!i) {
                const auto axis=glm::normalize(pos(Hand)-pos(Elbow));
                const auto adjusted=stroke::limitWrist(desired,axis,1);
                if (std::abs(glm::dot(adjusted,desired))>.999999f) break;
                desired=adjusted;
            }
        }
        setGrip(rig,desired,0);
        for(int i=0;i<Count;++i)
            offsets[i]=glm::normalize(rig.pose[joints[i]].rotation*glm::inverse(local[i]));
        guide={pos(Hand)-shoulder,pos(Elbow)-shoulder,ball,desired,rig.pose[joints[Hand]].rotation};
        if (style.brush) captureBrush(rig);
    }

    void followGuide(Rig& rig,const stroke::Style& style,float t,float weight) const {
        const auto pos=[&](Joint i){return glm::vec3(rig.globals[joints[i]][3]);};
        for(int i=0;i<Count;++i) {
            auto& rot=rig.pose[joints[i]].rotation;
            rot=glm::normalize(glm::slerp(glm::quat(1,0,0,0),offsets[i],weight)*rot);
        }
        if (style.brush) return; // The brush has a separate tangential path.
        Animation::RefreshGlobals(rig);
        const auto shoulder=pos(Shoulder);
        auto palm=orientation(rig,joints[Hand]);
        const float distance=std::abs(t);
        // Blend into the contact path, leaving its tangent free to pass
        // through the shot. A net reply stays out in front for longer.
        const float span=style.net?(t<0?.125f:.205f):style.lift?.104f:.075f;
        const float active=glm::smoothstep(0.f,.22f,weight);
        const float influence=(1-glm::smoothstep(0.f,span,distance))*active;
        auto velocity=tangent.velocity;
        if (style.net) {
            velocity={-.18f*style.side,.42f,-.58f};
            // Very little change in grip during contact. Let the fingers
            // give, then lift the racket off the cork instead of snapping back.
            const float yield=.085f*glm::smoothstep(0.f,.045f,t);
            const auto press=glm::angleAxis(.48f*t+yield,glm::vec3(1,0,0));
            palm=glm::slerp(palm,guide.grip*press,influence);
        } else {
            // Use the action's own forearm rotation through the solved
            // contact. In particular a clear is still rising at release.
            palm=stroke::release(palm,guide.grip,tangent.spin,t,active);
        }

        const float travel=std::clamp(t,-.08f,.085f);
        engine::TwoBoneIK chain{joints[Shoulder],joints[Elbow],joints[Hand]};
        // Blend reach and direction separately. Driving the wrist on a
        // straight tangent at near-full extension used to lock the elbow
        // for several frames and then release it all at once.
        chain.target=shoulder+stroke::arc(pos(Hand)-shoulder,guide.wrist,velocity*travel,influence);
        // Transport both elbow planes to the new wrist direction first.
        // Mixing fixed poles can put the pole on the wrong side of a
        // nearly straight arm in the last few milliseconds of a clear.
        const auto transport=[&](glm::vec3 from,glm::vec3 pole) {
            const auto to=chain.target-shoulder;
            if (glm::length(from)<.001f || glm::length(to)<.001f) return pole;
            return glm::rotation(glm::normalize(from),glm::normalize(to))*pole;
        };
        const auto posePole=transport(pos(Hand)-shoulder,pos(Elbow)-shoulder);
        const auto hitPole=transport(guide.wrist,guide.pole);
        chain.pole=shoulder+glm::mix(posePole,hitPole,influence);
        Animation::SolveChain(rig,chain,glm::mat4(1));
        // Fade the wrist limits at the pin itself, where the contact
        // solve has already applied them and reprojected onto the strings.
        const float share=(style.lift || style.overhead) ? .57f*glm::smoothstep(0.f,.27f,weight)*
            (1-glm::smoothstep(.018f,.125f,t)) : 0.f;
        setGrip(rig,palm,weight*glm::smoothstep(0.f,.045f,distance),share);
    }

    // Add only to the displayed pose. The preview rig used to plan the
    // intercept and the baked collision sweeps never see these rotations.
    void applyDetail(Rig& rig,const Match& m,bool impact) {
        rhythm.advance(m);
        const auto& a=rig.animator;
        const auto d=stroke::detail(m,rhythm,a.currentTime,rig.asset->clips[a.animIndex].duration,impact);
        // All five pivots are children of the palm, siblings of the socket.
        // Opening the outer fingers cannot move the handle or string bed.
        constexpr std::array spread{-.95f,-.15f,.07f,.23f,0.f};
        // Keep the last fingers soft before a short brush. The thumb
        // supports the backhand. P2 owns the squeeze and all of recovery.
        float ready=prep.weight;
        if (m.hud.windingUp() && !impact && !m.contact && take.swing==m.swingId)
            ready=take.weight*(1-glm::smoothstep(0.f,.45f,a.currentTime/std::max(tick,m.strokeMarker())));
        const float soft=prep.guard==Guard::Up ? 0.f : ready*prep.focus*(1-prep.high);
        const std::array brushOpen{.4f,1.f,1.8f,2.2f,prep.guard==Guard::Left?-1.6f:.6f};
        for (int i=0;i<5;++i) {
            const int node=digits[i];
            if (node<0) continue; // also accept an older, rigid glove
            const float angle=glm::radians(d.open[i]+soft*brushOpen[i]);
            auto open=glm::angleAxis(i==4?angle:-angle,glm::vec3(0,1,0))*
                      glm::angleAxis(angle*spread[i],glm::vec3(0,0,1));
            rig.pose[node].rotation=glm::normalize(rig.asset->rest[node].rotation*open);
        }
        if (impact) return;
        applyRotations(rig,d);
    }

    void applyRotations(Rig& rig,const stroke::Detail& d) const {
        Animation::RefreshGlobals(rig);
        const auto add=[&](int node,glm::vec3 degrees) {
            if (node<0) return;
            const float angle=glm::length(degrees);
            if (angle<1e-5f) return;
            const auto parent=orientation(rig,rig.asset->nodes[node].parentIndex);
            const auto axis=glm::inverse(parent)*(degrees/angle);
            auto& local=rig.pose[node].rotation;
            local=glm::normalize(glm::angleAxis(glm::radians(angle),axis)*local);
        };
        add(joints[Spine],d.spine);
        add(joints[Chest],d.chest);
        add(neck,d.neck);
        add(joints[Clavicle],d.collar);
        add(joints[Shoulder],d.upper);
        add(joints[Elbow],d.lower);
        add(joints[Hand],d.hand);
        add(freeCollar,d.freeCollar);
        add(counterArm.root,d.freeUpper);
        add(counterArm.mid,d.freeLower);
        add(counterArm.end,d.freeHand);
    }

    // Save just the last displayed receive pose. A click can arrive
    // halfway through the read, including a one-tick late interception.
    stroke::Preparation prep;
    struct ReceiveStart {
        unsigned swing=0;
        float weight=0;
        bool ready=false;
        unsigned step=0;
        float lead=0;
        glm::vec3 cue{};
        glm::vec3 arm{},pole{};
        glm::quat hand{1,0,0,0};
        std::array<glm::quat,Count+4> local{};
    } take;

    // A running player can press one frame before the cue. Its forecast
    // includes the player's velocity and turn, unlike the stationary Q
    // volume. Keep it only for this same-side, short net approach.
    std::optional<footwork_detail::StrokeApproach> receiveApproach(const Match& m) const {
        if (auto locked=footwork.approach(m)) return locked;
        const auto& h=m.hud;
        const auto& p=m.players[0];
        if (!h.windingUp() || h.focused || h.swingGuard==Guard::Up || h.swingGuard!=prep.guard ||
            m.contact || h.receiver!=0 || h.phase!=Phase::Rally || !stroke::style(m).net ||
            take.swing!=m.swingId || take.weight<=0 || take.ready || take.lead<=0 ||
            p.dash.active() || h.jump.active()) return {};
        const float entry=take.lead-(m.simulationStep-take.step)*tick;
        const float marker=std::max(m.strokeMarker(),p.elapsed+entry);
        if (marker>m.strokeMarker()+footwork_detail::StrokeApproach::sweepTail+.00001f) return {};
        // The player can also click AFTER the cue. Carry the forecast
        // from zone entry to the marker along the incoming flight.
        const int first=h.pathNext-1+int(std::round(entry/tick));
        const int last=h.pathNext-1+int(std::round((marker-p.elapsed)/tick));
        auto point=take.cue;
        if (first>=0 && last>first && last<int(h.trajectory.size()))
            point+=rotate(h.trajectory[last]-h.trajectory[first],-p.turn);
        return footwork_detail::StrokeApproach{point,marker};
    }

    void prepareReceive(Rig& rig,const Match& m,bool impact) {
        const auto& player=m.players[0];
        const auto& h=m.hud;
        if (impact || (player.striking() && (m.contact || !h.windingUp()))) {
            take={};
            return;
        }
        const auto ids=std::array{joints[Spine],joints[Chest],joints[Clavicle],joints[Shoulder],
            joints[Elbow],joints[Hand],freeCollar,counterArm.root,counterArm.mid,counterArm.end};
        const int pelvis=rig.asset->nodes[joints[Spine]].parentIndex;
        if (player.striking()) {
            if (take.weight<=0 || take.swing!=m.swingId) return;
            const auto approach=receiveApproach(m);
            const float marker=approach ? approach->marker : m.strokeMarker();
            const float phase=rig.animator.currentTime/std::max(tick,marker);
            // A late retarget or a just-switched guard can still start
            // here, but only a known interception can guide the full arc.
            const bool net=(take.ready || approach) && h.swingGuard==prep.guard &&
                (prep.guard!=Guard::Up || h.swingSpin) && stroke::style(m).net;
            const float blend=net ? 1-glm::smoothstep(.045f,.85f,phase)
                                  : 1-glm::smoothstep(0.f,.49f,phase);
            const float strength=glm::smoothstep(0.f,.16f,take.weight);
            const float keep=blend*strength;
            // Keep sighting the shuttle while the racket elbow loads.
            // The free arm gathers slightly later during a high return.
            const float balance=stroke::style(m).overhead
                ? glm::mix(keep,strength*(1-glm::smoothstep(.10f,.64f,phase)),prep.high) : keep;
            const float steer=net && planned ? strength*(1-glm::smoothstep(.64f,.97f,phase)) : 0;
            const float reach=net && planned && h.swingSpin ? strength : steer;
            if (keep<=0 && reach<=0 && balance<=0) return;
            Animation::RefreshGlobals(rig);
            const auto hip=orientation(rig,pelvis);
            const auto grip=orientation(rig,joints[Hand]);
            for (size_t i=0;i<ids.size();++i) if (ids[i]>=0) {
                auto& q=rig.pose[ids[i]].rotation;
                q=glm::normalize(glm::slerp(q,i?take.local[i]:glm::inverse(hip)*take.local[i],i>=Count?balance:keep));
            }
            // Interpolate the palm in model space. Summing twists from
            // the chest, arm and wrist would wind the head back up.
            Animation::RefreshGlobals(rig);
            auto palm=glm::slerp(grip,take.hand,keep);
            if (reach>0) {
                // A net shot is already presented. Move from that elbow
                // plane directly to the planned grip without reloading
                // the drive clip. Leave the cut and pin to spinNet.
                const float u=glm::smoothstep(.02f,.9f,phase);
                const auto root=glm::vec3(rig.globals[joints[Shoulder]][3]);
                engine::TwoBoneIK arm{joints[Shoulder],joints[Elbow],joints[Hand]};
                // Lead the slicing path by its tangent, preserving the
                // loaded elbow even while the lunge is still arriving.
                const float t=rig.animator.currentTime-marker;
                const auto tangent=h.swingSpin ? brush.bed*brushPath(brushPhase(t),prep.guard==Guard::Up) : glm::vec3{};
                arm.target=root+stroke::arc(take.arm,guide.wrist,tangent,u);
                arm.pole=root+glm::mix(take.pole,guide.pole,u);
                arm.weight=reach;
                Animation::SolveChain(rig,arm,glm::mat4(1));
                palm=glm::slerp(palm,glm::slerp(take.hand,guide.grip,u),steer);
            }
            orient(rig,joints[Hand],palm);
            return;
        }

        const float w=prep.weight;
        take.weight=w;
        if (w<=0) return;
        Animation::RefreshGlobals(rig);
        const auto pos=[&](int node){return glm::vec3(rig.globals[node][3]);};
        const auto grip=orientation(rig,joints[Hand]);
        const auto pose=stroke::receivingPose(prep.guard,prep.ball,pos(joints[Shoulder]),prep.high,prep.focus);
        const auto turn=glm::angleAxis(w*pose.turn,glm::vec3(0,1,0));
        orient(rig,joints[Chest],turn*orientation(rig,joints[Chest]));
        Animation::RefreshGlobals(rig);
        lean(rig,Clavicle,prep.ball,w*pose.reach,22);
        const auto shoulder=pos(joints[Shoulder]);
        engine::TwoBoneIK arm{joints[Shoulder],joints[Elbow],joints[Hand]};
        arm.weight=w*(1-prep.focus*(prep.guard==Guard::Up?1.f:prep.high));
        arm.target=shoulder+pose.arm;
        arm.pole=shoulder+pose.pole;
        Animation::SolveChain(rig,arm,glm::mat4(1));
        setGrip(rig,glm::slerp(grip,pose.grip(),arm.weight),.18f*arm.weight);
        if (counterArm.root>=0 && counterArm.mid>=0 && counterArm.end>=0 && !h.jump.active()) {
            const auto root=pos(counterArm.root);
            counterArm.weight=w*.86f;
            counterArm.target=root+pose.balance;
            counterArm.pole=root+glm::vec3(-.65f,-.74f,.47f);
            Animation::SolveChain(rig,counterArm,glm::mat4(1));
        }
        Animation::RefreshGlobals(rig);
        take.swing=m.swingId+1;
        const auto& beat=h.beats[int(prep.guard)];
        take.ready=beat.ready;
        take.step=m.simulationStep;
        take.lead=beat.active ? std::ceil(beat.seconds/tick)*tick : prep.untilEntry;
        take.cue=beat.active ? beat.local : prep.ball;
        take.hand=orientation(rig,joints[Hand]);
        take.arm=pos(joints[Hand])-shoulder;
        take.pole=pos(joints[Elbow])-shoulder;
        for (size_t i=0;i<ids.size();++i)
            if (ids[i]>=0) take.local[i]=rig.pose[ids[i]].rotation;
        take.local[0]=orientation(rig,joints[Spine]);
    }

    // A second button can turn a drive into a smash partway through
    // the same wind-up. Blend from the last displayed upper body, since
    // advancing the old clip at the incoming clip's catch-up speed skips
    // ahead. The legs, the new IK plan and the actual hit stay live.
    struct JoinPose {
        unsigned swing=0;
        float fraction=0;
        bool saved=false;
        std::array<glm::quat,Count+4+5+2> local{};
        float strength(const Match& m,const ReceiveStart& take) const {
            if (!saved || swing!=m.swingId || !m.hud.windingUp() || !m.hud.swingAttack ||
                m.hud.swingPrecision || m.contact || fraction>=1.f) return 0;
            const float ready=take.swing==m.swingId ? take.weight : 0.f;
            return std::max(ready,glm::smoothstep(.18f,.37f,fraction));
        }
    } join;
    void blendJoin(Rig& rig,const Match& m,bool impact) {
        const auto& h=m.hud;
        if (impact || !h.windingUp() || h.swingPrecision || m.contact) {
            join.saved=false;
            return;
        }
        const float phase=rig.animator.currentTime/m.strokeMarker();
        const auto pelvis=orientation(rig,rig.asset->nodes[joints[Spine]].parentIndex);
        // Carry the neck and head with the chest through a drive-to-smash
        // change. The live shuttle look is applied once, after this blend.
        const std::array nodes{joints[Spine],joints[Chest],joints[Clavicle],joints[Shoulder],
            joints[Elbow],joints[Hand],freeCollar,counterArm.root,counterArm.mid,counterArm.end,
            digits[0],digits[1],digits[2],digits[3],digits[4],neck,head};
        if (!h.swingAttack) {
            join.saved=true;
            join.swing=m.swingId;
            join.fraction=phase;
            for (size_t i=0;i<nodes.size();++i)
                if (nodes[i]>=0) join.local[i]=rig.pose[nodes[i]].rotation;
            // The hips are still blending the lunge/jump. Keep the
            // cached spine in model space to avoid inheriting their snap.
            join.local[0]=pelvis*join.local[0];
            return;
        }
        const float strength=join.strength(m,take);
        if (strength<=0) return;
        const float end=std::min(1.f,join.fraction+.56f);
        if (phase>=end) return;
        const float weight=strength*(1-glm::smoothstep(join.fraction,end,phase));
        if (weight<=0) return;
        for (size_t i=0;i<nodes.size();++i) if (nodes[i]>=0) {
            auto& q=rig.pose[nodes[i]].rotation;
            const auto source=i?join.local[i]:glm::inverse(pelvis)*join.local[i];
            q=glm::normalize(glm::slerp(q,source,weight));
        }
    }

    int neck=-1, head=-1;
    glm::vec2 gaze{};
    unsigned gazeStep=0;

    // Yaw of the visible bones, not the actor transform used by the
    // simulation, camera and reach volumes. Some guards already turn the
    // shoulders by more than forty degrees before we take a single step.
    static float heading(const Rig& rig,int node) {
        const auto forward=-glm::vec3(rig.globals[node][2]);
        return std::atan2(-forward.x,-forward.z);
    }
    void carryGuard(Rig& rig,const Match& m,float fade) const {
        const auto& run=footwork.runningGuard();
        const auto& facing=run.facing;
        if (fade<=0 || (run.weight==0 && facing.chest.weight==0 && facing.eyes.weight==0)) return;
        Animation::RefreshGlobals(rig);
        const float turn=fade*facing.chest.offset(heading(rig,joints[Chest]));
        const float glance=head<0 ? 0.f : fade*facing.eyes.offset(heading(rig,head));
        if (run.weight>0) {
            applyRotations(rig,run.pose(m.hud.stanceBlend,fade));
            Animation::RefreshGlobals(rig);
        }
        // All turns are about the same vertical axis, in the same
        // pre-turn model frame. The partial turns add along each chain.
        const auto yaw=[&](int node,float angle) {
            if (node<0) return;
            const int parent=rig.asset->nodes[node].parentIndex;
            const auto axis=glm::inverse(orientation(rig,parent))*glm::vec3(0,1,0);
            auto& local=rig.pose[node].rotation;
            local=glm::normalize(glm::angleAxis(angle,axis)*local);
        };
        // Keep the lumbar spine between pelvis and chest even if the
        // authored guard was facing the opposite sideline.
        const int hips=rig.asset->nodes[joints[Spine]].parentIndex;
        const float middle=glm::mix(heading(rig,hips),heading(rig,joints[Chest])+turn,.55f);
        const float waist=glm::mix(.57f*turn,middle-heading(rig,joints[Spine]),fade*facing.chest.weight);
        yaw(joints[Spine],waist);
        yaw(joints[Chest],turn-waist);
        yaw(neck,glance-turn);
        // Keep the racket in its selected sector when travelling away
        // from it. Share the compensation along the arm, not just the wrist.
        const float across=turn<0 ? run.guard.y : run.guard.z;
        yaw(joints[Shoulder],-turn*(.41f+.33f*across));
        yaw(joints[Elbow],-turn*(.22f+.14f*across));
        yaw(joints[Hand],-turn*(.18f-.14f*across));
        yaw(counterArm.root,-turn*.18f);
        Animation::RefreshGlobals(rig);
    }

    void lookAtShuttle(Rig& rig,const Match& m,bool impact) {
        if (neck<0 || head<0) return;
        if (m.simulationStep<gazeStep) gaze={};
        Animation::RefreshGlobals(rig);
        const auto& p=m.players[0];
        const auto target=impact && m.contact
            ? rotate(m.contact->cork-m.contact->base,-m.contact->turn)
            : rotate(m.shuttle.pos-p.pos,-p.turn);
        const auto dir=target-glm::vec3(rig.globals[head][3]);
        const float dt=std::min(.1f,(m.simulationStep-gazeStep)*tick);
        gazeStep=m.simulationStep;
        glm::vec2 desired{};
        if ((m.hud.phase==Phase::Rally || m.hud.phase==Phase::Feeding) && dir.z<0) {
            const float ahead=glm::smoothstep(0.f,.45f,-dir.z);
            const float yaw=std::atan2(-dir.x,-dir.z);
            const float pitch=std::atan2(dir.y,glm::length(glm::vec2(dir.x,dir.z)));
            desired=ahead*glm::vec2(std::clamp(.70f*yaw,-.64f,.64f),std::clamp(.72f*pitch,-.39f,.68f));
        }
        gaze=glm::mix(gaze,desired,1-std::exp(-13.f*dt));
        const auto look=glm::angleAxis(gaze.x,glm::vec3(0,1,0))*glm::angleAxis(gaze.y,glm::vec3(1,0,0));
        const auto drift=glm::slerp(glm::quat(1,0,0,0),look,.38f);
        orient(rig,neck,drift*orientation(rig,neck));
        Animation::RefreshGlobals(rig);
        orient(rig,head,look*glm::inverse(drift)*orientation(rig,head));
    }

public:
    void bind(const Rig& rig) {
        const auto& asset=*rig.asset;
        socket=asset.FindNode("RacketSocket");
        neck=asset.FindNode("Neck");
        head=asset.FindNode("Head");
        freeCollar=asset.FindNode("LeftShoulder");
        digits={asset.FindNode("RightIndex"),asset.FindNode("RightMiddle"),asset.FindNode("RightRing"),
                asset.FindNode("RightLittle"),asset.FindNode("RightThumb")};
        counterArm={asset.FindNode("LeftUpperArm"),asset.FindNode("LeftLowerArm"),asset.FindNode("LeftHand")};
        joints={asset.FindNode("Spine"),asset.FindNode("Chest"),asset.FindNode("RightShoulder"),
                asset.FindNode("RightUpperArm"),asset.FindNode("RightLowerArm"),asset.FindNode("RightHand")};
        for(int node:joints) if(!asset.Valid(node) || !asset.Valid(asset.nodes[node].parentIndex)) return;
        sample=std::make_unique<Rig>(rig.asset);
        flow.bind(*sample,{joints[Spine],joints[Chest],joints[Clavicle],joints[Shoulder],
            joints[Elbow],joints[Hand],freeCollar,counterArm.root,counterArm.mid,counterArm.end,
            asset.FindNode("Hips")});
        footwork.bind(rig);
    }
    void startFade(engine::Animator& a) { flow.startFade(a); }
    void reset() {
        planned=false;
        previousGuard=Guard::Neutral;
        crossing.reset();
        reachDirection={};
        reachStep=0;
        regain=1;
        gaze={};
        gazeStep=0;
        rhythm={};
        prep={};
        take={};
        join={};
        flow.reset();
        footwork.reset();
    }
    void modify(Rig& rig,const Match& match,bool impact) {
        if (!sample) return;
        flow.apply(rig,*sample,match,impact,join.strength(match,take));
        modifyStroke(rig,match,impact);
        applyDetail(rig,match,impact);
        prepareReceive(rig,match,impact);
        blendJoin(rig,match,impact);
        lookAtShuttle(rig,match,impact);
    }
private:
    void modifyStroke(Rig& rig,const Match& match,bool impact) {
        footwork.modify(rig,match,impact);
        auto player=match.players[0];
        // The wrist and its IK release follow the pose actually on screen.
        if (player.striking()) player.elapsed=rig.animator.currentTime;
        if (!impact) carryGuard(rig,match,player.striking()?1-glm::smoothstep(0.f,.10f,player.elapsed):1.f);
        // During a fast release and re-lock, carry the grip around the
        // face in a short arc instead of straight across the chest. This
        // lets the close-up clear the head without a steep camera swing.
        const auto guard=match.hud.readyGuard();
        if (crossing && (match.simulationStep<*crossing ||
            (match.simulationStep-*crossing)*tick>=.25f)) crossing.reset();
        if (guard!=Guard::Neutral && previousGuard!=Guard::Neutral &&
            (guard==Guard::Left)!=(previousGuard==Guard::Left) &&
            (match.hud.focused || match.hud.focusOffset!=glm::vec3{}) && !player.striking() && !crossing)
            crossing=match.simulationStep;
        previousGuard=guard;
        prep.advance(match,crossing.has_value());
        trackCork(rig,match);
        // Fade the guard extension through the first part of the wind-up.
        // Impact always starts from the original stroke and uses its own IK.
        if (!impact && (!player.striking() || match.hud.swinging)) {
            const float weight=player.striking()?1.f-glm::smoothstep(0.f,.075f,player.elapsed)
                                                :glm::smoothstep(0.f,1.f,regain);
            auto shift=match.hud.focusOffset;
            if (crossing) {
                const float t=(match.simulationStep-*crossing)*tick;
                const float arc=glm::smoothstep(0.f,.105f,t)*(1-glm::smoothstep(.16f,.25f,t));
                const float chest=rig.globals[joints[Chest]][3].y;
                const float wrist=rig.globals[joints[Hand]][3].y;
                const float lift=std::clamp(chest+.41f-wrist,0.f,.48f);
                shift+=glm::vec3(0,lift,-.08f)*arc;
            }
            shift*=weight;
            const auto reach=reachDirection*(weight*glm::smoothstep(0.f,focusReach,glm::length(match.hud.focusOffset)));
            if (glm::dot(shift,shift)>1e-10f) extendGuard(rig,shift,reach);
        }
        balance(rig,impact?match.contact->jump:match.hud.jump,player);
        auto target=match.strikeTarget();
        const auto approach=receiveApproach(match);
        if (approach) target=target ? glm::mix(approach->cork,*target,match.reachWeight(true)) : approach->cork;
        const auto preview=footwork.previewCork();
        if (!target && !impact) target=preview;
        if (!target) {
            planned=false;
            // Without an intercept, brush relative to the authored swing.
            if (match.hud.swinging && match.hud.swingSpin) {
                captureBrush(rig);
                spinNet(rig,match.hud.swingGuard,player.elapsed-match.strokeMarker());
            }
            return;
        }
        if (swing!=match.swingId || plannedMotion!=player.motion) {
            planned=false;
            swing=match.swingId;
            plannedMotion=player.motion;
        }
        const auto style=stroke::style(match);
        const float marker=match.contact?match.contact->elapsed:approach?approach->marker:match.strokeMarker();
        if (!planned || (impact && std::abs(marker-match.strokeMarker())>.0001f))
            tangent=flow.measure(*sample,rig.animator.animIndex,marker);
        if (impact) {
            before=glm::length(measureBed(rig.globals[socket],*target).point);
            solve(rig,*target,style);
            planned=true;
            return;
        }
        const float phase=player.elapsed-marker;
        // Late hits have less clip left. Finish the correction before unlock.
        const float release=std::min(style.recovery,std::max(tick,match.hud.recoveryTotal*Match::swingTempo));
        float weight=match.contact ? 1.f-glm::smoothstep(0.f,release,phase)
                                   : match.reachWeight(true);
        if (approach) weight=glm::smoothstep(0.f,marker,player.elapsed);
        // On a moving overhead, the legal sweep can meet the cork just
        // two ticks before the marker. Plan the same wrist release from
        // the approach preview, then pin to the measured crossing above.
        if (preview && !match.contact) {
            weight=std::max(weight,glm::smoothstep(-.155f,0.f,phase));
            weight*=footwork_detail::OverheadSteps::withdrawal(match);
        }
        if (weight<=0) return;
        if (!planned || (!match.contact && glm::distance(*target,guide.target)>.015f)) {
            sample->animator.Play(rig.asset->clips,rig.animator.animIndex);
            sample->animator.currentTime=marker;
            Animation::EvaluatePreview(*sample,glm::mat4(1));
            footwork.preview(*sample);
            solve(*sample,*target,style);
            planned=true;
        }
        followGuide(rig,style,phase,weight);
        if (style.brush) spinNet(rig,match.hud.swingGuard,phase);
    }
public:
    void measure(const Rig& rig,Match& match) const {
        const auto target=match.strikeTarget();
        if (!sample || !target || !match.contact) return;
        const auto result=measureBed(rig.globals[socket],*target);
        auto& hud=match.hud;
        hud.contactMeasured=true;
        hud.faceBefore=before;
        hud.faceAfter=glm::length(result.point);
        hud.planeGap=result.gap;
        hud.stringHit=result.touching;
    }
};

} // namespace badminton

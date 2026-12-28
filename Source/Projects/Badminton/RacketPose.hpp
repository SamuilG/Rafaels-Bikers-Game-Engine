#pragma once

#include "RacketMatch.hpp"
#include "RacketFootwork.hpp"
#include "Guard.hpp"
#include "StrokeWrist.hpp"
#include "Runtime/Animation/AnimationSystem.hpp"
#include <stdexcept>

namespace badminton::racket {

// The bout owns the clock and the feet on the court. Sample each athlete's
// original clips against that clock, then steer the rigidly held racket.
struct Pose {
    using Rig=engine::SkeletonInstance;
    using Animation=engine::AnimationSystem;

    void reset() { *this=Pose{}; }

    void present(Rig& actor,const Profile& profile,const Fighter& p,const Fighter& enemy,float dt,bool frozen) {
        const auto& asset=*actor.asset;
        const bool first=arm.root<0;
        if (first) {
            spine=asset.FindNode("Spine");
            chest=asset.FindNode("Chest");
            head=asset.FindNode("Head");
            socket=asset.FindNode("RacketSocket");
            arm={asset.FindNode("RightUpperArm"),asset.FindNode("RightLowerArm"),asset.FindNode("RightHand")};
            offHand={asset.FindNode("LeftUpperArm"),asset.FindNode("LeftLowerArm"),asset.FindNode("LeftHand")};
            for (int node:{spine,chest,head,socket,arm.root,arm.mid,arm.end,offHand.root,offHand.mid,offHand.end})
                if (!asset.Valid(node)) throw std::runtime_error("Missing racket duel joint");
        }
        elapsed=frozen?0.f:dt;
        const float speed=glm::length(p.velocity);
        const bool moving=p.move==Move::Slip || (p.move==Move::Ready && speed>.15f);
        auto motion=moving?Motion::Move:Motion::ReadyHigh;
        if (p.free && p.move==Move::Ready) motion=Motion::Move;
        if (p.move==Move::Tap || p.move==Move::Drive) motion=directMotion(p.guard,p.move==Move::Drive,true);
        if (p.move==Move::Smash) motion=attackMotion(p.guard,true);
        if (p.move==Move::Sweep) motion=directMotion(p.guard,true,true);
        if (p.move==Move::Shove) motion=Motion::HighUpDrive;
        const bool settled=p.move==Move::Ready && enemy.move==Move::Out;
        const auto name=guardClip(motion,(p.free && p.move==Move::Ready) || settled?Guard::Neutral:p.guard,true);
        auto& a=actor.animator;
        const bool changed=first || previous!=p.move || p.age<age;
        if (changed || a.animIndex<0 || asset.clips[a.animIndex].name!=name) {
            guardWeight=0;
            // Fade the raw clip and the procedural corrections independently.
            // Otherwise a grab interrupted by a hit snaps back to ready.
            if (!solved.empty()) {
                transition=0;
                blendTime=p.move==Move::Parry?.057f:p.move==Move::Stagger?.135f:
                          p.attacking() && p.move!=Move::Grip?.132f:.116f;
            }
            const float fade=p.attacking()?.089f:p.move==Move::Stagger?.123f:p.move==Move::Recoil?.084f:.124f;
            if (!a.Play(asset.clips,name,first?0.f:fade))
                throw std::runtime_error("Missing racket duel animation");
            if (a.Fading() && !previousClip.empty()) a.fade.snapshot=previousClip;
        }
        a.playing=!frozen;
        a.speed=0;
        a.looping=!p.attacking() || p.move==Move::Grip;
        if (p.attacking() && p.move!=Move::Grip) {
            const auto& d=spec(p.move);
            const auto& c=profile[int(motion)];
            // A badminton clear/smash crosses the opponent's height just
            // after the overhead marker. Match the descending part of its arc.
            const float down=motion==Motion::HighUpSmash?.05f:motion==Motion::HighUpClear?.10f:0.f;
            const float strike=std::min(c.hit+down,c.duration);
            if (p.age<d.hit) {
                const float u=float(p.age)/d.hit;
                a.currentTime=strike*u*(.72f+.28f*u*u*u);
            } else {
                const float u=float(p.age-d.hit)/(d.duration-d.hit);
                a.currentTime=glm::mix(strike,c.duration,u);
            }
            // A blocked stroke and the matching guard meet at one point.
            // Once the strike lands, never follow the victim's knockback.
            if (changed || age<d.hit) {
                const auto relative=badminton::rotate(enemy.pos-p.pos,-p.yaw);
                const float gap=glm::length(relative);
                const bool block=blade(p.move) && enemy.guard==incoming(p.guard) && !enemy.free &&
                    (enemy.move==Move::Recoil || enemy.parrying() ||
                     (enemy.move==Move::Ready && enemy.guardDelay<=d.hit-p.age && !enemy.tired && p.move!=Move::Smash));
                // The feet have committed. The racket can still cover a small
                // lateral error if the other athlete moved across the line.
                const float adjust=std::clamp(relative.x,-.26f,.26f);
                const glm::vec3 body(.12f*side(p.guard)+adjust,p.move==Move::Shove?1.24f:p.guard==Guard::Up?1.54f:1.14f,
                                     -std::clamp(-relative.z-.19f,.65f,1.31f));
                const float parry=block?1-glm::smoothstep(d.reach,d.reach+.14f,gap):0;
                const bool cross=enemy.attacking() && enemy.untilHit()==p.untilHit() && gap<std::min(d.reach,spec(enemy.move).reach);
                const auto aim=cross ? glm::vec3(.5f*adjust,1.28f,-gap*.5f) :
                    glm::mix(body,intercept(p.guard,gap)+glm::vec3(.5f*adjust,0,0),parry);
                // A last-moment change of guard must not teleport the racket.
                const float step=.11f*std::max(0,p.age-age);
                const float offset=glm::distance(aim,impact);
                if (changed || offset<=step) impact=aim;
                else impact+=step*(aim-impact)/offset;
            }
        } else {
            const float period=asset.clips[a.animIndex].duration;
            if (period>0 && !frozen) {
                const float rate=moving?std::clamp(speed*.54f,.65f,1.95f):1.f;
                phase=std::fmod(phase+dt*rate/period,1.f);
            }
            a.currentTime=phase*period;
            float guard=0;
            const auto& shot=spec(enemy.move);
            if (!p.free && p.move==Move::Ready && enemy.untilHit()>=0 && blade(enemy.move) && enemy.move!=Move::Smash &&
                p.guard==incoming(enemy.guard) && p.guardDelay<=shot.hit-enemy.age && !p.tired) {
                const float gap=glm::distance(enemy.pos,p.pos);
                guard=glm::smoothstep(-18.f,-1.f,float(enemy.age-shot.hit))*
                      (1-glm::smoothstep(shot.reach,shot.reach+.14f,gap));
            }
            if (!frozen) guardWeight+=std::clamp(guard-guardWeight,-dt*12,dt*12);
        }
        // Filter continuously across lane switches and attack interruptions.
        const float mix=first?1.f:1.f-std::exp(-elapsed*20);
        const bool brace=(p.move==Move::Ready || p.move==Move::Slip || p.move==Move::Parry) && !p.free && !settled;
        guardBlend=glm::mix(guardBlend,brace?1.f:0.f,mix);
        stance=glm::mix(stance,side(p.guard),mix);
        const float contact=p.move==Move::Grip?glm::smoothstep(.14f,.87f,float(p.age)/spec(p.move).hit):
            p.move==Move::Hold?1.f:p.move==Move::Throw?1-glm::smoothstep(0.f,.55f,float(p.age)/p.duration()):0.f;
        grab=glm::mix(grab,contact,mix);
        if (p.move==Move::Stagger && changed) hitSide=side(enemy.guard);
        age=p.age;
        previous=p.move;
    }

    void modify(Rig& rig,const Fighter& p,const Fighter& enemy) {
        if (arm.root<0) return;
        if (elapsed==0 && !solved.empty()) {
            rig.pose=solved;
            return;
        }
        // Keep pre-IK data for the next fade. Applying the same correction
        // to a blended, already-solved shoulder would accumulate rotations.
        previousClip=rig.pose;
        feet.apply(rig,p,elapsed);
        const auto& d=spec(p.move);
        const float u=float(p.age)/std::max(1,p.stun?p.stun:d.duration);
        const auto pulse=[u](float peak) {
            return glm::smoothstep(0.f,peak,u)*(1-glm::smoothstep(peak,1.f,u));
        };
        const float lane=side(p.guard);
        const bool winner=enemy.move==Move::Out && p.move==Move::Ready;
        if (guardBlend>.001f) {
            // Turn the shirt front more squarely to the opponent. Keep the
            // weapon to the right of the sight line in the overhead guard.
            const float turnIn=.51f-.22f*std::abs(stance)+.10f*stance;
            turn(rig,spine,guardBlend*glm::vec3(-.085f,turnIn,0));
            Animation::RefreshGlobals(rig);
        }
        if (p.attacking() && p.move!=Move::Grip) {
            const float t=float(p.age-d.hit)/hz;
            const float strength=p.move==Move::Tap?.62f:p.move==Move::Smash?1.25f:1.f;
            const float load=glm::smoothstep(0.f,.38f*d.hit,float(p.age))*(1-glm::smoothstep(-.24f,-.04f,t));
            const float strike=glm::smoothstep(-.21f,0.f,t)*(1-glm::smoothstep(.03f,.23f,t));
            turn(rig,spine,{strength*(.10f*load-.20f*strike),-.24f*lane*load*strength,0});
            if (strike>0) {
                auto target=impact;
                if (p.move!=Move::Shove) {
                    target.x-=lane*t*(p.move==Move::Sweep?6.1f:3.7f);
                    target.y+=t*(lane==0?-3.8f:p.move==Move::Drive?1.6f:-.9f);
                }
                target.z+=8*t*t-.52f*t;
                reach(rig,target,strike);
            }
        } else if (p.move==Move::Stagger) {
            const float hit=pulse(.19f);
            const float twist=hitSide*hit;
            turn(rig,spine,{.28f*hit,-.32f*twist,.16f*twist});
            turn(rig,chest,{.14f*hit,0,.09f*twist});
            turn(rig,arm.root,{-.52f*hit,0,.20f*hit});
        } else if (p.move==Move::Slip) {
            const auto step=badminton::rotate(p.heading,-p.yaw);
            turn(rig,spine,pulse(.31f)*glm::vec3(-.24f+.16f*step.z,0,-.34f*step.x));
        } else if (p.move==Move::Out) {
            const float slump=glm::smoothstep(.12f,.85f,u);
            turn(rig,spine,{.24f*pulse(.11f)-.64f*slump,.15f*slump,-.17f*slump});
            turn(rig,chest,{-.33f*slump,0,0});
            reach(rig,{.43f,.158f,-.65f},slump);
        } else if (p.move==Move::Grip || p.move==Move::Hold) {
            turn(rig,spine,{-.34f*grab,-.22f*grab,-.045f*grab});
            reach(rig,{.62f,1.15f,-.40f},grab*.83f);
        } else if (p.move==Move::Throw) {
            const float s=glm::dot(p.heading,rightOf(forwardOf(p.yaw)));
            turn(rig,spine,pulse(.38f)*glm::vec3(-.29f,-s*.74f,.16f*s));
            reach(rig,{.57f,.72f,-.62f},pulse(.38f));
        } else if (p.move==Move::Caught) {
            turn(rig,spine,{-.31f,.34f,.11f});
            reach(rig,{.45f,.83f,-.54f},.91f);
        } else if (p.move==Move::Recoil) {
            turn(rig,chest,{.17f*pulse(.29f),-.11f*lane*pulse(.31f),0});
        } else if (winner) {
            // Relax the hitting arm after the last follow-through. Keep the
            // racket clear of the grounded athlete and the court.
            const float rest=glm::smoothstep(0.f,.40f,float(p.age)/hz);
            turn(rig,spine,{.035f,.32f,0});
            reach(rig,{.66f,1.12f-.50f*rest,-.41f+.28f*rest},1.f);
        } else if (p.move==Move::Parry || p.move==Move::Ready) {
            const float gap=glm::distance(enemy.pos,p.pos);
            if (p.move==Move::Parry) {
                const float brace=glm::smoothstep(0.f,.18f,u)*(1-glm::smoothstep(.40f,.95f,u));
                turn(rig,spine,{-.08f*brace,.10f*lane*brace,0});
                reach(rig,intercept(p.guard,gap),brace);
            } else {
                const float middle=1-std::abs(stance);
                const auto ready=glm::vec3(.34f*middle+.57f*stance,1.31f+.38f*middle,-.56f+.15f*middle);
                reach(rig,glm::mix(ready,intercept(p.guard,gap),guardWeight),std::max(guardBlend*.72f,guardWeight));
            }
        }
        Animation::RefreshGlobals(rig);
        if (grab>.002f || guardBlend>.01f || p.move==Move::Out || winner) {
            const float gap=glm::distance(p.pos,enemy.pos);
            const auto catchPoint=glm::vec3(-.20f,1.185f,-std::clamp(gap-.23f,.75f,1.04f));
            const auto restPoint=p.move==Move::Out?glm::vec3(-.29f,.12f,-.54f):winner?
                glm::vec3(-.34f,.84f,-.29f):glm::vec3(-.28f,1.13f,-.37f);
            offHand.target=glm::mix(restPoint,catchPoint,grab);
            offHand.pole={-1.05f,.67f,.17f};
            offHand.weight=winner?1.f:p.move==Move::Out?glm::smoothstep(.12f,.8f,u):std::max(.67f*guardBlend,grab);
            Animation::SolveChain(rig,offHand,glm::mat4(1));
        }
        if (p.move!=Move::Out && !p.free) {
            const auto relative=badminton::rotate(enemy.pos-p.pos,-p.yaw);
            auto gaze=glm::angleAxis(std::clamp(facing(relative),-.71f,.71f),glm::vec3(0,1,0));
            if (winner) gaze*=glm::angleAxis(-.23f,glm::vec3(1,0,0));
            const auto parent=world(rig,rig.asset->nodes[head].parentIndex);
            const float focus=p.move==Move::Stagger?.19f:p.attacking()?.64f:.87f;
            auto& q=rig.pose[head].rotation;
            q=glm::normalize(glm::slerp(q,glm::inverse(parent)*gaze,focus));
        }
        if (transition<blendTime && !solved.empty()) {
            // Advance along the remaining arc. Always slerping from the
            // original key can flip the wrist as a moving target passes PI.
            const float was=glm::smoothstep(0.f,blendTime,transition);
            transition+=elapsed;
            const float now=glm::smoothstep(0.f,blendTime,transition);
            const float t=was>.9999f?1.f:(now-was)/(1-was);
            for (int i:{spine,chest,head,arm.root,arm.mid,arm.end,offHand.root,offHand.mid,offHand.end}) {
                auto& q=rig.pose[i].rotation;
                q=glm::normalize(glm::slerp(solved[i].rotation,q,t));
            }
        }
        solved=rig.pose;
    }

private:
    DuelFeet feet;
    std::vector<engine::LocalPose> previousClip,solved;
    float transition=0,blendTime=0;
    engine::TwoBoneIK arm{},offHand{};
    int spine=-1,chest=-1,head=-1,socket=-1,age=0;
    Move previous=Move::Ready;
    glm::vec3 impact{};
    float phase=0,guardWeight=0,guardBlend=0,grab=0,stance=0,elapsed=0,hitSide=0;

    static float side(Guard g) { return g==Guard::Left?-1.f:g==Guard::Right?1.f:0.f; }
    static glm::vec3 intercept(Guard g,float gap) {
        return {.23f*side(g),g==Guard::Up?1.54f:1.14f,-std::min(gap*.5f,.82f)};
    }
    static glm::quat world(const Rig& rig,int node) {
        return glm::normalize(glm::quat_cast(glm::mat3(rig.globals[node])));
    }
    static void turn(Rig& rig,int node,glm::vec3 radians) {
        const auto parent=world(rig,rig.asset->nodes[node].parentIndex);
        auto& q=rig.pose[node].rotation;
        q=glm::normalize(glm::inverse(parent)*glm::quat(radians)*parent*q);
    }

    // Place the bed, not the hand, on the arc. Preserve the elbow pole
    // authored for the forehand/backhand and never extend either arm bone.
    void reach(Rig& rig,glm::vec3 target,float weight) {
        if (weight<=0) return;
        Animation::RefreshGlobals(rig);
        const auto pos=[&](int i){return glm::vec3(rig.globals[i][3]);};
        const auto shoulder=pos(arm.root),elbow=pos(arm.mid),hand=pos(arm.end);
        const float armLength=glm::distance(shoulder,elbow)+glm::distance(elbow,hand);
        auto grip=world(rig,arm.end);
        const auto bed=glm::vec3(rig.globals[socket]*glm::vec4(0,.462f,0,1));
        const auto lever=glm::inverse(grip)*(bed-hand);
        // Blend the path before solving. Blending each joint independently
        // can flip the wrist when the fighters are almost shoulder to shoulder.
        target=glm::mix(bed,target,weight);
        const auto from=glm::normalize(hand-shoulder);
        const stroke::Style style{1,.055f*weight,0,false,false,false,false};
        for (int pass=0;pass<2;++pass) {
            grip=glm::normalize(stroke::aim(style,target-shoulder,grip*lever,armLength)*grip);
            arm.target=target-grip*lever;
            const auto to=arm.target-shoulder;
            if (glm::length(to)<.001f) break;
            arm.pole=shoulder+glm::rotation(from,glm::normalize(to))*(elbow-shoulder);
            Animation::SolveChain(rig,arm,glm::mat4(1));
            if (!pass) grip=stroke::limitWrist(grip,glm::normalize(pos(arm.end)-pos(arm.mid)),weight);
        }
        rig.pose[arm.end].rotation=glm::normalize(glm::inverse(world(rig,rig.asset->nodes[arm.end].parentIndex))*grip);
    }
};

} // namespace badminton::racket

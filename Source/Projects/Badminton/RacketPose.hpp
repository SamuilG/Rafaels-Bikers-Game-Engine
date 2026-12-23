#pragma once

#include "RacketMatch.hpp"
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
            socket=asset.FindNode("RacketSocket");
            arm={asset.FindNode("RightUpperArm"),asset.FindNode("RightLowerArm"),asset.FindNode("RightHand")};
            for (int node:{spine,chest,socket,arm.root,arm.mid,arm.end})
                if (!asset.Valid(node)) throw std::runtime_error("Missing racket duel joint");
        }
        const float speed=glm::length(p.velocity);
        const bool moving=p.move==Move::Slip || (p.move==Move::Ready && speed>.15f);
        auto motion=moving?Motion::Move:Motion::ReadyHigh;
        if (p.move==Move::Tap || p.move==Move::Drive) motion=directMotion(p.guard,p.move==Move::Drive,true);
        if (p.move==Move::Smash) motion=attackMotion(p.guard,true);
        if (p.move==Move::Shove) motion=Motion::HighUpDrive;
        const auto name=guardClip(motion,p.guard,true);
        auto& a=actor.animator;
        const bool changed=first || previous!=p.move || p.age<age;
        if (changed || a.animIndex<0 || asset.clips[a.animIndex].name!=name) {
            guardWeight=0;
            // Carry the actual pose through a feint, interruption or linked cut,
            // including the last frame's hand and shoulder correction.
            const float fade=p.attacking()?.075f:p.move==Move::Stagger?.15f:.095f;
            if (!a.Play(asset.clips,name,first?0.f:fade))
                throw std::runtime_error("Missing racket duel animation");
            if (a.Fading()) a.fade.snapshot=actor.pose;
        }
        a.playing=!frozen;
        a.speed=0;
        a.looping=!p.attacking();
        if (p.attacking()) {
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
                const float gap=glm::distance(enemy.pos,p.pos);
                const bool block=p.move!=Move::Shove && enemy.guard==incoming(p.guard) &&
                    (enemy.move==Move::Recoil || (enemy.move==Move::Parry && enemy.age<24) ||
                     (enemy.move==Move::Ready && enemy.guardDelay<=d.hit-p.age && !enemy.tired && p.move!=Move::Smash));
                const glm::vec3 body(.12f*side(p.guard),p.move==Move::Shove?1.24f:p.guard==Guard::Up?1.54f:1.14f,
                                     -std::clamp(gap-.19f,.65f,1.31f));
                const float parry=block?1-glm::smoothstep(d.reach,d.reach+.14f,gap):0;
                const auto aim=glm::mix(body,intercept(p.guard,gap),parry);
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
            if (p.move==Move::Ready && enemy.winding() && enemy.move!=Move::Shove && enemy.move!=Move::Smash &&
                p.guard==incoming(enemy.guard) && p.guardDelay<=shot.hit-enemy.age && !p.tired) {
                const float gap=glm::distance(enemy.pos,p.pos);
                guard=glm::smoothstep(-18.f,-1.f,float(enemy.age-shot.hit))*
                      (1-glm::smoothstep(shot.reach,shot.reach+.14f,gap));
            }
            if (!frozen) guardWeight+=std::clamp(guard-guardWeight,-dt*12,dt*12);
        }
        age=p.age;
        previous=p.move;
    }

    void modify(Rig& rig,const Fighter& p,const Fighter& enemy) {
        if (arm.root<0) return;
        const auto& d=spec(p.move);
        const float u=float(p.age)/std::max(1,p.stun?p.stun:d.duration);
        const auto pulse=[u](float peak) {
            return glm::smoothstep(0.f,peak,u)*(1-glm::smoothstep(peak,1.f,u));
        };
        const float lane=side(p.guard);
        if (p.attacking()) {
            const float t=float(p.age-d.hit)/hz;
            const float strength=p.move==Move::Tap?.62f:p.move==Move::Smash?1.25f:1.f;
            const float load=glm::smoothstep(0.f,.38f*d.hit,float(p.age))*(1-glm::smoothstep(-.24f,-.04f,t));
            const float strike=glm::smoothstep(-.21f,0.f,t)*(1-glm::smoothstep(.03f,.23f,t));
            turn(rig,spine,{strength*(.10f*load-.20f*strike),-.24f*lane*load*strength,0});
            if (strike>0) {
                auto target=impact;
                if (p.move!=Move::Shove) {
                    target.x-=lane*t*3.7f;
                    target.y+=t*(lane==0?-3.8f:p.move==Move::Drive?1.6f:-.9f);
                }
                target.z+=8*t*t-.52f*t;
                reach(rig,target,strike);
            }
        } else if (p.move==Move::Stagger) {
            const float hit=pulse(.19f);
            const float twist=side(enemy.guard)*hit;
            turn(rig,spine,{.28f*hit,-.32f*twist,.16f*twist});
            turn(rig,chest,{.14f*hit,0,.09f*twist});
            turn(rig,arm.root,{-.52f*hit,0,.20f*hit});
        } else if (p.move==Move::Slip) {
            const auto step=badminton::rotate(p.heading,-p.yaw);
            turn(rig,spine,pulse(.31f)*glm::vec3(-.24f+.16f*step.z,0,-.34f*step.x));
        } else if (p.move==Move::Out) {
            const float slump=glm::smoothstep(.12f,.85f,u);
            turn(rig,spine,{.24f*pulse(.11f)-.45f*slump,0,-.13f*slump});
            turn(rig,chest,{-.33f*slump,0,0});
            turn(rig,arm.root,{-.56f*slump,0,0});
        } else if (p.move==Move::Recoil) {
            turn(rig,chest,{.17f*pulse(.29f),-.11f*lane*pulse(.31f),0});
        } else if (p.move==Move::Parry || p.move==Move::Ready) {
            const float gap=glm::distance(enemy.pos,p.pos);
            if (p.move==Move::Parry) {
                const float brace=glm::smoothstep(0.f,.18f,u)*(1-glm::smoothstep(.40f,.95f,u));
                turn(rig,spine,{-.08f*brace,.10f*lane*brace,0});
                reach(rig,intercept(p.guard,gap),brace);
            } else reach(rig,intercept(p.guard,gap),guardWeight);
        }
    }

private:
    engine::TwoBoneIK arm{};
    int spine=-1,chest=-1,socket=-1,age=0;
    Move previous=Move::Ready;
    glm::vec3 impact{};
    float phase=0,guardWeight=0;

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

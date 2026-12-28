#pragma once

#include "RacketMatch.hpp"

namespace badminton::racket {

// Offline sparring partner. Its decisions only see the last committed pose.
// Vary the length of an exchange, occasionally catching habitual sidesteps.
class Opponent {
    Input plan{};
    std::uint32_t random=0x267b51du;
    int decision=0,delay=0,circle=1,changeSide=0,pivots=0,reaction=0;
    bool read=false,bluff=false,follow=false;
    Move previous=Move::Ready;
    int roll(int n) {
        random=random*1664525u+1013904223u;
        return int((random>>8)%n);
    }
    Guard another(Guard g) { return Guard(1+(int(g)+roll(2))%3); }
public:
    Input think(const Match& game) {
        const auto& me=game.players[1];
        const auto& rival=game.players[0];
        if (game.stage!=Stage::Fight) {
            decision=delay=reaction=changeSide=pivots=0;
            previous=Move::Ready;
            read=bluff=follow=false;
            return plan={};
        }
        plan.action=Move::Ready;
        if (game.stop) return plan;
        const float gap=glm::distance(me.pos,rival.pos);
        if (delay) --delay;
        if (--changeSide<=0) {
            changeSide=55+roll(113);
            circle=roll(2)?1:-1;
        }
        const auto tangent=rightOf(glm::normalize(rival.pos-me.pos));
        if (court(me.pos+tangent*(.5f*circle))!=me.pos+tangent*(.5f*circle)) circle=-circle;
        if (rival.move!=previous || rival.age==0) {
            if (rival.move==Move::Slip) pivots=std::min(3,pivots+1);
            previous=rival.move;
            read=false;
            reaction=23+roll(17);
        }
        if (!rival.winding()) read=false;
        if (me.move!=Move::Ready) {
            if (me.counterable() && me.age==21 && roll(100)<47+game.round*4) {
                plan.action=Move::Grip;
                delay=31;
            } else if (me.move==Move::Hold && me.age==29) {
                if (me.stamina>24 && roll(100)<60) {
                    plan.action=Move::Drive;
                    plan.guard=another(incoming(rival.guard));
                } else {
                    plan.action=Move::Grip;
                    const auto along=glm::normalize(rival.pos-me.pos);
                    const auto toEdge=rival.pos*glm::vec3(2.3f,0,1);
                    plan.direction={glm::dot(tangent,toEdge),glm::dot(along,toEdge)};
                    plan.direction/=std::max(1.f,glm::length(plan.direction));
                }
                delay=107;
            } else if (bluff && me.move==Move::Drive && me.age>=47 && me.canFeint()) {
                plan.action=Move::Cancel;
                delay=23;
                decision=1;
                bluff=false;
            } else if (me.canLink && !follow && me.untilHit()<=-10) {
                follow=true;
                if (gap<1.77f && me.stamina>=24 && roll(100)<47+game.round*4) {
                    plan.guard=another(me.guard);
                    plan.action=me.charge==3 && me.stamina>30?Move::Smash:roll(2)?Move::Drive:Move::Tap;
                    delay=spec(plan.action).duration+24;
                }
            } else if (me.move==Move::Slip && me.age==30 && gap<1.62f && roll(3) && me.stamina>16) {
                plan.action=Move::Tap;
                delay=114;
            }
            if (me.move==Move::Recoil && game.event==Event::Parry && game.source==1) {
                delay=0;
                decision=0;
            }
            return plan;
        }
        if (rival.winding() && !read && gap<2.22f && rival.age>=reaction && rival.untilHit()<24) {
            read=true;
            const int chance=roll(100);
            if (chance<43+game.round*4 && !me.tired) {
                plan.guard=incoming(rival.guard);
                if (rival.move==Move::Grip) {
                    plan.direction={0,-1.f};
                } else if (me.stamina>=21 && (rival.move==Move::Shove || (chance<13 && rival.move!=Move::Sweep))) {
                    plan.direction={float(circle),-.4f};
                    plan.action=Move::Slip;
                } else if (me.stamina>=14 && (rival.move==Move::Smash || chance<22)) {
                    plan.action=Move::Drive;
                } else plan.direction={};
                decision=26;
                return plan;
            }
        }
        if (--decision>0) return plan;
        decision=11+roll(13);
        const float side=float(circle);
        if (me.tired || me.stamina<20) plan.direction={side*.45f,-.93f};
        else if (gap>1.76f) plan.direction={side*.31f,1.f};
        else if (!delay) {
            plan.guard=Guard(1+roll(3));
            const int pick=roll(100);
            if (rival.move==Move::Stagger) plan.action=Move::Tap;
            else if (me.charge==3 && me.stamina>=28) plan.action=Move::Smash;
            else if (gap<1.58f && (pick<12 || (pivots && pick<36))) plan.action=Move::Grip;
            else if (gap<1.6f && pick<23) plan.action=Move::Shove;
            else if ((pick<32 || pivots>=2) && me.stamina>39) plan.action=Move::Sweep;
            else plan.action=(pick<67 || me.stamina<26)?Move::Tap:Move::Drive;
            if (plan.action==Move::Grip || plan.action==Move::Sweep) pivots=0;
            bluff=plan.action==Move::Drive && roll(4)==0 && me.stamina>43;
            follow=false;
            delay=spec(plan.action).duration+22+roll(42);
            plan.direction={};
        } else plan.direction={side*.54f,gap<1.30f?-.42f:0.f};
        return plan;
    }
};

} // namespace badminton::racket

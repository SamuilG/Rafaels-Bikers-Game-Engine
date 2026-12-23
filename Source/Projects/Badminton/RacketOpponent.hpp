#pragma once

#include "RacketMatch.hpp"

namespace badminton::racket {

// Offline only. Read the previous committed pose, never the player's next input.
class Opponent {
    Input plan{};
    std::uint32_t random=0x267b51du;
    int decision=0,delay=0;
    bool read=false,bluff=false;
    int roll(int n) {
        random=random*1664525u+1013904223u;
        return int((random>>8)%n);
    }
public:
    Input think(const Match& game) {
        const auto& me=game.players[1];
        const auto& rival=game.players[0];
        if (game.stage!=Stage::Fight) {
            decision=delay=0;
            bluff=read=false;
            return plan={};
        }
        const float gap=glm::distance(me.pos,rival.pos);
        plan.action=Move::Ready;
        if (delay) --delay;
        if (!rival.winding()) read=false;
        if (me.move!=Move::Ready) {
            if (bluff && me.move==Move::Drive && me.age>=31) {
                plan.action=Move::Cancel;
                delay=21;
                bluff=false;
            }
            return plan;
        }
        // A readable tell can draw the opponent out of its guard. A late
        // feint really does leave it recovering from an empty parry.
        if (rival.winding() && !read && gap<2.1f && rival.age>=22 &&
            spec(rival.move).hit-rival.age<21) {
            read=true;
            const int chance=roll(100);
            if (chance<52+game.round*4) {
                plan.guard=incoming(rival.guard);
                if (me.stamina>=22 && (rival.move==Move::Shove || chance<12)) {
                    plan.direction={roll(2)?1.f:-1.f,-.35f};
                    plan.action=Move::Slip;
                } else if (me.stamina>=14 && (rival.move==Move::Smash || chance<25))
                    plan.action=Move::Parry;
                else plan.direction={};
                decision=24;
                return plan;
            }
        }
        if (--decision>0) return plan;
        decision=10+roll(12);
        const float strafe=roll(2)?1.f:-1.f;
        if (me.tired || me.stamina<20) plan.direction={strafe*.55f,-.87f};
        else if (gap>1.62f) plan.direction={strafe*.21f,1.f};
        else if (!delay) {
            plan.guard=Guard(1+roll(3));
            const int pick=roll(100);
            if (me.charge==3 && me.stamina>=28) plan.action=Move::Smash;
            else if (gap<1.42f && pick<19) plan.action=Move::Shove;
            else plan.action=(pick<58 || me.stamina<24)?Move::Tap:Move::Drive;
            bluff=plan.action==Move::Drive && roll(5)==0 && me.stamina>48;
            delay=spec(plan.action).duration+24+roll(48);
            plan.direction={};
        } else plan.direction={strafe*.56f,gap<1.14f?-.45f:0.f};
        return plan;
    }
};

} // namespace badminton::racket

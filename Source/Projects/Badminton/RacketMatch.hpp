#pragma once

#include "HudView.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace badminton::racket {

inline constexpr int hz=120, roundTicks=75*hz, wins=2;
inline constexpr float halfWidth=3.05f, halfLength=6.70f;
enum class Move : std::uint8_t { Ready, Tap, Drive, Smash, Shove, Parry, Slip, Cancel, Recoil, Stagger, Out };
enum class Stage { Countdown, Fight, Interval, Finished };
enum class Event { None, Hit, Block, Parry, Break, Miss, Dodge, Clash, Tired, Cancel, Smash };

struct MoveSpec {
    int hit,duration,damage,cost;
    float reach,step,push;
};

inline constexpr MoveSpec moves[] = {
    // contact, end, damage, stamina, reach, approach, displacement
    { 0, 0, 0, 0, 0, 0, 0},
    {39, 70,12,13, 1.38f,.32f,.17f}, // tap
    {71,116,23,24, 1.54f,.55f,.46f}, // drive
    {84,146,33,28, 1.63f,.85f,.86f}, // three-charge smash
    {44, 92, 5,18, 1.17f,.41f,.64f}, // shove
    { 0, 52, 0,12, 0, 0, 0},          // parry
    { 0, 54, 0,19, 0, 0, 0},          // slip
    { 0, 19, 0, 6, 0, 0, 0},          // cancel
    { 0, 22, 0, 0, 0, 0, 0},          // recoil
    { 0, 49, 0, 0, 0, 0, 0},          // stagger
    { 0,130, 0, 0, 0, 0, 0}           // out
};
inline constexpr const MoveSpec& spec(Move m) { return moves[int(m)]; }
inline constexpr Guard incoming(Guard g) {
    return g==Guard::Left ? Guard::Right : g==Guard::Right ? Guard::Left : Guard::Up;
}
struct Input {
    glm::vec2 direction{}; // strafe right, advance in the player's locked view
    Guard guard=Guard::Up;
    Move action=Move::Ready;
    bool rematch=false;
};
struct Fighter {
    glm::vec3 pos{},velocity{},heading{},momentum{};
    float yaw=0,stamina=100;
    Guard guard=Guard::Up;
    Move move=Move::Ready;
    int age=0,hp=100,charge=0,tired=0,regenDelay=0,guardDelay=0,stun=0;
    bool canLink=false;
    bool attacking() const { return spec(move).hit>0; }
    bool winding() const { return attacking() && age<spec(move).hit; }
};
struct Match {
    Fighter players[2]{};
    Stage stage=Stage::Countdown;
    int score[2]{},round=1,winner=-1,timeLeft=roundTicks,stageTicks=0;
    bool golden=false;
    Event event=Event::None;
    int eventAge=0,source=0;
    glm::vec3 contact{};
    std::uint32_t clock=0,eventId=0;

    Match();
    void step(Input a,Input b);
    std::uint32_t digest() const;
private:
    void startRound();
    void emit(Event e,int actor);
    void move(int i,Input input,glm::vec3 forward);
    void resolve();
    void finish(int side);
};

inline glm::vec3 rightOf(glm::vec3 forward) { return {-forward.z,0,forward.x}; }
inline glm::vec3 court(glm::vec3 pos) {
    return {std::clamp(pos.x,-halfWidth,halfWidth),0,std::clamp(pos.z,-halfLength,halfLength)};
}

inline Match::Match() { startRound(); }
inline void Match::startRound() {
    stage=Stage::Countdown;
    stageTicks=hz*12/5;
    event=Event::None;
    winner=-1;
    golden=false;
    timeLeft=roundTicks;
    for (int i=0;i<2;++i) {
        auto& p=players[i];
        p={};
        p.pos={0,0,i?-1.32f:1.32f};
        p.yaw=i?3.14159265f:0;
        p.heading={0,0,i?1.f:-1.f};
    }
}

inline void Match::emit(Event e,int actor) {
    event=e;
    source=actor;
    eventAge=0;
    ++eventId;
    contact=glm::mix(players[actor].pos,players[1-actor].pos,.50f);
    contact.y=players[actor].guard==Guard::Up?1.54f:1.14f;
}

inline void begin(Fighter& p,Move m,int stun=0) {
    p.move=m;
    p.age=0;
    p.stun=stun;
    p.canLink=false;
}

inline void Match::move(int i,Input input,glm::vec3 forward) {
    Fighter& p=players[i];
    ++p.age;
    if (p.tired) --p.tired;
    if (p.guardDelay) --p.guardDelay;
    if (p.regenDelay) --p.regenDelay;
    else p.stamina=std::min(100.f,p.stamina+26.f/hz);
    if (p.move!=Move::Ready && p.age>=(p.stun?p.stun:spec(p.move).duration)) begin(p,Move::Ready);
    const float stickLength=glm::length(input.direction);
    const auto d=input.direction/std::max(1.f,stickLength);
    const auto wish=forward*d.y+rightOf(forward)*d.x;
    const auto action=input.action;
    const bool cancel=action==Move::Cancel && (p.move==Move::Drive || p.move==Move::Shove)
        && p.age<=spec(p.move).hit-20;
    // Only a clean tap can be linked early, and the second shot must change lanes.
    const bool link=p.canLink && p.age>=spec(Move::Tap).hit+9 && input.guard!=p.guard &&
        (action==Move::Drive || action==Move::Tap);
    if (p.move==Move::Ready && input.guard!=p.guard && input.guard!=Guard::Neutral) {
        p.guard=input.guard;
        p.guardDelay=7;
    }
    if (cancel || link || (p.move==Move::Ready && action>=Move::Tap && action<=Move::Slip)) {
        const int cost=spec(action).cost;
        if (p.tired || p.stamina<cost) {
            if (!p.tired) emit(Event::Tired,i);
        } else if (action!=Move::Smash || p.charge>=3) {
            begin(p,action);
            if (link) p.guard=input.guard;
            p.heading=action==Move::Slip ? (stickLength>.15f?glm::normalize(wish):-forward) : forward;
            p.stamina-=cost;
            p.regenDelay=65;
            if (p.stamina<1.f) p.tired=hz+30;
            if (action==Move::Smash) p.charge=0;
            if (cancel) emit(Event::Cancel,i);
        }
    }
    if (p.move==Move::Ready) {
        const float speed=p.tired?1.35f:d.y>.2f?3.05f:2.30f;
        p.velocity=glm::mix(p.velocity,wish*speed,.21f);
    } else if (p.move==Move::Slip) {
        p.velocity=p.heading*(5.1f*std::max(0.f,1-p.age/45.f));
    } else if (p.winding()) {
        const auto& s=spec(p.move);
        const float phase=float(p.age)/s.hit;
        p.velocity=p.heading*(6*phase*(1-phase)*s.step*hz/s.hit);
    } else p.velocity*=.73f;
    p.pos=court(p.pos+(p.velocity+p.momentum)/float(hz));
    p.momentum*=.86f;
}

inline void Match::resolve() {
    const auto due=[&](const Fighter& p){return p.attacking() && p.age==spec(p.move).hit;};
    const glm::vec3 gap=players[1].pos-players[0].pos;
    const float distance=glm::length(gap);
    const glm::vec3 line=gap/std::max(distance,.001f);
    const auto touches=[&](int i) {
        const auto& p=players[i];
        return due(p) && distance<=spec(p.move).reach && glm::dot(p.heading,i?-line:line)>.45f;
    };
    const bool a=touches(0),b=touches(1);
    if (!a && !b) {
        if (due(players[0]) || due(players[1])) emit(Event::Miss,due(players[0])?0:1);
        return;
    }
    if (a && b) {
        // One shared contact decision, independent of which player is local.
        for (int i=0;i<2;++i) {
            begin(players[i],Move::Recoil);
            players[i].momentum=(i?line:-line)*5.f;
        }
        emit(Event::Clash,0);
        return;
    }
    const int i=a?0:1;
    Fighter& atk=players[i];
    Fighter& def=players[1-i];
    const auto axis=i?-line:line;
    const bool shove=atk.move==Move::Shove, smash=atk.move==Move::Smash;
    const bool same=def.guard==incoming(atk.guard);
    const auto& shot=spec(atk.move);
    if (def.move==Move::Slip && def.age>=5 && def.age<33) {
        emit(Event::Dodge,1-i);
    } else if (!shove && same && def.move==Move::Parry && def.age<24) {
        def.charge=std::min(3,def.charge+2);
        def.stamina=std::min(100.f,def.stamina+14.f);
        begin(def,Move::Recoil);
        begin(atk,Move::Stagger,76);
        atk.momentum=-axis*3.5f;
        emit(Event::Parry,1-i);
    } else if (!shove && !smash && same && def.move==Move::Ready && !def.guardDelay && !def.tired) {
        def.stamina=std::max(0.f,def.stamina-(atk.move==Move::Drive?17.f:7.f));
        def.regenDelay=49;
        if (def.stamina==0) {
            def.tired=hz+30;
            begin(def,Move::Stagger,78);
            emit(Event::Break,i);
        } else {
            begin(def,Move::Recoil);
            emit(Event::Block,1-i);
        }
        def.momentum=axis*2.5f;
    } else {
        // The painted sidelines turn a shove into a longer opening.
        const auto pushed=def.pos+axis*shot.push;
        const bool lineFault=shove && court(pushed)!=pushed;
        def.hp=std::max(0,def.hp-shot.damage);
        def.momentum=axis*(shot.push*hz*.14f);
        begin(def,Move::Stagger,shove?(lineFault?82:52):smash?68:atk.move==Move::Tap?31:49);
        atk.canLink=atk.move==Move::Tap;
        if (!smash) atk.charge=std::min(3,atk.charge+1);
        emit(shove?Event::Break:smash?Event::Smash:Event::Hit,i);
    }
}

inline void Match::finish(int side) {
    winner=side;
    stage=++score[side]>=wins ? Stage::Finished : Stage::Interval;
    stageTicks=hz*5/2;
    begin(players[side],Move::Ready);
    begin(players[1-side],Move::Out);
    for (auto& p:players) p.velocity=p.momentum={};
}

inline void Match::step(Input a,Input b) {
    ++clock;
    ++eventAge;
    if (stage==Stage::Finished || stage==Stage::Interval) {
        if (stage==Stage::Finished && (a.rematch || b.rematch)) { *this=Match{}; return; }
        for (auto& p:players) if (p.move==Move::Ready || p.age<spec(Move::Out).duration) ++p.age;
        if (stage==Stage::Interval && --stageTicks==0) { ++round; startRound(); }
        return;
    }
    if (stage==Stage::Countdown) {
        if (--stageTicks==0) stage=Stage::Fight;
        return;
    }
    const auto before=glm::normalize(players[1].pos-players[0].pos);
    move(0,a,before);
    move(1,b,-before);
    auto& x=players[0].pos;
    auto& y=players[1].pos;
    const auto gap=y-x;
    const float dist=glm::length(gap);
    const auto axis=dist>.001f ? gap/dist : before;
    constexpr float minSpace=.82f;
    if (dist<minSpace) {
        x=court(x-axis*((minSpace-dist)*.5f));
        y=court(x+axis*minSpace);
        x=court(y-axis*minSpace);
    }
    for (int i=0;i<2;++i) {
        auto& p=players[i];
        const auto aim=p.winding()?p.heading:i?-axis:axis;
        p.yaw=std::atan2(-aim.x,-aim.z);
    }
    resolve();
    if (timeLeft>0) --timeLeft;
    const int diff=players[0].hp-players[1].hp;
    if (!players[0].hp || !players[1].hp || (!timeLeft && diff)) finish(diff>0?0:1);
    else if (!timeLeft) golden=true;
}

inline std::uint32_t Match::digest() const {
    std::uint32_t h=2166136261u;
    const auto add=[&](std::uint32_t v){ h=(h^v)*16777619u; };
    const auto real=[&](float x){add(std::uint32_t(std::lround(x*10000)));};
    const auto vec=[&](glm::vec3 v){real(v.x);real(v.z);};
    add(clock); add(unsigned(stage)); add(stageTicks); add(timeLeft); add(round);
    add(winner); add(score[0]); add(score[1]); add(golden);
    for (const auto& p:players) {
        vec(p.pos); vec(p.heading); vec(p.velocity); vec(p.momentum);
        real(p.stamina); add(unsigned(p.move)); add(p.age); add(p.hp); add(p.charge);
        add(unsigned(p.guard)); add(p.tired); add(p.regenDelay); add(p.guardDelay); add(p.stun); add(p.canLink);
    }
    return h;
}

} // namespace badminton::racket

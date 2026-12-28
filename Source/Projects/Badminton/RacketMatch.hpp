#pragma once

#include "HudView.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace badminton::racket {

inline constexpr int hz=120, roundTicks=180*hz, wins=3;
inline constexpr int guardTicks=10, parryTicks=24, bufferTicks=16, techTicks=32, gripDuration=90;
inline constexpr float halfWidth=3.05f, halfLength=6.70f, minSpace=1.07f;
// Only the values through Cancel are accepted over the wire.
enum class Move : std::uint8_t {
    Ready, Tap, Drive, Smash, Shove, Parry, Slip, Sweep, Grip, Cancel,
    Recoil, Stagger, Out, Hold, Caught, Throw
};
enum class Stage { Countdown, Fight, Interval, Finished };
enum class Event {
    None, Hit, Block, Parry, Break, Miss, Dodge, Clash, Tired, Cancel, Smash,
    Grab, Tech, Throw, Line, Empty
};
struct MoveSpec {
    int hit,duration,damage,cost;
    float reach,step,push;
};

inline constexpr MoveSpec moves[] = {
    // Contact and total ticks, damage, stamina, reach, advance, knockback.
    {  0,  0, 0, 0, 0, 0, 0},
    { 54, 94,13,11,1.46f,.34f,.17f},  // short cut
    { 88,142,26,20,1.62f,.57f,.39f},  // drive
    {103,175,35,28,1.67f,.85f,.79f},  // smash
    { 55,108, 5,19,1.23f,.48f,.78f},  // shoulder
    {  0, 62, 0,10,0,0,0},            // deflection
    {  0, 69, 0,12,0,0,0},            // pivot
    { 65,125,17,30,1.61f,.42f,.32f},  // tracking sweep
    { 46,111, 0,14,1.30f,.42f,0},     // grab
    {  0, 21, 0, 6,0,0,0},            // cancel
    {  0, 24, 0, 0,0,0,0},            // recoil
    {  0, 54, 0, 0,0,0,0},            // stagger
    {  0,156, 0, 0,0,0,0},            // defeat
    {  0,gripDuration,0,0,0,0,0},      // hold
    {  0,gripDuration,0,0,0,0,0},      // caught
    {  0, 49, 0, 0,0,0,0}             // release
};
static_assert(sizeof(moves)/sizeof(*moves)==int(Move::Throw)+1);
inline constexpr const MoveSpec& spec(Move m) { return moves[int(m)]; }
inline constexpr Guard incoming(Guard g) {
    return g==Guard::Left ? Guard::Right : g==Guard::Right ? Guard::Left : Guard::Up;
}
inline constexpr bool blade(Move m) { return m==Move::Tap || m==Move::Drive || m==Move::Smash || m==Move::Sweep; }
inline constexpr bool feintable(Move m) { return m==Move::Drive || m==Move::Shove || m==Move::Smash; }
inline glm::vec3 rightOf(glm::vec3 forward) { return {-forward.z,0,forward.x}; }
inline glm::vec3 court(glm::vec3 p) {
    return {std::clamp(p.x,-halfWidth,halfWidth),0,std::clamp(p.z,-halfLength,halfLength)};
}
inline float angleDelta(float a) { return std::atan2(std::sin(a),std::cos(a)); }
inline float facing(glm::vec3 v) { return std::atan2(-v.x,-v.z); }
inline glm::vec3 forwardOf(float yaw) { return {-std::sin(yaw),0,-std::cos(yaw)}; }
struct Input {
    glm::vec2 direction{}; // strafe / forward when locked, world X / -Z when free
    Guard guard=Guard::Up;
    Move action=Move::Ready;
    bool rematch=false, free=false, sprint=false;
};
struct Command {
    Move action=Move::Ready;
    Guard guard=Guard::Up;
    glm::vec2 direction{};
    int ttl=0;
};
struct Fighter {
    glm::vec3 pos{},velocity{},heading{},momentum{};
    float yaw=0,stamina=100;
    Guard guard=Guard::Up;
    Move move=Move::Ready;
    int age=0,hp=100,charge=0,tired=0,regenDelay=0,guardDelay=0,stun=0;
    bool canLink=false,free=false,sprinting=false,canTech=false,follow=false;
    int chain=0;
    Command queued{};
    bool attacking() const { return spec(move).hit>0; }
    bool winding() const { return attacking() && age<spec(move).hit; }
    int untilHit() const { return spec(move).hit-age; }
    int duration() const { return stun?stun:spec(move).duration; }
    bool parrying() const { return move==Move::Parry && age<parryTicks; }
    bool defending() const { return !free && move==Move::Ready && !guardDelay && !tired; }
    bool evading() const { return move==Move::Slip && age>=5 && age<35; }
    bool counterable() const { return move==Move::Caught && canTech && age<techTicks; }
    bool canFeint() const { return feintable(move) && untilHit()>=20; }
};
struct Match {
    Fighter players[2]{};
    Stage stage=Stage::Countdown;
    int score[2]{},round=1,winner=-1,timeLeft=roundTicks,stageTicks=0;
    bool golden=false;
    Event event=Event::None;
    int eventAge=0,source=0,stop=0;
    Move impactMove=Move::Ready;
    Guard impactLane=Guard::Up;
    glm::vec3 contact{};
    std::uint32_t clock=0,eventId=0;

    Match();
    void step(Input a,Input b);
    std::uint32_t digest() const;
    // The authoritative state is already in recoil or stun on a hit. Keep
    // the actual striking poses for the duration of the impact pause.
    const Fighter& display(int i) const { return stop && atContact?contactFrame[i]:players[i]; }
private:
    Fighter contactFrame[2]{};
    bool atContact=false;
    void startRound();
    void emit(Event e,int actor,int freeze=0,Move move=Move::Ready,Guard lane=Guard::Up);
    void move(int i,const Input& input,glm::vec3 forward,float distance);
    void grapple(int i,glm::vec3 axis);
    void resolve();
    void finish(int side);
};

inline Match::Match() { startRound(); }
inline void Match::startRound() {
    stage=Stage::Countdown;
    stageTicks=hz*12/5;
    event=Event::None;
    eventAge=stop=0;
    atContact=false;
    winner=-1;
    golden=false;
    timeLeft=roundTicks;
    for (int i=0;i<2;++i) {
        auto& p=players[i];
        p={};
        p.pos={0,0,i?-1.66f:1.66f};
        p.yaw=i?3.14159265f:0;
        p.heading={0,0,i?1.f:-1.f};
    }
}

inline void Match::emit(Event e,int actor,int freeze,Move move,Guard lane) {
    event=e;
    source=actor;
    eventAge=0;
    impactMove=move;
    impactLane=lane;
    stop=freeze;
    ++eventId;
    const bool body=e==Event::Hit || e==Event::Smash || e==Event::Line || e==Event::Break;
    contact=glm::mix(players[actor].pos,players[1-actor].pos,body?.83f:.50f);
    contact.y=lane==Guard::Up && blade(move)?1.49f:1.16f;
    if (blade(move) && lane!=Guard::Up) {
        const auto axis=glm::normalize(players[1-actor].pos-players[actor].pos);
        contact+=rightOf(axis)*(lane==Guard::Left?-.14f:.14f);
    }
}

inline void begin(Fighter& p,Move m,int stun=0) {
    p.move=m;
    p.age=0;
    p.stun=stun;
    p.canLink=p.canTech=p.follow=p.sprinting=false;
    p.chain=0;
    if (m!=Move::Ready) p.queued={};
}

inline void Match::move(int i,const Input& input,glm::vec3 forward,float distance) {
    Fighter& p=players[i];
    ++p.age;
    if (p.tired) --p.tired;
    if (p.guardDelay) --p.guardDelay;
    if (p.regenDelay) --p.regenDelay;
    else if (!p.winding() && !p.sprinting) p.stamina=std::min(100.f,p.stamina+26.f/hz);
    if (p.move!=Move::Ready && p.age>=p.duration()) begin(p,Move::Ready);
    const glm::vec2 d=input.direction/std::max(1.f,glm::length(input.direction));
    const auto wish=input.free?glm::vec3(d.x,0,-d.y):forward*d.y+rightOf(forward)*d.x;
    p.free=input.free;
    if (p.move==Move::Ready && input.guard!=p.guard && input.guard!=Guard::Neutral) {
        p.guard=input.guard;
        p.guardDelay=guardTicks;
    }

    // The buffered command carries its own lane and dodge vector. A guard
    // change while waiting for recovery never redirects an earlier strike.
    const auto q=p.queued;
    if (q.ttl && --p.queued.ttl==0) p.queued={};
    const auto action=q.action;
    const bool cancel=action==Move::Cancel && p.canFeint();
    const bool link=p.canLink && p.age>=spec(p.move).hit+12 && p.chain<3 &&
        (q.guard!=p.guard || action==Move::Smash) && (action==Move::Drive || action==Move::Tap || action==Move::Smash);
    const bool sidestep=p.move==Move::Slip && p.age>=24 && p.age<=48 &&
        (action==Move::Tap || action==Move::Drive || action==Move::Shove);
    // Adjacent mouse edges form one sweep even across a render boundary.
    const bool chord=action==Move::Sweep && (p.move==Move::Tap || p.move==Move::Drive) && p.age<=7;
    if (cancel || link || sidestep || chord || (p.move==Move::Ready && action>=Move::Tap && action<Move::Cancel)) {
        const int cost=spec(action).cost-(chord?spec(p.move).cost:0);
        p.queued={};
        if (p.tired || p.stamina<cost) {
            if (!p.tired) emit(Event::Tired,i);
        } else if (action==Move::Smash && p.charge<3) {
            emit(Event::Empty,i);
        } else {
            const int chain=link?p.chain+1:1;
            const auto inherited=p.velocity;
            const float side=glm::dot(inherited,rightOf(forward));
            const auto dash=input.free?glm::vec3(q.direction.x,0,-q.direction.y):forward*q.direction.y+rightOf(forward)*q.direction.x;
            begin(p,action);
            if (!cancel && action!=Move::Slip) p.guard=q.guard;
            if (sidestep && action==Move::Tap && std::abs(side)>.25f)
                p.guard=side>0?Guard::Right:Guard::Left;
            if (action==Move::Sweep && q.guard==Guard::Up) p.guard=Guard::Right;
            p.heading=action==Move::Slip ? (glm::length(dash)>.15f?glm::normalize(dash):-forward) : forward;
            p.follow=sidestep;
            p.chain=blade(action)?chain:0;
            if (chord) p.age=5;
            if (link || sidestep) p.age=action==Move::Drive?15:8;
            p.stamina-=cost;
            p.regenDelay=action==Move::Cancel?40:74;
            if (p.stamina<1.f) p.tired=hz+48;
            if (action==Move::Smash) p.charge=0;
            if (cancel) emit(Event::Cancel,i);
        }
    }
    if (p.move==Move::Ready) {
        p.sprinting=input.free && input.sprint && !p.tired && glm::length(d)>.22f;
        const float speed=p.tired?1.30f:p.sprinting?4.75f:input.free?2.65f:d.y>.2f?2.65f:d.y<-.2f?1.80f:2.12f;
        // Shorter strides inside the opponent's reach keep close circling readable.
        const float stride=input.free?1.f:glm::mix(.69f,1.f,glm::smoothstep(1.07f,2.0f,distance));
        p.velocity=glm::mix(p.velocity,wish*speed*stride,glm::length(d)>.05f?.155f:.22f);
    } else if (p.move==Move::Slip) {
        const float t=std::clamp(p.age/51.f,0.f,1.f);
        p.velocity=p.heading*((1-t)*(1-t)*(3.2f+24.f*t));
    } else if (p.winding()) {
        const auto& s=spec(p.move);
        // Commit to a line near contact. The long cross-cut keeps tracking a pivot.
        if (p.untilHit()>(p.move==Move::Sweep?3:23)) {
            const float change=std::clamp(angleDelta(facing(forward)-facing(p.heading)),-.042f,.042f);
            p.heading=forwardOf(facing(p.heading)+change);
        }
        const float t=float(p.age)/s.hit;
        const float lunge=6*t*(1-t)*s.step*hz/s.hit;
        p.velocity=p.heading*lunge;
    } else p.velocity*=.72f;
    p.pos=court(p.pos+(p.velocity+p.momentum)/float(hz));
    p.momentum*=.86f;
}

inline void Match::grapple(int i,glm::vec3 axis) {
    Fighter& a=players[i];
    Fighter& b=players[1-i];
    // Counter before resolving the attacker's choice, never by player index.
    if (b.counterable() && b.queued.action==Move::Grip) {
        begin(a,Move::Recoil,47);
        begin(b,Move::Recoil,30);
        a.momentum=-axis*7.2f;
        b.momentum=axis*4.5f;
        emit(Event::Tech,1-i,6,Move::Grip);
        return;
    }
    if (a.age<techTicks && b.canTech) return;
    const auto q=a.queued;
    if (q.action==Move::Grip || q.action==Move::Shove) {
        const auto direction=q.direction;
        // A rear throw redirects around the hip rather than sending one
        // athlete through the other. The midpoint shifts to fit the court.
        const float side=direction.x<0?-1.f:1.f;
        const auto lateral=rightOf(axis)*side;
        const auto push=direction.y<-.5f ? glm::normalize(lateral-.86f*axis) :
            std::abs(direction.x)>.4f ? glm::normalize(lateral+.20f*axis) : axis;
        const bool edge=court(b.pos+push*1.82f)!=b.pos+push*1.82f;
        begin(a,Move::Throw);
        a.heading=push;
        a.velocity=-push*.85f;
        begin(b,Move::Stagger,edge?139:84);
        b.hp=std::max(0,b.hp-(edge?12:4));
        b.momentum=push*24.f;
        a.charge=std::min(3,a.charge+1);
        emit(edge?Event::Line:Event::Throw,i,7,Move::Throw);
    } else if (q.action==Move::Drive || q.action==Move::Tap || q.action==Move::Smash) {
        if (a.stamina<spec(q.action).cost || (q.action==Move::Smash && a.charge<3)) {
            a.queued={};
            return;
        }
        begin(a,Move::Ready);
        begin(b,Move::Stagger,95);
        a.queued=q;
    }
}

inline void Match::resolve() {
    const auto due=[](const Fighter& p){ return p.attacking() && p.untilHit()==0; };
    const glm::vec3 gap=players[1].pos-players[0].pos;
    const float distance=glm::length(gap);
    const glm::vec3 line=gap/std::max(distance,.001f);
    const auto touches=[&](int i) {
        const auto& p=players[i];
        return due(p) && distance<=spec(p.move).reach &&
               glm::dot(p.heading,i?-line:line)>(p.move==Move::Sweep?.2f:.72f);
    };
    const bool a=touches(0),b=touches(1);
    if (!a && !b) {
        const int i=due(players[0])?0:1;
        const auto& p=players[i];
        if (due(p)) {
            const bool slipped=players[1-i].move==Move::Slip && distance<spec(p.move).reach+1.25f;
            emit(slipped?Event::Dodge:Event::Miss,slipped?1-i:i,0,p.move,p.guard);
        }
        return;
    }
    if (a && b) {
        const bool bothGrab=players[0].move==Move::Grip && players[1].move==Move::Grip;
        for (int i=0;i<2;++i) {
            begin(players[i],Move::Recoil,35);
            players[i].momentum=(i?line:-line)*5.f;
        }
        emit(bothGrab?Event::Tech:Event::Clash,0,7);
        return;
    }
    const int i=a?0:1;
    Fighter& atk=players[i];
    Fighter& def=players[1-i];
    const auto axis=i?-line:line;
    const auto move=atk.move;
    const auto lane=atk.guard;
    const bool shove=move==Move::Shove, smash=move==Move::Smash;
    const bool same=def.guard==incoming(lane);
    const auto& shot=spec(move);
    if (move==Move::Grip) {
        const bool tech=(def.move==Move::Ready || def.move==Move::Cancel || def.move==Move::Grip) && !def.tired;
        // Light strikes interrupt a grab once their startup is committed.
        if ((def.move==Move::Tap && def.age>=11 && def.winding()) ||
            (def.winding() && def.untilHit()<=16 && def.move!=Move::Grip)) {
            emit(Event::Miss,i,0,move);
        } else if (def.move==Move::Grip && tech) {
            begin(def,Move::Recoil,30);
            begin(atk,Move::Recoil,46);
            def.momentum=axis*4.f;
            atk.momentum=-axis*7.f;
            emit(Event::Tech,1-i,6,move);
        } else {
            begin(atk,Move::Hold);
            begin(def,Move::Caught);
            def.canTech=tech;
            atk.velocity=def.velocity=atk.momentum=def.momentum={};
            emit(Event::Grab,i,4,move);
        }
    } else if (def.evading() && move!=Move::Sweep) {
        emit(Event::Dodge,1-i,0,move,lane);
    } else if (!shove && same && def.parrying() && !def.free) {
        def.charge=std::min(3,def.charge+2);
        def.stamina=std::min(100.f,def.stamina+15.f);
        begin(def,Move::Recoil,18);
        begin(atk,Move::Stagger,move==Move::Tap?117:86);
        atk.momentum=-axis*3.6f;
        emit(Event::Parry,1-i,11,move,def.guard);
    } else if (!shove && !smash && same && def.defending()) {
        def.stamina=std::max(0.f,def.stamina-(move==Move::Drive?17.f:7.f));
        def.regenDelay=49;
        if (def.stamina==0) {
            def.tired=hz+48;
            begin(def,Move::Stagger,89);
            emit(Event::Break,i,8,move,lane);
        } else {
            if (move==Move::Drive) {
                def.hp=std::max(1,def.hp-3);
                atk.canLink=atk.chain<3;
            }
            begin(def,Move::Recoil,move==Move::Drive?35:21);
            emit(Event::Block,1-i,move==Move::Drive?6:4,move,def.guard);
        }
        def.momentum=axis*(move==Move::Drive?5.f:2.5f);
    } else {
        const auto pushed=def.pos+axis*shot.push;
        const bool lineFault=shove && court(pushed)!=pushed;
        const int bonus=atk.chain==3?4:0;
        def.hp=std::max(0,def.hp-shot.damage-bonus);
        def.momentum=axis*(shot.push*hz*.14f);
        begin(def,Move::Stagger,shove?(lineFault?117:68):smash?75:move==Move::Tap?32:51);
        atk.canLink=(move==Move::Tap || move==Move::Drive) && atk.chain<3;
        if (!smash) atk.charge=std::min(3,atk.charge+1);
        emit(shove?Event::Break:smash?Event::Smash:Event::Hit,i,smash?12:move==Move::Drive?8:5,move,lane);
    }
}

inline void Match::finish(int side) {
    winner=side;
    stage=++score[side]>=wins ? Stage::Finished : Stage::Interval;
    stageTicks=hz*3;
    auto& victor=players[side];
    // Let the winning swing travel through its contact point before settling.
    if (!victor.attacking() || victor.untilHit()!=0) begin(victor,Move::Ready);
    begin(players[1-side],Move::Out);
    stop=std::max(stop,12);
    for (auto& p:players) {
        p.velocity=p.momentum={};
        p.queued={};
    }
}

// Preserve a whole separation vector even if both fighters run into a corner.
// Clamping each coordinate of each body independently would shorten it.
inline void separate(glm::vec3& x,glm::vec3& y,glm::vec3 before) {
    const auto gap=y-x;
    const float dist=glm::length(gap);
    if (dist>=minSpace) return;
    const auto half=(dist>.001f ? gap/dist : before)*(.5f*minSpace);
    auto mid=(x+y)*.5f;
    const auto limit=glm::vec3(halfWidth,0,halfLength)-glm::abs(half);
    mid=glm::clamp(mid,-limit,limit);
    // Clamp only the final floating-point roundoff at a painted line.
    x=court(mid-half);
    y=court(mid+half);
}

inline void Match::step(Input a,Input b) {
    ++clock;
    ++eventAge;
    if (stage==Stage::Finished || stage==Stage::Interval) {
        if (stage==Stage::Finished && (a.rematch || b.rematch)) { *this=Match{}; return; }
        if (stop) --stop;
        else for (auto& p:players) {
            if (p.attacking()) {
                if (++p.age>=p.duration()) begin(p,Move::Ready);
            } else if (p.age<spec(Move::Out).duration) ++p.age;
        }
        if (stageTicks && --stageTicks==0 && stage==Stage::Interval) { ++round; startRound(); }
        return;
    }
    if (stage==Stage::Countdown) {
        // A player can prepare a lane during the final camera settle and
        // buffer an opening action. Neither athlete moves before the bell.
        const Input inputs[]={a,b};
        for (int i=0;i<2 && stageTicks<=hz/2;++i) {
            const auto& in=inputs[i];
            if (in.guard!=Guard::Neutral) players[i].guard=in.guard;
            if (stageTicks<=bufferTicks && in.action!=Move::Ready)
                players[i].queued={in.action,in.guard,in.direction,bufferTicks};
        }
        if (!--stageTicks) stage=Stage::Fight;
        return;
    }
    const Input inputs[]={a,b};
    for (int i=0;i<2;++i) {
        auto& p=players[i];
        const auto& input=inputs[i];
        if (input.action==Move::Ready) continue;
        const int ttl=p.move==Move::Hold?techTicks+2:bufferTicks;
        p.queued={input.action,input.guard,input.direction,ttl};
    }
    if (stop) { --stop; return; }
    atContact=false;
    // Interpret both heavy presses against the same previously committed frame.
    // A wrong direction or an early heavy really commits to a punishable drive.
    for (int i=0;i<2;++i) {
        auto& p=players[i];
        const auto& enemy=players[1-i];
        const auto n=enemy.untilHit();
        if (p.queued.action==Move::Drive && !inputs[i].free && p.move==Move::Ready &&
            enemy.winding() && blade(enemy.move) && n<=parryTicks && n>0 &&
            p.queued.guard==incoming(enemy.guard) && glm::distance(p.pos,enemy.pos)<spec(enemy.move).reach+.32f)
            p.queued.action=Move::Parry;
    }
    auto& x=players[0].pos;
    auto& y=players[1].pos;
    const float distance=glm::distance(x,y);
    const auto before=distance>.001f?(y-x)/distance:glm::vec3(0,0,-1);
    if (players[0].move==Move::Hold) grapple(0,before);
    else if (players[1].move==Move::Hold) grapple(1,-before);
    move(0,a,before,distance);
    move(1,b,-before,distance);
    separate(x,y,before);
    const auto axis=glm::normalize(y-x);
    for (int i=0;i<2;++i) {
        auto& p=players[i];
        const auto target=i?-axis:axis;
        const bool loose=p.free && p.move==Move::Ready;
        const bool commit=p.attacking() && p.untilHit()>=-6;
        const auto aim=loose?(glm::length(p.velocity)>.3f?p.velocity:forwardOf(p.yaw)):commit?p.heading:target;
        const float turn=loose?.084f:p.move==Move::Stagger?.044f:.126f;
        p.yaw=angleDelta(p.yaw+std::clamp(angleDelta(facing(aim)-p.yaw),-turn,turn));
    }
    for (const auto& p:players) if (p.attacking() && !p.untilHit()) {
        contactFrame[0]=players[0];
        contactFrame[1]=players[1];
        atContact=true;
        break;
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
    add(winner); add(score[0]); add(score[1]); add(golden); add(stop);
    for (const auto& p:players) {
        vec(p.pos); vec(p.heading); vec(p.velocity); vec(p.momentum); real(p.yaw);
        real(p.stamina); add(unsigned(p.move)); add(p.age); add(p.hp); add(p.charge);
        add(unsigned(p.guard)); add(p.tired); add(p.regenDelay); add(p.guardDelay); add(p.stun);
        add(p.canLink); add(p.canTech); add(p.free); add(p.sprinting); add(p.follow); add(p.chain);
        const auto& q=p.queued;
        add(unsigned(q.action)); add(unsigned(q.guard)); add(q.ttl);
        real(q.direction.x); real(q.direction.y);
    }
    return h;
}

} // namespace badminton::racket

#include "Projects/Badminton/RacketMatch.hpp"
#include "Projects/Badminton/RacketOpponent.hpp"
#include <cassert>
#include <cstdio>

namespace {
using namespace badminton::racket;
using badminton::Guard;

void advance(Match& m,int ticks,Input a={},Input b={}) {
    for (int i=0;i<ticks;++i) m.step(a,b);
}

Match closeRange() {
    Match m;
    advance(m,m.stageTicks);
    assert(m.stage==Stage::Fight);
    m.players[0].pos.z=.62f;
    m.players[1].pos.z=-.62f;
    return m;
}

void lockedMovement() {
    auto m=closeRange();
    const Input right{{1,0}},forward{{0,1}},back{{0,-1}};
    m.step(right,right);
    assert(m.players[0].pos.x>0 && m.players[1].pos.x<0);
    m=closeRange();
    advance(m,hz,forward,forward);
    const auto gap=m.players[0].pos.z-m.players[1].pos.z;
    assert(gap>.8f && gap<1.f); // Both move toward the opponent; never swap sides.
    advance(m,4*hz,back,back);
    assert(m.players[0].pos.z==halfLength && m.players[1].pos.z==-halfLength);
}

// Tick zero starts the attack. On the contact tick the defender has held the
// requested action for exactly 'lead' ticks.
void exchange(Match& m,Move attack,Guard lane,Guard defense=Guard::Up,
              Move reaction=Move::Ready,int lead=0) {
    const int contact=spec(attack).hit;
    const auto before=m.eventId;
    m.step({.guard=lane,.action=attack},{.guard=defense});
    for (int i=1;i<=contact;++i) {
        assert(m.eventId==before);
        m.step({.guard=lane},{.guard=defense,.action=i==contact-lead?reaction:Move::Ready});
    }
    assert(m.eventId==before+1);
}

void guardAndRange() {
    for (auto lane:{Guard::Up,Guard::Left,Guard::Right}) {
        const Guard correct=lane==Guard::Left?Guard::Right:lane==Guard::Right?Guard::Left:Guard::Up;
        auto guarded=closeRange();
        exchange(guarded,Move::Tap,lane,correct);
        assert(guarded.event==Event::Block && guarded.source==1);
        assert(guarded.players[1].hp==100 && guarded.players[1].stamina<100);
        assert(!guarded.players[0].canLink);

        auto wrong=closeRange();
        exchange(wrong,Move::Tap,lane,lane==Guard::Up?Guard::Right:lane);
        assert(wrong.event==Event::Hit && wrong.players[1].hp==100-spec(Move::Tap).damage);
        advance(wrong,spec(Move::Tap).duration);
        assert(wrong.eventId==1); // No second hit during recovery.
    }

    auto late=closeRange();
    late.step({.guard=Guard::Left,.action=Move::Tap},{});
    advance(late,spec(Move::Tap).hit-1);
    late.step({},{.guard=Guard::Right});
    assert(late.event==Event::Hit); // A last-tick guard change has not settled.

    Match far;
    advance(far,far.stageTicks);
    exchange(far,Move::Tap,Guard::Left);
    assert(far.event==Event::Miss && far.players[1].hp==100 && !far.players[0].canLink);
}

void parryAndCounter() {
    auto m=closeRange();
    exchange(m,Move::Drive,Guard::Right,Guard::Left,Move::Parry,23);
    assert(m.event==Event::Parry && m.source==1 && m.players[1].charge==2);
    assert(m.players[0].move==Move::Stagger && m.players[1].hp==100);
    // Start the counter on the first recovery tick. The attacker's guard
    // cannot block while staggered, even when it points into the counter.
    advance(m,spec(Move::Recoil).duration-1);
    m.step({},{.guard=Guard::Left,.action=Move::Tap});
    advance(m,spec(Move::Tap).hit);
    assert(m.event==Event::Hit && m.source==1 && m.players[1].charge==3);
    assert(m.players[0].hp==100-spec(Move::Tap).damage);

    auto early=closeRange();
    exchange(early,Move::Drive,Guard::Right,Guard::Left,Move::Parry,24);
    assert(early.event==Event::Hit);
    auto wrong=closeRange();
    exchange(wrong,Move::Tap,Guard::Left,Guard::Left,Move::Parry,7);
    assert(wrong.event==Event::Hit);
}

void chargeAndSmash() {
    auto m=closeRange();
    auto& p=m.players[0];
    p.charge=2;
    m.step({.action=Move::Smash},{});
    assert(p.move==Move::Ready && p.charge==2 && p.stamina==100);
    p.charge=3;
    auto parried=m;
    exchange(m,Move::Smash,Guard::Up);
    assert(m.event==Event::Smash && p.charge==0 && m.players[1].hp==100-spec(Move::Smash).damage);
    exchange(parried,Move::Smash,Guard::Up,Guard::Up,Move::Parry,8);
    assert(parried.event==Event::Parry && parried.players[0].charge==0 && parried.players[1].hp==100);
}

void staminaAndBreak() {
    auto m=closeRange();
    auto& p=m.players[0];
    p.stamina=float(spec(Move::Tap).cost);
    p.regenDelay=5;
    m.step({.action=Move::Drive},{});
    assert(m.event==Event::Tired && p.move==Move::Ready);
    m.step({.action=Move::Tap},{});
    assert(!p.stamina && p.tired>0);
    advance(m,spec(Move::Tap).duration);
    m.step({.action=Move::Slip},{});
    assert(p.move==Move::Ready && p.tired>0);
    advance(m,6*hz);
    assert(p.tired==0 && p.stamina==100);

    m=closeRange();
    m.players[1].stamina=1;
    m.players[1].regenDelay=hz;
    exchange(m,Move::Drive,Guard::Up);
    const auto& defender=m.players[1];
    assert(m.event==Event::Break && defender.move==Move::Stagger);
    assert(defender.tired>0 && !defender.stamina && defender.hp==100);
}

void linksAndCancels() {
    auto m=closeRange();
    exchange(m,Move::Tap,Guard::Left);
    assert(m.players[0].canLink);
    advance(m,7);
    const Input follow{.guard=Guard::Right,.action=Move::Drive};
    m.step(follow,{}); // Too early.
    assert(m.players[0].move==Move::Tap);
    m.step({.guard=Guard::Left,.action=Move::Drive},{}); // Same lane.
    assert(m.players[0].move==Move::Tap);
    m.step(follow,{});
    assert(m.players[0].move==Move::Drive && m.players[0].guard==Guard::Right);
    assert(!m.players[0].canLink && m.players[0].age==0);

    for (Move move:{Move::Drive,Move::Shove}) {
        auto cancel=closeRange();
        cancel.step({.guard=Guard::Left,.action=move},{});
        advance(cancel,spec(move).hit-21);
        auto late=cancel;
        cancel.step({.action=Move::Cancel},{});
        assert(cancel.event==Event::Cancel && cancel.players[0].move==Move::Cancel);
        advance(cancel,spec(move).duration);
        assert(cancel.eventId==1 && cancel.players[1].hp==100);
        late.step({},{});
        late.step({.action=Move::Cancel},{});
        assert(late.players[0].move==move);
        advance(late,19);
        assert(late.players[1].hp==100-spec(move).damage);
    }
}

void sidelineClashAndSlip() {
    auto center=closeRange(),line=center;
    line.players[0].pos={halfWidth-1.34f,0,0};
    line.players[1].pos={halfWidth-.1f,0,0};
    for (auto* m:{&center,&line}) {
        exchange(*m,Move::Shove,Guard::Up,Guard::Up,Move::Parry,10);
        assert(m->event==Event::Break && m->players[1].hp==100-spec(Move::Shove).damage);
    }
    assert(line.players[1].stun>center.players[1].stun);
    advance(line,hz);
    assert(line.players[1].pos.x<=halfWidth);

    auto clash=closeRange();
    clash.step({.action=Move::Tap},{.action=Move::Tap});
    advance(clash,spec(Move::Tap).hit);
    assert(clash.event==Event::Clash && clash.eventId==1);
    for (const auto& p:clash.players) assert(p.hp==100 && p.move==Move::Recoil && !p.charge);

    auto dodge=closeRange(),tooLate=dodge;
    exchange(dodge,Move::Tap,Guard::Left,Guard::Up,Move::Slip,5);
    exchange(tooLate,Move::Tap,Guard::Left,Guard::Up,Move::Slip,4);
    assert(dodge.event==Event::Dodge && dodge.players[1].hp==100);
    assert(tooLate.event==Event::Hit && tooLate.players[1].hp<100);
}

void clockAndRematch() {
    Match m;
    const auto initial=m.digest();
    advance(m,m.stageTicks,{.action=Move::Drive});
    assert(m.stage==Stage::Fight && m.timeLeft==roundTicks && m.players[0].move==Move::Ready);
    advance(m,roundTicks);
    assert(m.timeLeft==0 && m.golden && m.stage==Stage::Fight);
    m.players[0].pos.z=.62f;
    m.players[1].pos.z=-.62f;
    exchange(m,Move::Tap,Guard::Left);
    assert(m.stage==Stage::Interval && m.score[0]==1 && m.winner==0);
    advance(m,m.stageTicks);
    assert(m.stage==Stage::Countdown && !m.golden && m.round==2);
    for (const auto& p:m.players) assert(p.hp==100 && p.stamina==100 && !p.charge);
    advance(m,m.stageTicks);
    m.timeLeft=1;
    --m.players[0].hp;
    m.step({},{});
    assert(m.stage==Stage::Interval && m.score[1]==1 && m.winner==1);
    advance(m,m.stageTicks);
    advance(m,m.stageTicks);
    m.players[0].pos.z=.62f;
    m.players[1].pos.z=-.62f;
    m.players[1].hp=1;
    exchange(m,Move::Tap,Guard::Right);
    assert(m.stage==Stage::Finished && m.score[0]==wins && m.players[1].move==Move::Out);
    advance(m,4*hz);
    assert(m.stage==Stage::Finished && m.winner==0);
    m.step({.rematch=true},{});
    assert(m.digest()==initial);
}

void offlineOpponent() {
    Match m;
    Opponent cpu;
    const int timeout=4*roundTicks;
    const float start=m.players[1].pos.z;
    bool approached=false,hit=false;
    for (int t=0;t<timeout && m.stage!=Stage::Finished;++t) {
        m.step({},cpu.think(m));
        approached|=m.players[1].pos.z>start+.5f;
        hit|=m.players[0].hp<100;
    }
    assert(approached && hit);
    assert(m.stage==Stage::Finished && m.winner==1 && m.score[1]==wins);

    // Keep the same opponent through a rematch. Walk forward and alternate
    // sides with quick taps, without reading the opponent's next decision.
    m.step({.rematch=true},cpu.think(m));
    assert(m.stage==Stage::Countdown && m.score[0]==0 && m.score[1]==0);
    Guard side=Guard::Left;
    bool attacked=false;
    for (int t=0;t<timeout && m.stage!=Stage::Finished;++t) {
        const auto& p=m.players[0];
        Input player{{0,1},side};
        if (t%(hz/5)==0 && p.stamina>=20 && glm::distance(p.pos,m.players[1].pos)<1.7f) {
            side=incoming(side);
            player.guard=side;
            player.action=Move::Tap;
        }
        m.step(player,cpu.think(m));
        attacked|=m.players[1].attacking();
    }
    assert(attacked);
    assert(m.stage==Stage::Finished && m.winner==0 && m.score[0]==wins);
}
} // namespace

int main() {
    lockedMovement();
    guardAndRange();
    parryAndCounter();
    chargeAndSmash();
    staminaAndBreak();
    linksAndCancels();
    sidelineClashAndSlip();
    clockAndRematch();
    offlineOpponent();
    std::puts("Badminton racket tests passed.");
}

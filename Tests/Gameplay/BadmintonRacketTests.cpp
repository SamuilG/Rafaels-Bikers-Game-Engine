#include "Projects/Badminton/RacketMatch.hpp"
#include "Projects/Badminton/RacketOpponent.hpp"
#include "Projects/Badminton/RacketInput.hpp"
#include "Projects/Badminton/RacketCamera.hpp"
#include "Projects/Badminton/RacketAudio.hpp"
#include "Projects/Badminton/RacketFeedback.hpp"
#include <cassert>
#include <string_view>
#include <random>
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
    assert(std::abs(gap-minSpace)<.001f); // Both move toward the opponent; never swap sides.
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
    advance(m,m.stop+m.players[1].duration()-1);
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
    advance(m,spec(Move::Tap).hit);
    advance(m,m.stop+spec(Move::Tap).duration-spec(Move::Tap).hit);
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
    advance(m,m.stop+10);
    const Input follow{.guard=Guard::Right,.action=Move::Drive};
    m.step(follow,{}); // Too early.
    assert(m.players[0].move==Move::Tap);
    m.step({.guard=Guard::Left,.action=Move::Drive},{}); // Same lane.
    assert(m.players[0].move==Move::Tap);
    m.step(follow,{});
    assert(m.players[0].move==Move::Drive && m.players[0].guard==Guard::Right);
    assert(!m.players[0].canLink && m.players[0].age==15 && m.players[0].chain==2);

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
    m.timeLeft=1;
    --m.players[1].hp;
    m.step({},{});
    assert(m.stage==Stage::Interval && m.score[0]==wins-1 && m.winner==0);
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

void guardWindowAndHitStop() {
    for (const auto stroke:{Move::Tap,Move::Drive,Move::Sweep,Move::Smash}) {
        for (const int lead:{0,parryTicks-1,parryTicks}) {
            auto duel=closeRange();
            duel.players[0].charge=3;
            exchange(duel,stroke,Guard::Right,Guard::Left,Move::Drive,lead);
            const bool parry=lead<parryTicks;
            assert(duel.event==(parry?Event::Parry:stroke==Move::Smash?Event::Smash:Event::Hit));
            assert(duel.players[1].hp==(parry?100:100-spec(stroke).damage));
            assert(duel.display(0).move==stroke && duel.display(0).untilHit()==0);
            assert(duel.display(1).move==(parry?Move::Parry:Move::Drive));
            const auto time=duel.timeLeft;
            advance(duel,duel.stop-1);
            assert(duel.stop==1 && duel.timeLeft==time && duel.display(0).untilHit()==0);
            duel.step({},{});
            assert(!duel.stop && duel.timeLeft==time && duel.display(0).move==duel.players[0].move);
        }
    }
    auto early=closeRange();
    exchange(early,Move::Drive,Guard::Left,Guard::Left,Move::Drive,9);
    assert(early.event==Event::Hit && early.players[1].hp<100);
    auto block=closeRange();
    block.players[1].hp=2;
    exchange(block,Move::Drive,Guard::Up);
    assert(block.event==Event::Block && block.players[1].hp==1 && block.players[0].canLink);
    auto faceAway=closeRange();
    faceAway.step({.action=Move::Tap},{.free=true});
    advance(faceAway,spec(Move::Tap).hit,{},{.free=true});
    assert(faceAway.event==Event::Hit && faceAway.players[1].free);
}

void grabsAndThrows() {
    auto grab=closeRange();
    exchange(grab,Move::Grip,Guard::Up);
    assert(grab.event==Event::Grab && grab.players[0].move==Move::Hold && grab.players[1].counterable());
    auto tech=grab,late=grab;
    // A counter on the last legal tick beats even a buffered follow-up.
    tech.step({.action=Move::Drive},{});
    advance(tech,tech.stop+techTicks-1);
    tech.step({},{.action=Move::Grip});
    assert(tech.event==Event::Tech && tech.source==1 && tech.players[0].move==Move::Recoil);
    advance(late,late.stop+techTicks);
    late.step({.direction={1,0},.action=Move::Grip},{.action=Move::Grip});
    assert(late.event==Event::Throw && late.players[1].hp==96 && late.players[1].momentum.x>10);
    advance(late,hz);
    assert(late.players[1].pos.x>1.3f && late.players[0].move==Move::Ready);
    auto escape=grab;
    advance(escape,escape.stop+gripDuration);
    for (const auto& p:escape.players) assert(p.move==Move::Ready && p.hp==100);
    // The held attack must wait for the tech window and keep its own guard.
    grab.step({.guard=Guard::Left,.action=Move::Drive},{});
    advance(grab,grab.stop+techTicks);
    assert(grab.players[0].move==Move::Hold);
    grab.step({},{});
    assert(grab.players[0].move==Move::Drive && grab.players[0].guard==Guard::Left);
    advance(grab,grab.players[0].untilHit(),{},{.guard=Guard::Right});
    assert(grab.event==Event::Hit && grab.players[1].hp==74);
    auto wall=closeRange();
    for (auto& p:wall.players) p.pos.x=halfWidth-.16f;
    exchange(wall,Move::Grip,Guard::Right);
    advance(wall,wall.stop+techTicks);
    wall.step({.direction={1,0},.action=Move::Grip},{});
    assert(wall.event==Event::Line && wall.players[1].hp==88 && wall.players[1].stun>100);
    advance(wall,hz);
    assert(wall.players[1].pos.x<=halfWidth);
    auto tied=closeRange();
    tied.step({.action=Move::Grip},{.action=Move::Grip});
    advance(tied,spec(Move::Grip).hit);
    assert(tied.event==Event::Tech && tied.players[0].move==tied.players[1].move);
    auto slip=closeRange();
    exchange(slip,Move::Grip,Guard::Up,Guard::Up,Move::Slip,5);
    assert(slip.event==Event::Grab && !slip.players[1].counterable());
    auto punish=closeRange();
    exchange(punish,Move::Grip,Guard::Up,Guard::Up,Move::Tap,19);
    assert(punish.event==Event::Miss && punish.players[1].winding());
}

void bufferAndChain() {
    Match pre;
    advance(pre,pre.stageTicks-bufferTicks);
    const auto standing=pre.players[0].pos;
    pre.step({.direction={1,0},.guard=Guard::Left,.action=Move::Drive},{});
    advance(pre,bufferTicks-1);
    assert(pre.stage==Stage::Fight && pre.players[0].pos==standing && pre.players[0].move==Move::Ready);
    pre.step({},{});
    assert(pre.players[0].move==Move::Drive && pre.players[0].guard==Guard::Left);
    auto m=closeRange();
    exchange(m,Move::Tap,Guard::Left);
    for (int hit=2;hit<=3;++hit) {
        auto& p=m.players[0];
        const auto next=incoming(p.guard);
        m.step({.guard=next,.action=Move::Tap},{});
        advance(m,m.stop+11);
        assert(p.guard!=next && p.chain==hit-1);
        m.step({},{});
        assert(p.guard==next && p.chain==hit && p.age==8);
        advance(m,p.untilHit());
        assert(m.event==Event::Hit);
    }
    assert(!m.players[0].canLink && m.players[1].hp==100-3*spec(Move::Tap).damage-4);
    advance(m,m.stop);
    m.step({.guard=Guard::Right,.action=Move::Tap},{});
    advance(m,bufferTicks);
    assert(m.players[0].chain==3 && !m.players[0].queued.ttl);
    auto queued=closeRange();
    queued.step({.action=Move::Slip},{});
    advance(queued,12);
    queued.step({.guard=Guard::Left,.action=Move::Drive},{});
    advance(queued,10);
    assert(queued.players[0].move==Move::Slip);
    queued.step({},{});
    assert(queued.players[0].move==Move::Drive && queued.players[0].follow);
    assert(queued.players[0].guard==Guard::Left && queued.players[0].age==15);
    auto chord=closeRange();
    chord.step({.action=Move::Tap},{});
    advance(chord,5);
    chord.step({.action=Move::Sweep},{});
    assert(chord.players[0].move==Move::Sweep && chord.players[0].stamina==100-spec(Move::Sweep).cost);
    auto sweep=closeRange();
    exchange(sweep,Move::Sweep,Guard::Left,Guard::Up,Move::Slip,7);
    assert(sweep.event==Event::Hit && sweep.players[1].hp==100-spec(Move::Sweep).damage);
}

void movementAndStances() {
    StanceSelector selector;
    Guard g=Guard::Up;
    auto sample=[&](glm::vec2 mouse,glm::vec2 stick={},float step=1.f/120) {
        return g=selector.sample(mouse,stick,step,g);
    };
    assert(sample({-3,0})==Guard::Up && sample({-4,-2})==Guard::Up);
    assert(sample({-2,0})==Guard::Left);
    assert(sample({1,29})==Guard::Left); // Recentering down is not a fourth lane.
    assert(sample({5,1})==Guard::Left && sample({4,0},{},.13f)==Guard::Left);
    assert(sample({5,0})==Guard::Right);
    assert(sample({},{-.4f,0})==Guard::Right);
    assert(sample({},{-.51f,0})==Guard::Left);
    assert(sample({},{0,-.35f})==Guard::Up); // Stick exit threshold is lower.
    assert(sample({},{.26f,0})==Guard::Up);
    assert(sample({},{.49f,0})==Guard::Up);
    assert(sample({8,-7})==Guard::Up);
    assert(sample({11,-3})==Guard::Right);
    assert(sample({8,-7})==Guard::Right);

    Match m;
    m.stage=Stage::Fight;
    const Input sprint{.direction={1,0},.free=true,.sprint=true};
    advance(m,hz/2,sprint,sprint);
    assert(m.players[0].pos.x>1.9f && m.players[1].pos.x==m.players[0].pos.x);
    assert(m.players[0].sprinting && !m.players[0].defending());
    advance(m,hz/2);
    assert(!m.players[0].sprinting && std::abs(m.players[0].yaw)<.0001f);
    std::mt19937 rng(72);
    for (int n=0;n<8000;++n) {
        const auto command=[&] {
            return Input{{float(int(rng()%3)-1),float(int(rng()%3)-1)},Guard(1+rng()%3),
                         rng()%31?Move::Ready:Move(1+rng()%9),true,rng()%8==0,rng()%2==0};
        };
        const auto a=command(),b=command();
        m.step(a,b);
        for (const auto& p:m.players) {
            assert(p.pos==court(p.pos) && std::isfinite(p.yaw));
            assert(p.stamina>=0 && p.stamina<=100 && p.hp>=0 && p.hp<=100);
        }
        assert(glm::distance(m.players[0].pos,m.players[1].pos)>=minSpace-.00001f);
    }
}

void shoulderAndRelock() {
    for (int fps:{30,60,120}) for (float range:{minSpace,1.75f,3.32f}) {
        Match m;
        m.stage=Stage::Fight;
        m.players[1].pos.z=m.players[0].pos.z-range;
        const float dt=1.f/fps;
        for (float aspect:{4.f/3,16.f/9,21.f/9}) for (int i=0;i<2;++i) {
            DuelCamera camera;
            const auto update=[&](bool free){return camera.update(m,i,dt,aspect,free);};
            const auto projected=[&](glm::mat4 view,int index) {
                const auto vp=glm::perspectiveRH_ZO(glm::radians(camera.fov()),aspect,.05f,100.f)*glm::inverse(view);
                const auto clip=vp*glm::vec4(m.players[index].pos+glm::vec3(0,1.5f,0),1);
                assert(clip.w>0 && std::abs(clip.y)<clip.w*.90f);
                return clip.x/clip.w;
            };
            auto view=update(false);
            assert(projected(view,i)<-.09f && projected(view,1-i)>.09f);
            camera.swapShoulder();
            for (int j=0;j<fps;++j) view=update(false);
            assert(projected(view,i)>.09f && projected(view,1-i)<-.09f);
            for (int j=0;j<fps;++j) {
                camera.turn({glm::pi<float>()/(.0033f*fps),0});
                view=update(true);
            }
            assert(camera.worldDirection({0,1}).y*(i?1:-1)>.98f);
            for (int j=0;j<fps;++j) {
                const glm::vec3 before=view[2];
                view=update(false);
                const float angle=std::acos(std::clamp(glm::dot(before,glm::vec3(view[2])),-1.f,1.f));
                assert(angle<dt*11.5f);
                for (int n=0;n<2;++n) {
                    const auto head=m.players[n].pos+glm::vec3(0,1.50f,0);
                    assert(glm::distance(glm::vec3(view[3]),head)>(n==i?1.f:.62f));
                }
            }
            assert(projected(view,i)>.09f && projected(view,1-i)<-.09f);
            camera.turn({0,1.e6f});
            assert(camera.orbitPitch()<1.f);
        }
    }
}

void impactAndFinish() {
    // Record two separate racket beds, as after the final IK pass. Neither
    // redrawing the same tick nor subsequent blade motion may move a spark.
    auto m=closeRange();
    Feedback fx;
    const auto render=[&](const Match& game,float shift) {
        const auto before=game.digest();
        fx.startFrame(game);
        for (int i=0;i<2;++i) {
            const glm::vec3 base{float(2*i)+shift,1,.32f};
            fx.track[i].record(game,i,{},{},base,base+glm::vec3(0,0,.27f));
        }
        fx.finishFrame(game);
        assert(before==game.digest());
    };
    exchange(m,Move::Drive,Guard::Left,Guard::Right,Move::Drive,5);
    render(m,0);
    assert(m.event==Event::Parry && fx.track[0].count==1);
    assert(glm::distance(fx.impact,glm::vec3(1,1,.462f))<1e-5f);
    const auto impact=fx.impact;
    render(m,0);
    assert(fx.track[0].count==1);
    advance(m,2);
    render(m,.1f);
    assert(fx.track[0].count==2 && fx.impact==impact);
    advance(m,hz);
    render(m,.2f);
    assert(fx.track[0].count==0 && fx.impact==impact);

    m=closeRange();
    m.players[1].hp=spec(Move::Drive).damage;
    fx={};
    render(m,0);
    exchange(m,Move::Drive,Guard::Left);
    render(m,.5f);
    assert(m.stage==Stage::Interval && m.winner==0 && m.stop>0);
    assert(glm::distance(fx.impact,glm::vec3(.5f,1,.462f))<1e-5f);
    assert(fx.track[1].lost>=spec(Move::Drive).damage && m.players[1].hp==0);
    advance(m,m.stop);
    assert(m.players[0].move==Move::Drive && m.players[0].untilHit()==0);
    m.step({},{});
    assert(m.players[0].untilHit()==-1 && m.players[1].move==Move::Out);
    advance(m,hz);
    render(m,.7f);
    assert(m.players[0].move==Move::Ready && fx.track[1].lost==0);
    advance(m,m.stageTicks);
    render(m,0);
    assert(fx.round==2 && fx.track[1].lost==100 && fx.track[1].hurt==0);
}

void audioMarkers() {
    // Repeated renders of the same frame must not play a second parry.
    auto m=closeRange();
    CourtAudio cue;
    cue.reset(m);
    int whoosh=0,parry=0,hit=0,end=0;
    auto play=[&](std::string_view name,float level,float pitch) {
        assert(level>0 && level<=1 && pitch>0);
        whoosh+=name=="duel_air";
        parry+=name=="duel_parry";
        hit+=name=="duel_drive";
        end+=name=="duel_end";
    };
    m.step({.action=Move::Drive},{});
    for (int i=1;i<=spec(Move::Drive).hit+16;++i) {
        m.step({},{.action=i==79?Move::Drive:Move::Ready});
        if (!(i%4)) cue.update(m,0,play);
        if (!(i%8)) cue.update(m,0,play);
    }
    assert(whoosh==1 && parry==1 && !hit && !end);
    m.timeLeft=1;
    m.players[0].hp=90;
    for (int i=0;i<hz;++i) {
        m.step({},{});
        cue.update(m,0,play);
    }
    assert(end==1 && m.winner==1);
}

void offlineOpponent() {
    Match m;
    Opponent cpu;
    const int timeout=6*roundTicks;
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
    guardWindowAndHitStop();
    grabsAndThrows();
    bufferAndChain();
    movementAndStances();
    shoulderAndRelock();
    impactAndFinish();
    audioMarkers();
    offlineOpponent();
    std::puts("Badminton racket tests passed.");
}

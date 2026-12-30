#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include "Projects/Badminton/CourtCamera.hpp"
#include "Projects/Badminton/Guard.hpp"
#include "Projects/Badminton/StrokePoseSolver.hpp"
#include "Projects/Badminton/TrajectoryReach.hpp"
#include <cassert>
#include <iostream>

using namespace badminton;

// Contact fixtures are in metres relative to the two original character rigs.
// The host derives these from the actual skeletal clips on each game start.
static Profiles fixture() {
    return {{
        {{ {{},0,1.6f}, {{.871f,1.587f,-.880f},.5f,1.2f}, {{.728f,1.442f,-.909f},.2f,.467f},
           {{.781f,.621f,-.872f},11.f/60,.50f}, {{-.641f,1.307f,-.946f},11.f/60,.50f},
           {{.454f,2.235f,-.469f},11.f/60,39.f/60}, {{.451f,.957f,-.916f},11.f/60,.5f}, {{},0,.533f},
           {{},0,1.6f}, {{},0,1.6f}, {{},0,20.f/60} }},
        {{ {{},0,1.6f}, {{.839f,1.491f,-.831f},.5f,1.2f}, {{.703f,1.359f,-.861f},.2f,.467f},
           {{.752f,.565f,-.828f},11.f/60,.50f}, {{-.626f,1.229f,-.891f},11.f/60,.50f},
           {{.433f,2.112f,-.443f},11.f/60,39.f/60}, {{.442f,.881f,-.874f},11.f/60,.5f}, {{},0,.533f},
           {{},0,1.6f}, {{},0,1.6f}, {{},0,20.f/60} }}
    }};
}

struct DirectCase {
    Guard guard;
    bool heavy;
    Motion low, high;
    glm::vec3 center;
    Shot shot;
    float depth;
};

static const DirectCase directCases[] = {
    {Guard::Left, false,Motion::LowLeftNet,  Motion::HighLeftNet,  {-.695f,.995f,-.910f}, Shot::NetShot,1.05f},
    {Guard::Left, true, Motion::LowLeftLift, Motion::HighLeftLift, {-.695f,.995f,-.910f}, Shot::Lift,   5.95f},
    {Guard::Right,false,Motion::LowRightNet, Motion::HighRightNet, {.772f,1.016f,-.980f}, Shot::NetShot,1.05f},
    {Guard::Right,true, Motion::LowRightLift,Motion::HighRightLift,{.772f,1.016f,-.980f}, Shot::Lift,   5.95f},
    {Guard::Up,   false,Motion::LowUpDrive,  Motion::HighUpDrive,  {.469f,1.669f,-.981f}, Shot::Drive,  4.76f},
    {Guard::Up,   true, Motion::LowUpClear,  Motion::HighUpClear,  {.454f,2.235f,-.469f}, Shot::Clear,  5.80f}
};

struct AttackCase {
    Guard guard;
    Motion low, high;
};

static const AttackCase attackCases[] = {
    {Guard::Left, Motion::LowLeftKill, Motion::HighLeftSmash},
    {Guard::Right,Motion::LowRightKill,Motion::HighRightSmash},
    {Guard::Up,   Motion::LowUpKill,   Motion::HighUpSmash}
};

static Profiles manualFixture() {
    auto profiles=fixture();
    for (auto& rig:profiles) {
        for (const auto& c:directCases) for (Motion motion:{c.low,c.high}) {
            auto& clip=rig[int(motion)];
            clip.center=c.center;
            clip.hit=(c.heavy?14.f:10.f)/60;
            clip.duration=(c.guard==Guard::Up ? (c.heavy?41.f:24.f) : (c.heavy?36.f:25.f))/60;
            clip.sweep.fill(clip.center);
        }
        for (const auto& a:attackCases) {
            // Attack markers coincide with the original volume contacts.
            rig[int(a.low)]=rig[int(directMotion(a.guard,false,false))];
            rig[int(a.high)]=rig[int(directMotion(a.guard,a.guard==Guard::Up,true))];
            rig[int(a.low)].duration=26.f/60;
            rig[int(a.high)].duration=(a.guard==Guard::Up?46.f:40.f)/60;
        }
    }
    return profiles;
}

static void runTicks(Match& m, int count, const Controls& held = {}) {
    for (int t=0;t<count;++t) m.stepFrame(held);
}

static void testGuardInput() {
    GuardInput mouse;
    Guard current=Guard::Neutral;
    const auto check=[&](glm::vec2 delta,Guard expected) {
        current=mouse.sample(delta,1.f/120,current);
        assert(current==expected);
    };
    check({-10,0},Guard::Neutral);
    mouse.reset(); // Partial motion before focus loss must not carry over.
    check({-10,0},Guard::Neutral);
    check({-10,0},Guard::Left);
    for (int i=0;i<120;++i) check({},Guard::Left);
    check({1,2},Guard::Left);
    check({2,-48},Guard::Up);
    check({48,3},Guard::Right);
    check({0,48},Guard::Neutral);
    check({10,0},Guard::Neutral);
    check({-15,0},Guard::Left); // quick reversal
    check({-14,-15},Guard::Left); // hysteresis near the sector boundary
    check({-12,-21},Guard::Up);
    check({10,0},Guard::Up);
    for (int i=0;i<20;++i) check({},Guard::Up);
    check({9,0},Guard::Up); // unfinished gesture expired
    check({6,0},Guard::Right);
}

static void testGuardClips() {
    struct Mapping {
        Guard direction;
        const char *low, *high, *moveLow, *moveHigh, *transfer;
    };
    const Mapping poses[]={
        {Guard::Neutral,"ReadyLow","ReadyHigh","Move","Move","SwitchStance"},
        {Guard::Up,"GuardLowUp","GuardHighUp","MoveLowUp","MoveHighUp","SwitchUp"},
        {Guard::Left,"GuardLowLeft","GuardHighLeft","MoveLowLeft","MoveHighLeft","SwitchLeft"},
        {Guard::Right,"GuardLowRight","GuardHighRight","MoveLowRight","MoveHighRight","SwitchRight"}
    };
    for (const auto& p:poses) {
        assert(guardClip(Motion::ReadyLow,p.direction,false)==p.low);
        assert(guardClip(Motion::ReadyHigh,p.direction,true)==p.high);
        for (bool high:{false,true}) {
            assert(guardClip(Motion::Move,p.direction,high)==(high?p.moveHigh:p.moveLow));
            assert(guardClip(Motion::SwitchStance,p.direction,high)==p.transfer);
            for (int i=0;i<int(motionNames.size());++i)
                if (Motion(i)==Motion::Ready || isStroke(Motion(i)))
                    assert(guardClip(Motion(i),p.direction,high)==motionNames[i]);
        }
    }
}

static void testStanceSwitch() {
    Match m(fixture());
    const auto start = m.players[0].pos;
    assert(!m.hud.highStance && m.hud.stanceBlend==0 && m.players[0].motion==Motion::ReadyLow);
    assert(m.hud.guard==Guard::Neutral);
    m.hud.guard=Guard::Left;
    m.stepFrame({.toggleStance=true});
    runTicks(m,14);
    const float partial = m.hud.stanceBlend;
    assert(m.hud.highStance && partial>0 && partial<1 && !m.players[0].striking());
    assert(m.players[0].motion==Motion::SwitchStance);
    assert(m.hud.guard==Guard::Left);
    m.hud.paused=true;
    m.stepFrame({.toggleStance=true});
    runTicks(m,60);
    assert(m.hud.highStance && m.hud.stanceBlend==partial);
    m.hud.paused=false;
    m.stepFrame({.toggleStance=true});
    assert(!m.hud.highStance && std::abs(m.hud.stanceBlend-partial)<.1f);
    runTicks(m,60);
    assert(m.hud.stanceBlend==0 && m.players[0].motion==Motion::ReadyLow);
    m.stepFrame({.toggleStance=true});
    runTicks(m,60);
    assert(m.hud.stanceBlend==1 && m.players[0].motion==Motion::ReadyHigh);
    assert(m.hud.guard==Guard::Left);
    assert(m.players[0].pos==start && m.players[1].motion==Motion::Ready && !m.hud.queued);
    auto reversed = m;
    reversed.stepFrame({.toggleStance=true});
    runTicks(reversed,24);
    assert(std::abs(reversed.hud.stanceBlend-partial)<.001f);
    runTicks(reversed,15);
    assert(reversed.hud.stanceBlend==0 && reversed.players[0].motion==Motion::ReadyLow);

    // Switching during the wind-up must preserve the contact tick and flight.
    m.hud.assisted=false;
    m.stepFrame({{},Shot::Clear});
    runTicks(m,5);
    auto uninterrupted = m;
    const auto serve=fixture()[0][int(Motion::Serve)];
    const int serveTicks=int(std::ceil((serve.hit+(serve.duration-serve.hit)/Match::swingTempo)/tick));
    for (int t=0;t<serveTicks;++t) {
        m.stepFrame({.toggleStance=t==0});
        uninterrupted.stepFrame({});
        assert(m.contacts==uninterrupted.contacts && m.shuttle.pos==uninterrupted.shuttle.pos);
        if (!m.contacts) assert(m.players[0].motion==Motion::Serve);
    }
    assert(m.contacts==1 && m.lastShot==Shot::LongServe);
    assert(m.players[0].motion==Motion::ReadyLow && !m.hud.highStance);
}

// Move freely after a long serve, before the CPU returns it, away from all
// boundaries. Compare distance over the same time including acceleration.
static float travel(bool high, glm::vec2 direction) {
    Match m(fixture());
    m.hud.assisted=false;
    if (high) m.stepFrame({.toggleStance=true});
    runTicks(m,60);
    m.stepFrame({{},Shot::Clear});
    runTicks(m,60);
    const auto start = m.players[0].pos;
    runTicks(m,35,{.direction=direction});
    assert(m.hud.phase==Phase::Rally && m.hud.receiver==1);
    const auto delta = m.players[0].pos-start;
    return glm::dot(delta,glm::normalize(glm::vec3(direction.x,0,-direction.y)));
}

static void testStanceMovement() {
    for (float x : {0.f,1.f}) {
        assert(travel(false,{x,1})>travel(true,{x,1}));
        assert(travel(true,{x,-1})>travel(false,{x,-1}));
    }
    const float lateral = travel(false,{1,0});
    assert(lateral>0 && std::abs(lateral-travel(true,{1,0}))<.001f);

    // Keep running forward throughout a high-to-low transfer. Normalize out
    // stamina so this checks the speed curve independently of fatigue.
    Match m(fixture());
    m.hud.assisted=false;
    m.stepFrame({.toggleStance=true});
    runTicks(m,60);
    m.stepFrame({{},Shot::Clear});
    runTicks(m,60);
    const Controls forward{.direction={0,1}};
    runTicks(m,15,forward);
    float last=0;
    for (int t=0;t<=40;++t) {
        const float energy=m.players[0].energy;
        auto c=forward;
        c.toggleStance=t==1;
        m.stepFrame(c);
        const float ratio=-m.players[0].velocity.z/(5.15f*(.74f+.26f*energy));
        if (t==0) assert(std::abs(ratio-.70f)<.001f);
        else assert(ratio>=last-.0001f && ratio-last<.02f);
        last=ratio;
    }
    assert(std::abs(last-1.f)<.001f);
}

static void feedBall(Match& m, int key) {
    const auto before=m.contacts;
    m.stepFrame({.feed=key});
    assert(m.hud.phase==Phase::Feeding && !m.hud.queued);
    for (int t=0;t<180 && m.contacts==before;++t) m.stepFrame({});
    assert(m.contacts==before+1 && m.lastHitter==1 && m.hud.receiver==0);
    assert(m.hud.phase==Phase::Rally && m.shuttle.pos.z<0);
}

static void testAssistAndTrajectoryDefaults() {
    for (bool gm:{false,true}) {
        Match game(manualFixture(),gm);
        assert(!game.hud.assisted && game.hud.showTrajectory);
        if (gm) {
            const auto start=game.players[0].pos;
            feedBall(game,8);
            runTicks(game,90);
            assert(game.players[0].pos==start && !game.hud.trajectory.empty());
        }
        game.hud.assisted=true;
        game.hud.showTrajectory=false;
        if (gm) {
            game.resetPractice();
            assert(game.hud.assisted && !game.hud.showTrajectory);
        }
        game.restart();
        assert(game.hud.gm==gm && game.hud.assisted && !game.hud.showTrajectory);
    }
}

static void testDash() {
    for (bool high:{false,true}) {
        Match m(manualFixture(),true);
        auto& p=m.players[0];
        m.stepFrame({.toggleStance=high});
        runTicks(m,50);
        const auto start=p.pos;
        const float sign=high?1.f:-1.f;
        const int duration=high?60:52;
        for (int frame=1;frame<=duration;++frame) {
            const float old=p.pos.z;
            m.stepFrame({.direction={1,0},.dash=frame==1 || frame==12,.toggleStance=frame==16});
            assert(p.dash.frame==frame && p.dash.high==high && p.dash.active()==(frame<duration));
            assert(p.pos.x==start.x && sign*(p.pos.z-old)>=-.00001f && p.motion!=Motion::Move);
            assert(std::abs(p.energy-.92f)<.00001f);
        }
        assert(std::abs(p.pos.z-start.z-(high?1.55f:-1.65f))<.00001f);
        const auto end=p.pos;
        runTicks(m,20);
        assert(p.pos==end && p.velocity==glm::vec3{});
        feedBall(m,4);
        assert(p.pos==end && !p.dash.active());
        m.stepFrame({.resetFeed=true});
        p.pos.z=high?7.6f:.6f;
        m.stepFrame({.dash=true,.toggleStance=true});
        runTicks(m,duration-1);
        assert(p.pos.z==(high?7.86f:.40f));
        m.stepFrame({.dash=true});
        assert(!p.dash.active());
    }

    // A green cue partway through a step must use that same step at contact.
    for (int digit:{0,9,2,7,8}) {
        const bool high=digit==2 || digit==7 || digit==8;
        const auto g=high?Guard::Up:digit==9?Guard::Left:Guard::Right;
        Match m(manualFixture(),true);
        m.hud.assisted=true;
        m.hud.guard=g;
        m.stepFrame({.toggleStance=high});
        runTicks(m,60);
        feedBall(m,digit);
        runTicks(m,digit==2?168:digit==7?144:digit==8?147:0);
        m.stepFrame({.dash=true});
        for (int i=0;i<20 && !m.hud.beats[int(g)].ready;++i) m.stepFrame({});
        const auto cue=m.hud.beats[int(g)];
        assert(cue.ready && m.players[0].dash.active());
        m.stepFrame({.swing=Swing{g,high}});
        for (int i=0;i<30 && !m.contact;++i) m.stepFrame({});
        assert(m.contact && m.hud.peakHit && glm::distance(cue.point,m.contact->cork)<.001f);
        const int frame=m.players[0].dash.frame;
        m.stepFrame({});
        assert(m.players[0].dash.frame==frame+1 && m.hud.recoveryLeft>0);
    }
}

static void testDirectionalDash() {
    const Controls forward{.direction={0,1},.dash=true};
    const Controls back{.direction={0,-1},.dash=true};
    Match practice(manualFixture(),true);
    auto& player=practice.players[0];
    const auto base=player.pos;
    practice.stepFrame({.toggleFocus=true});
    practice.stepFrame(back);
    assert(!player.dash.active() && !practice.hud.highStance && player.energy==1);
    practice.stepFrame({.toggleStance=true,.toggleFocus=true});
    runTicks(practice,50);
    practice.stepFrame(forward);
    assert(player.dash.active() && !player.dash.high && !practice.hud.highStance);
    assert(practice.hud.stanceBlend>0 && practice.hud.stanceBlend<1);
    runTicks(practice,51,{.direction=forward.direction});
    assert(practice.hud.stanceBlend==0 && !player.dash.active());
    assert(glm::distance(player.pos,base-glm::vec3(0,0,1.65f))<.00001f);

    // Completing the chord just after Shift should still cost only one step.
    Match late(manualFixture(),true);
    late.stepFrame({.dash=true});
    assert(late.players[0].dash.active() && !late.hud.highStance);
    runTicks(late,5); // 50 ms spread between the two presses
    late.stepFrame(back);
    assert(late.hud.highStance && late.players[0].dash.high);
    assert(std::abs(late.players[0].energy-.92f)<.00001f);
    late.stepFrame(forward);
    assert(late.hud.highStance && late.players[0].dash.frame==2);

    // The stance key still works at the boundary. No step, no stamina cost.
    Match boundary(manualFixture(),true);
    boundary.players[0].pos.z=7.86f;
    boundary.stepFrame(back);
    assert(boundary.hud.highStance && !boundary.players[0].dash.active());
    assert(boundary.players[0].energy==1.f);

    // RT keeps the selected stance even with the stick pulled backward.
    Match pad(manualFixture(),true);
    pad.stepFrame({.direction=back.direction,.dash=true,.dashAxis=0.f});
    assert(pad.players[0].dash.active() && !pad.players[0].dash.high && !pad.hud.highStance);

    // Aim at the floor, independently of the F8 path and H movement assist.
    // GM 0 is less than a step away. GM 3 is in front and must not steer us.
    for (bool assisted:{false,true}) for (int digit:{0,2,3,7,8}) {
        Match m(manualFixture(),true);
        m.hud.assisted=assisted;
        m.hud.showTrajectory=false;
        feedBall(m,digit);
        auto& p=m.players[0];
        const auto start=p.pos;
        auto delta=landing(m.shuttle)-start;
        delta.y=0;
        const auto expected=digit==3 ? glm::vec3(0,0,1.55f) :
                            digit==0 ? delta : 1.55f*glm::normalize(delta);
        m.stepFrame(back);
        assert(p.dash.active() && p.dash.high && m.hud.highStance);
        assert(m.hud.stanceBlend>0 && m.hud.stanceBlend<1);
        runTicks(m,59,{.direction=back.direction});
        assert(m.hud.stanceBlend==1 && !p.dash.active());
        assert(glm::distance(p.pos,start+expected)<.0001f);
        assert(std::abs(p.energy-.92f)<.00001f);

        // After a miss the previous forecast must no longer steer a step.
        if (digit==8 && !assisted) {
            runTicks(m,300);
            assert(m.hud.phase==Phase::Practice && !m.hud.showLanding);
            const auto after=p.pos;
            m.stepFrame(back);
            runTicks(m,59);
            assert(glm::distance(p.pos,after+glm::vec3(0,0,1.55f))<.0001f);
        }
    }
}

static void testHeldForwardChase() {
    const Controls press{.direction={0,1},.dash=true,.dashHeld=true};
    const Controls hold{.dashHeld=true};
    // Early starts leave room for the racket. Late starts have to brake
    // mid-run. Both must match the preview even across the dash/run seam.
    for (bool keepW:{false,true}) for (int digit:{1,3,4}) for (int delay:{0,29,50}) {
        Match m(manualFixture(),true);
        m.hud.assisted=keepW;
        m.hud.showTrajectory=false;
        const Guard guard=digit==3 ? Guard::Left : Guard::Right;
        m.hud.guard=guard;
        feedBall(m,digit);
        runTicks(m,delay);
        auto& p=m.players[0];
        const auto start=p.pos, goal=m.hud.landing;
        Controls held=hold;
        if (keepW) held.direction=press.direction;
        m.stepFrame(press);
        bool ran=false, clicked=false;
        float distance=glm::distance(start,goal);
        for (int n=1;n<=130 && p.dash.chase!=Chase::Planted;++n) {
            assert(p.dash.chase==Chase::Running && !m.hud.highStance && !p.dash.chain);
            assert(glm::distance(p.pos,goal)<=distance+.00001f);
            distance=glm::distance(p.pos,goal);
            if (!p.dash.active() && p.motion==Motion::Move && p.energy<.92f) ran=true;
            const auto cue=m.hud.beats[int(guard)];
            if (!clicked && cue.ready) {
                auto strike=m;
                Controls click=held;
                click.swing=Swing{guard,digit==3};
                strike.stepFrame(click);
                for (int i=0;i<30 && !strike.contact;++i) strike.stepFrame(held);
                assert(strike.contact && strike.hud.peakHit && strike.hud.receiver==1);
                assert(glm::distance(cue.point,strike.contact->cork)<.001f);
                assert(strike.players[0].dash.chase==Chase::Off);
                clicked=true;
            }
            m.stepFrame(held);
        }
        assert(clicked && p.dash.chase==Chase::Planted && m.hud.inRange==guard);
        assert(p.velocity==glm::vec3{} && !p.dash.active() && !m.contact);
        if (digit==1) assert(glm::distance(start,p.pos)<1.2f);
        // The late assisted start is already about 75 cm closer to
        // the net. One shortened stride covers that drop.
        else if (m.hud.assisted && delay==50) assert(!ran && glm::distance(start,p.pos)<1.65f);
        else assert(ran && glm::distance(start,p.pos)>1.65f);
        const auto stop=p.pos;
        auto late=m;
        auto click=held;
        click.swing=Swing{guard,false};
        late.stepFrame(click);
        for (int i=0;i<30 && !late.contact;++i) late.stepFrame(held);
        assert(late.contact && late.hud.receiver==1);
        runTicks(m,7,held);
        assert(p.pos==stop && p.velocity==glm::vec3{} && !p.striking());
        auto manual=m;
        manual.stepFrame({.direction={1,0}});
        assert(manual.players[0].dash.chase==Chase::Off && manual.players[0].pos.x>stop.x);
        for (int i=0;i<90 && m.hud.phase==Phase::Rally;++i) m.stepFrame(held);
        assert(m.hud.phase==Phase::Practice && p.dash.chase==Chase::Off);
    }
    // A preselected keyboard shot needs its authored contact point
    // rather than the edge of a mouse reach zone.
    for (int digit:{1,3,4}) {
        Match queued(manualFixture(),true);
        queued.hud.guard=digit==3 ? Guard::Left : Guard::Right;
        feedBall(queued,digit);
        auto first=press;
        first.stroke=Shot::Clear;
        queued.stepFrame(first);
        for (int i=0;i<150 && !queued.hud.receiver;++i) queued.stepFrame(hold);
        assert(queued.hud.receiver==1 && queued.contacts==2 && queued.lastShot==Shot::Clear);
    }
    // Releasing Shift keeps the original one-step lunge, including for
    // short serves. Re-holding the level alone cannot restart the chase.
    for (int digit:{1,4}) {
        Match m(manualFixture(),true);
        m.hud.guard=Guard::Right;
        feedBall(m,digit);
        m.stepFrame(press);
        const auto end=m.players[0].dash.end;
        runTicks(m,54);
        runTicks(m,4,hold);
        assert(m.players[0].pos==end && m.players[0].dash.chase==Chase::Off);
    }
    Match m(manualFixture(),true);
    m.hud.guard=Guard::Left;
    feedBall(m,3);
    m.stepFrame(press);
    runTicks(m,60,hold);
    assert(m.players[0].dash.chase==Chase::Running && glm::length(m.players[0].velocity)>1.f);
    auto focus=m;
    focus.stepFrame({.dashHeld=true,.toggleFocus=true});
    assert(focus.hud.focused && focus.players[0].dash.chase==Chase::Off);
    m.stepFrame({});
    assert(m.players[0].dash.chase==Chase::Off && m.players[0].velocity==glm::vec3{});
    feedBall(m,7);
    m.stepFrame(press);
    assert(m.players[0].dash.active() && m.players[0].dash.chase==Chase::Off);
}

static void testGuidedDashAndHeldRetreat() {
    const Controls shift{.dashHeld=true};
    const Controls retreat{.direction={0,-1},.dash=true,.dashHeld=true};

    // Both forward diagonals, a short step and a ball behind the player.
    // Neither the path overlay nor assisted running owns the forecast.
    for (bool assisted:{false,true}) for (int digit:{1,3,4,7}) {
        Match m(manualFixture(),true);
        m.hud.assisted=assisted;
        m.hud.showTrajectory=false;
        feedBall(m,digit);
        auto& p=m.players[0];
        const auto start=p.pos;
        auto delta=landing(m.shuttle)-start;
        delta.y=0;
        const auto step=delta.z<0 ? delta*(1.65f/std::max(1.65f,glm::length(delta))) : glm::vec3(0,0,-1.65f);
        m.stepFrame({.direction={0,1},.dash=true,.dashHeld=true});
        assert(!p.dash.high && !p.dash.chain && !m.hud.highStance);
        runTicks(m,51,shift);
        assert(glm::distance(p.pos,start+step)<.0001f && !p.dash.active());
        assert(std::abs(p.energy-.92f)<.00001f);
        m.stepFrame(shift);
        assert(!p.dash.active());
    }

    // Let go of S after starting. Shift alone chains the next step, with
    // no second key edge. Releasing it partway through finishes that step.
    Match free(manualFixture(),true);
    auto& p=free.players[0];
    const auto start=p.pos;
    free.stepFrame(retreat);
    runTicks(free,59,shift);
    assert(p.dash.chain && p.dash.frame==60 && std::abs(p.pos.z-start.z-1.55f)<.0001f);
    free.stepFrame(shift);
    assert(p.dash.frame==1 && p.dash.high && std::abs(p.energy-.84f)<.00001f);
    runTicks(free,12,shift);
    runTicks(free,47);
    assert(!p.dash.active() && !p.dash.chain && std::abs(p.pos.z-start.z-3.10f)<.0001f);
    runTicks(free,8);
    assert(p.pos==p.dash.end);
    // High stance + Shift alone. The last step ends at the court clamp.
    free.stepFrame({.dash=true,.dashHeld=true});
    runTicks(free,70,shift);
    assert(p.pos.z==7.86f && !p.dash.active() && !p.dash.chain);

    Match tired(manualFixture(),true);
    tired.players[0].energy=.15f;
    tired.stepFrame(retreat);
    runTicks(tired,60,shift);
    assert(!tired.players[0].dash.active() && std::abs(tired.players[0].pos.z-start.z-1.55f)<.0001f);
    Match focus(manualFixture(),true);
    focus.stepFrame(retreat);
    runTicks(focus,20,shift);
    const auto stopped=focus.players[0].pos;
    focus.stepFrame({.dashHeld=true,.toggleFocus=true});
    focus.stepFrame({.dashHeld=true,.toggleFocus=true});
    runTicks(focus,70,shift);
    assert(focus.players[0].pos==stopped && !focus.players[0].dash.chain);

    // Don't overshoot when the final step is shorter than a full stride.
    for (int digit:{0,2,7,8}) {
        Match m(manualFixture(),true);
        m.hud.assisted=false;
        feedBall(m,digit);
        auto goal=landing(m.shuttle);
        goal.y=0;
        m.stepFrame(retreat);
        float left=glm::distance(goal,start);
        const int steps=int(std::ceil(left/1.55f));
        for (int i=1;i<steps*60;++i) {
            m.stepFrame(shift);
            const float dist=glm::distance(goal,m.players[0].pos);
            assert(dist<=left+.00001f);
            left=dist;
        }
        assert(left<.001f && std::abs(m.players[0].energy-(1-.08f*steps))<.00001f);
        runTicks(m,3,shift);
        assert(!m.players[0].dash.active() && glm::distance(goal,m.players[0].pos)<.001f);
    }

    // Click during the first retreat and intercept during the second.
    // Forecast, swept contact and stamina must share one step sequence.
    for (int digit:{2,7,8}) {
        Match m(manualFixture(),true);
        m.hud.assisted=false;
        m.hud.guard=Guard::Up;
        m.stepFrame({.toggleStance=true});
        runTicks(m,50);
        feedBall(m,digit);
        runTicks(m,digit==2?110:digit==7?93:90);
        m.stepFrame(retreat);
        runTicks(m,57,shift);
        const auto cue=m.hud.beats[int(Guard::Up)];
        assert(cue.ready && cue.seconds>2*tick);
        m.stepFrame({.dashHeld=true,.swing=Swing{Guard::Up,true}});
        for (int i=0;i<30 && !m.contact;++i) m.stepFrame(shift);
        assert(m.contact && m.hud.peakHit && glm::distance(cue.point,m.contact->cork)<.001f);
        assert(m.players[0].dash.frame<30 && std::abs(m.players[0].energy-.72f)<.00001f);
    }
}

// Follow the imported clip clock independently of the HUD. Even a click on
// every tick must leave the current motion intact until the exact unlock tick.
static void checkRecoveryClock(Match m,const Profile& rig) {
    m.players[0].energy=1; // isolate the lockout from the separate stamina gate
    const auto& p=m.players[0];
    const auto motion=p.motion;
    const auto& action=rig[int(motion)];
    const auto swing=m.swingId;
    const float start=p.elapsed;
    const float total=(action.duration-start)/Match::swingTempo;
    assert(start+.00001f>=action.hit && total>0);
    const int frames=int(std::ceil((action.duration-start-.00001f)/(tick*Match::swingTempo)));
    const Controls click{.swing=Swing{Guard::Up,false}};
    for (int t=0;t<frames;++t) {
        assert(m.swingId==swing && p.motion==motion && p.rate==Match::swingTempo);
        assert(std::abs(p.elapsed-(start+t*tick*Match::swingTempo))<.00001f);
        assert(m.hud.recoveryTotal==total);
        assert(std::abs(m.hud.recoveryLeft-(total-t*tick))<.00001f);
        assert(!m.hud.windingUp() && !m.hud.queued);
        m.stepFrame(click);
    }
    assert(m.swingId==swing+1 && m.hud.windingUp());
    assert(m.hud.recoveryLeft==0 && m.hud.recoveryTotal==0);
}

static void testRecoveryAndEnergy() {
    using B=Swing::Button;
    const auto profiles=manualFixture();
    for (auto button:{B::Light,B::Heavy,B::Both,B::Precision}) {
        Match m(profiles,true);
        auto& p=m.players[0];
        if (button==B::Precision) m.stepFrame({.toggleFocus=true});
        const Controls click{.swing=Swing{Guard::Up,button}};
        p.energy=0;
        m.stepFrame(click);
        assert(!m.swingId && !p.striking() && m.hud.tiredLife>0);
        p.energy=.039f;
        m.stepFrame(click);
        assert(!m.swingId && m.hud.recoveryLeft==0);
        p.energy=1;
        m.stepFrame(click);
        assert(p.rate==Match::swingTempo && p.rate<1 && p.elapsed==tick*p.rate);
        const float energy=p.energy;
        for (int t=0;t<45 && !m.hud.recoveryLeft;++t) m.stepFrame(click);
        const auto& action=profiles[0][int(p.motion)];
        const float sweepEnd=action.hit+.05f;
        assert(p.elapsed>=sweepEnd-.00001f && p.elapsed<sweepEnd+tick*Match::swingTempo);
        const float remaining=(action.duration-p.elapsed)/Match::swingTempo;
        const int frames=int(std::ceil((remaining-.00001f)/tick));
        assert(m.hud.feedback==Feedback::Miss && std::abs(m.hud.recoveryLeft-remaining)<.00001f);
        assert(m.hud.recoveryTotal==m.hud.recoveryLeft && !m.hud.tiredLife);
        checkRecoveryClock(m,profiles[0]);
        const auto beforePause=p.elapsed;
        m.hud.paused=true;
        runTicks(m,10,click);
        assert(m.hud.recoveryLeft==m.hud.recoveryTotal && p.elapsed==beforePause);
        m.hud.paused=false;
        runTicks(m,frames-1,click);
        assert(m.swingId==1 && p.energy==energy && p.striking() && m.hud.recoveryLeft>0);
        m.stepFrame({});
        assert(m.swingId==1 && !p.striking() && !m.hud.recoveryLeft);
        m.stepFrame(click);
        assert(m.swingId==2 && p.striking());
    }
    // An artist can lengthen just one follow-through without touching any
    // gameplay constants. This clip ends halfway through a simulation tick.
    auto edited=profiles;
    edited[0][int(Motion::LowLeftNet)].duration+=9.5f*tick;
    Match custom(edited,true);
    custom.stepFrame({.swing=Swing{Guard::Left,false}});
    for (int i=0;i<40 && !custom.hud.recoveryLeft;++i) custom.stepFrame({});
    checkRecoveryClock(custom,edited[0]);

    // A shuttle can first enter the reach volume after RacketContact.
    // The sweep still hits, without replaying the first part of the tail.
    Match late(profiles,true);
    late.hud.assisted=false;
    late.hud.guard=Guard::Right;
    feedBall(late,4);
    late.stepFrame({.swing=Swing{Guard::Right,false}});
    runTicks(late,22);
    assert(late.hud.windingUp() && late.players[0].elapsed>late.strokeMarker());
    late.shuttle={late.players[0].pos+reachZone(Guard::Right).center,{0,0,1.f}};
    late.stepFrame({});
    assert(late.contact && late.contact->elapsed>late.strokeMarker());
    assert(late.players[0].elapsed==late.contact->elapsed);
    checkRecoveryClock(late,profiles[0]);

    Match join(profiles,true);
    join.players[0].energy=.04f;
    join.stepFrame({.swing=Swing{Guard::Right,B::Light}});
    join.stepFrame({.swing=Swing{Guard::Left,B::Join}});
    assert(join.swingId==1 && !join.hud.swingAttack && join.hud.tiredLife>0);
    assert(join.players[0].energy==0 && join.players[0].motion==Motion::LowRightNet);

    Match game(profiles);
    game.players[0].energy=0;
    game.stepFrame({.stroke=Shot::Clear});
    assert(!game.hud.queued && !game.players[0].striking());
    runTicks(game,60);
    game.stepFrame({.stroke=Shot::Clear});
    assert(game.hud.queued && game.players[0].motion==Motion::Serve);
    for (int i=0;i<60 && !game.contacts;++i) game.stepFrame({});
    assert(game.contacts==1);
    checkRecoveryClock(game,profiles[0]);
    game.stepFrame({.swing=Swing{Guard::Up,B::Heavy}});
    assert(!game.swingId && game.hud.recoveryLeft>0);

    Match m(profiles,true);
    m.hud.assisted=true;
    feedBall(m,2);
    m.players[0].energy=0;
    m.stepFrame({.stroke=Shot::Smash});
    assert(m.hud.tiredLife>0 && !m.hud.queued);
    m.players[0].energy=1;
    m.stepFrame({.stroke=Shot::Clear});
    for (int i=0;i<360 && !m.players[0].striking();++i) m.stepFrame({});
    assert(m.players[0].striking());
    m.stepFrame({.swing=Swing{Guard::Up,B::Light}});
    assert(!m.swingId && m.hud.queued);
    for (int i=0;i<80 && m.contacts==1;++i) m.stepFrame({});
    assert(m.contacts==2 && m.hud.recoveryLeft>0);
    checkRecoveryClock(m,profiles[0]);
    m.stepFrame({.feed=4});
    assert(!m.hud.recoveryLeft && !m.hud.tiredLife);
}

static void testImmediateSwings() {
    const auto profiles=manualFixture();
    for (bool gm:{false,true}) {
        Match light(profiles,gm);
        assert(light.hud.phase==(gm?Phase::Practice:Phase::Serve));
        light.hud.guard=Guard::Left;
        const Controls tap{.swing=Swing{Guard::Left,false}};
        light.hud.paused=true;
        light.stepFrame(tap);
        assert(!light.hud.swinging && light.players[0].energy==1.f);
        light.hud.paused=false;
        auto heavy=light;
        light.stepFrame(tap);
        heavy.stepFrame({.swing=Swing{Guard::Left,true}});
        assert(light.hud.swinging && !light.hud.swingHeavy && heavy.hud.swinging && heavy.hud.swingHeavy);
        assert(light.players[0].motion==Motion::LowLeftNet && heavy.players[0].motion==Motion::LowLeftLift);
        assert(heavy.players[0].energy<light.players[0].energy && light.players[0].energy<1.f);
        assert(!light.contacts && !heavy.contacts);

        // The selected guard can change, but the in-flight stroke cannot.
        light.hud.guard=Guard::Right;
        runTicks(light,10);
        assert(light.hud.swingGuard==Guard::Left && light.players[0].motion==Motion::LowLeftNet);
        runTicks(light,80);
        assert(!light.hud.swinging && light.hud.guard==Guard::Right);
        if (gm) assert(!light.contacts && light.hud.phase==Phase::Practice);
    }
    Match neutral(profiles,true);
    neutral.stepFrame({.swing=Swing{Guard::Neutral,true}});
    assert(neutral.hud.swingGuard==Guard::Up && neutral.players[0].motion==Motion::LowUpClear);

    // Clicking during the feeder's wind-up must not queue a future return.
    Match early(profiles,true);
    early.stepFrame({.feed=8});
    early.stepFrame({.swing=Swing{Guard::Right,false}});
    assert(early.hud.phase==Phase::Feeding && early.hud.swinging);
    runTicks(early,600);
    assert(early.contacts==1 && early.lastHitter==1 && early.hud.phase==Phase::Practice);

    // Swing freely while the CPU waits to serve. Its service clock and
    // stroke must stay independent, with no delayed player counter.
    Match duel(profiles);
    duel.stepFrame({.stroke=Shot::Drop});
    for (int t=0;t<1200 && !duel.points;++t) duel.stepFrame({});
    assert(duel.hud.server==1 && duel.points==1);
    while (duel.hud.phase==Phase::Point) duel.stepFrame({});
    const auto before=duel.contacts;
    duel.stepFrame({.swing=Swing{Guard::Right,true}});
    assert(duel.hud.swinging && duel.hud.phase==Phase::Serve);
    runTicks(duel,40);
    assert(duel.hud.feedback==Feedback::Miss && duel.contacts==before);
    runTicks(duel,145);
    assert(duel.hud.phase==Phase::Rally && duel.lastHitter==1 && duel.contacts==before+1);
}

static void checkMouseReturn(const Match& m,Guard guard) {
    assert(m.contact && m.shuttle.pos==m.contact->cork && m.shuttle.vel==m.contact->outgoing);
    const auto& hit=*m.contact;
    assert(m.hud.swingGuard==guard && hit.step==m.simulationStep && hit.fraction>=0 && hit.fraction<=1);
    assert(std::isfinite(glm::length(hit.outgoing)) && hit.outgoing.z<0);
    const auto zone=reachZone(guard,hit.jump.offset(hit.focusOffset));
    const auto local=rotate(hit.cork-hit.base,-hit.turn);
    const auto normal=rotate(zone.frontNormal(local),hit.turn);
    const auto target=mouseReturnTarget(hit.cork,normal,m.lastShot);
    assert(glm::distance(hit.outgoing,launch(hit.cork,target,m.lastShot).vel)<.0001f);
    if (m.hud.gm) {
        assert(glm::distance(m.hud.returnDirection,glm::normalize(hit.outgoing))<.00001f);
        if (glm::distance(local,zone.center)>.00001f)
            assert(glm::distance(m.hud.rawNormal,rotate(zone.outwardNormal(local,{}),hit.turn))<.00001f);
    }
    assert(!m.hud.trajectory.empty() && m.hud.trajectory.front()==hit.cork);
    assert(glm::distance(m.hud.trajectory.back(),landing(m.shuttle))<.001f);
}

static void testMouseAttacks() {
    using Button=Swing::Button;
    std::optional<Swing> pending;
    bufferMouseSwing(pending,Guard::Right,false,false,true);
    assert(!pending); // held without a new edge
    bufferMouseSwing(pending,Guard::Right,true,true,true);
    assert(pending && pending->button==Button::Both);
    for (bool firstRight:{false,true}) {
        pending.reset();
        bufferMouseSwing(pending,Guard::Left,!firstRight,firstRight,false);
        assert(pending && pending->button==(firstRight?Button::Heavy:Button::Light));
        // Two render frames can arrive before one simulation step.
        bufferMouseSwing(pending,Guard::Up,firstRight,!firstRight,true);
        assert(pending->button==Button::Both && pending->guard==Guard::Left);
        bufferMouseSwing(pending,Guard::Up,false,false,true);
        assert(pending->button==Button::Both && pending->guard==Guard::Left);
    }

    const auto profiles=manualFixture();
    for (bool high:{false,true}) {
        Match air(profiles,true);
        air.stepFrame({.toggleStance=high,.swing=Swing{Guard::Neutral,Button::Both}});
        assert(air.hud.swingAttack && air.hud.swingGuard==Guard::Up);
        assert(air.players[0].motion==(high?Motion::HighUpSmash:Motion::LowUpKill));
        assert(std::abs(air.players[0].energy-.86f)<.00001f);
        runTicks(air,41);
        assert(air.hud.feedback==Feedback::Miss && !air.contact);
        air.stepFrame({.swing=Swing{Guard::Left,Button::Join}});
        assert(air.swingId==1 && air.hud.feedback==Feedback::Miss);
        air.stepFrame({.resetFeed=true});
        assert(!air.hud.swingAttack && !air.hud.swinging);

        for (const auto& a:attackCases) {
            const auto guard=a.guard;
            Match ready(profiles,true);
            ready.hud.assisted=true;
            ready.hud.guard=guard;
            if (high) ready.stepFrame({.toggleStance=true});
            runTicks(ready,50);
            feedBall(ready,guard==Guard::Up?2:guard==Guard::Right?4:3);
            for (int t=0;t<420 && !ready.hud.beats[int(guard)].ready;++t) ready.stepFrame({});
            const auto beat=ready.hud.beats[int(guard)];
            assert(beat.ready);
            for (auto first:{Button::Both,Button::Light,Button::Heavy}) {
                auto m=ready;
                m.stepFrame({.swing=Swing{guard,first}});
                runTicks(m,2);
                if (first!=Button::Both) {
                    pending.reset();
                    bufferMouseSwing(pending,Guard::Neutral,first==Button::Heavy,first==Button::Light,true);
                    assert(pending && pending->button==Button::Join);
                    m.stepFrame({.swing=pending});
                }
                assert(m.swingId==1 && m.hud.swingAttack && m.hud.swingGuard==guard);
                assert(std::string_view(m.hud.swingLabel)==(high?"扣杀":"扑杀"));
                assert(m.players[0].motion==(high?a.high:a.low));
                for (int t=0;t<40 && !m.contact;++t) m.stepFrame({});
                assert(m.contact && m.hud.peakHit && m.contacts==2);
                assert(m.lastShot==(high?Shot::Smash:Shot::NetKill));
                assert(glm::distance(beat.point,m.contact->cork)<.001f);
                assert(m.contact->step-ready.simulationStep==unsigned(std::ceil(beat.seconds/tick)));
                checkMouseReturn(m,guard);
                checkRecoveryClock(m,profiles[0]);
                const auto land=m.hud.trajectory.back();
                assert(high ? land.z<-3.f : land.z<0 && land.z>-2.6f);
                const auto energy=m.players[0].energy;
                auto simultaneous=ready;
                simultaneous.stepFrame({.swing=Swing{guard,Button::Both}});
                runTicks(simultaneous,int(m.simulationStep-ready.simulationStep)-1);
                assert(std::abs(energy-simultaneous.players[0].energy)<.00001f);
                m.stepFrame({.swing=Swing{guard,Button::Join}});
                assert(m.swingId==1 && m.contact && m.contacts==2);
                runTicks(m,480);
                assert(m.hud.phase==Phase::Practice && glm::distance(m.shuttle.pos,land)<.001f);
            }
        }
        // Changing stance and guard while the second button arrives cannot
        // replace the initial choice or charge two swings.
        Match flip(profiles,true);
        flip.stepFrame({.toggleStance=high,.swing=Swing{Guard::Left,true}});
        flip.stepFrame({.toggleStance=true,.swing=Swing{Guard::Up,Button::Join}});
        assert(flip.hud.swingGuard==Guard::Left && flip.hud.highStance!=high);
        assert(std::string_view(flip.hud.swingLabel)==(high?"扣杀":"扑杀"));
        assert(flip.swingId==1 && std::abs(flip.players[0].energy-.86f)<.00001f);
    }
}

static void testSurfaceNormals() {
    const auto zone=reachZone(Guard::Up);
    const glm::vec3 x{1,0,0},y{0,1,0},z{0,0,1};
    for (auto axis:{x,-x,y,-y,z,-z})
        assert(glm::distance(zone.outwardNormal(zone.center+zone.radii*axis,z),axis)<.00001f);
    const auto delta=zone.radii*glm::vec3(.6f,.8f,0);
    const auto tangent=zone.radii*glm::vec3(-.8f,.6f,0);
    const auto n=zone.outwardNormal(zone.center+delta,z);
    assert(std::abs(glm::dot(n,tangent))<.00001f && glm::dot(n,delta)>0);
    assert(glm::distance(n,zone.outwardNormal(zone.center+.1f*delta,z))<.00001f);
    assert(zone.outwardNormal(zone.center,z)==-z);
    assert(zone.outwardNormal(zone.center,{})==-z);

    // Aim uses the gradient at the front surface for every depth on a
    // chord, even at the centre and slightly beyond a tangent by rounding.
    for (Guard guard:{Guard::Left,Guard::Right,Guard::Up}) {
        const auto area=reachZone(guard);
        assert(glm::distance(area.frontNormal(area.center),-z)<.00001f);
        const auto point=[&](float depth) {
            return area.center+area.radii*glm::vec3(.36f,.48f,depth);
        };
        const auto front=area.outwardNormal(point(-.8f),z);
        for (float depth:{-.8f,-.001f,0.f,.001f,.8f})
            assert(glm::distance(area.frontNormal(point(depth)),front)<.00001f);
        assert(glm::distance(area.frontNormal(area.center+area.radii*x*1.000001f),x)<.00001f);
    }
}

static void testMouseAim() {
    for (const auto& c:directCases) {
        const glm::vec3 start{0,c.center.y,3.5f};
        const auto aim=[&](glm::vec3 n) { return mouseReturnTarget(start,n,c.shot); };
        assert(aim({0,0,-1})==glm::vec3(0,0,-c.depth));
        const float deep=-aim({0,1,0}).z, shallow=-aim({0,-1,0}).z;
        assert(deep>c.depth && deep<length && shallow<c.depth && shallow>0);
        const float right=aim({1,0,0}).x;
        assert(right>aim({.6f,0,-.8f}).x && right==-aim({-1,0,0}).x);
        // Extreme cuts can still miss on either side. A wide contact
        // can be steered back into play.
        for (float side:{-1.f,1.f}) {
            const glm::vec3 wide{side*(width+.4f),start.y,start.z};
            const auto outside=mouseReturnTarget(wide,{side,0,0},c.shot);
            assert(outside.x*side>width && outside.x*side<=width+.18001f);
            assert(inCourt(mouseReturnTarget(wide,{-side,0,0},c.shot),1));
        }
    }
}

static void testDirectReturns() {
    const auto profiles=manualFixture();
    for (bool high:{false,true}) for (const auto& c:directCases) {
        const Motion motion=high ? c.high : c.low;
        assert(isDirect(motion) && directMotion(c.guard,c.heavy,high)==motion);
        Match m(profiles,true);
        m.hud.assisted=false;
        if (high) {
            m.stepFrame({.toggleStance=true});
            runTicks(m,60);
        }
        feedBall(m,8);
        // Keep the GM rally and its prediction, but supply a different
        // incoming flight that crosses the racket at the clip's contact time.
        const float hit=profiles[0][int(motion)].hit;
        const auto contact=m.players[0].pos+c.center;
        m.shuttle={contact-glm::vec3(0,0,4.f*hit),{0,1.f,4.f}};
        m.hud.guard=c.guard;
        auto miss=m;
        m.stepFrame({.swing=Swing{c.guard,c.heavy}});
        assert(m.players[0].motion==motion);
        for (int t=0;t<48 && m.contacts==1;++t) m.stepFrame({});
        assert(m.contacts==2 && m.lastHitter==0 && m.lastShot==c.shot);
        checkMouseReturn(m,c.guard);
        const auto end=landing(m.shuttle);
        const auto expected=m.hud.pathNet ? Verdict::Net : judge(end,1,false,0);
        runTicks(m,600);
        assert(m.contacts==2 && m.hud.verdict==expected && m.hud.phase==Phase::Practice);
        assert(glm::distance(m.shuttle.pos,end)<.001f);

        // Identical timing, wrong side. No magnetic snap to the opponent's ball.
        miss.hud.guard=c.guard==Guard::Left ? Guard::Right : Guard::Left;
        miss.stepFrame({.swing=Swing{miss.hud.guard,c.heavy}});
        runTicks(miss,120);
        assert(miss.contacts==1 && miss.lastHitter==1);
        assert(!miss.contact && !miss.strikeTarget());

        // Use the actual feed trajectory and assistance, with no overrides.
        Match guided(profiles,true);
        guided.hud.assisted=true;
        guided.hud.guard=c.guard;
        if (high) {
            guided.stepFrame({.toggleStance=true});
            runTicks(guided,60);
        }
        feedBall(guided,c.guard==Guard::Left?3:c.guard==Guard::Right?4:8);
        for (int t=0;t<360 && guided.contacts<2;++t) {
            const float lead=c.heavy?guided.hud.pressHeavy:guided.hud.pressLight;
            Controls click;
            if (lead>=0 && lead<=tick) click.swing=Swing{c.guard,c.heavy};
            guided.stepFrame(click);
        }
        assert(guided.contacts==2 && guided.lastShot==c.shot);
        checkMouseReturn(guided,c.guard);
        assert(guided.hud.attempt && std::isfinite(guided.hud.contactError));
    }
}

static void testLateReturns() {
    // Press 50 ms after entry, well after the green cue. Preserve the
    // ordinary window and reconstruct the contact from the incoming path.
    struct Case { int feed; Guard guard; int steps; };
    const Case cases[]={{0,Guard::Right,9},{9,Guard::Left,9},{2,Guard::Right,9},
                        {2,Guard::Up,14},{6,Guard::Right,7}};
    for (const auto& [feed,guard,steps]:cases) {
        Match m(manualFixture(),true);
        m.hud.guard=guard;
        m.hud.assisted=feed!=6;
        feedBall(m,feed);
        for (int i=0;i<360 && m.hud.inRange!=guard;++i) m.stepFrame({});
        runTicks(m,6);
        assert(m.hud.inRange==guard && !m.hud.beats[int(guard)].ready);
        const auto incoming=m.hud.trajectory;
        const auto index=m.hud.pathNext+steps-1;
        const auto press=m.simulationStep;
        m.stepFrame({.swing=Swing{guard,false}});
        for (int i=1;i<40 && !m.contact;++i) m.stepFrame({});
        assert(m.contact && !m.hud.peakHit && m.contact->step==press+steps);
        const auto expected=glm::mix(incoming.at(index-1),incoming.at(index),m.contact->fraction);
        assert(glm::distance(expected,m.contact->cork)<.00001f);
        assert(m.lastShot==(guard==Guard::Up?Shot::Drive:Shot::NetShot));
        checkMouseReturn(m,guard);
        assert(!m.hud.pathNet && inCourt(m.hud.trajectory.back(),1));
    }
}

static void testDuelMouseReturn() {
    // In a match the CPU must be able to read and intercept the new flight.
    Match m(manualFixture());
    m.hud.assisted=true;
    m.hud.guard=Guard::Up;
    m.stepFrame({.stroke=Shot::Clear});
    for (int i=0;i<900 && !m.hud.beats[int(Guard::Up)].ready;++i) m.stepFrame({});
    assert(m.contacts==2 && m.hud.beats[int(Guard::Up)].ready);
    m.stepFrame({.swing=Swing{Guard::Up,true}});
    for (int i=0;i<30 && !m.contact;++i) m.stepFrame({});
    checkMouseReturn(m,Guard::Up);
    assert(m.contacts==3 && m.lastShot==Shot::Clear && m.hud.receiver==1);
    for (int i=0;i<600 && m.contacts==3 && !m.points;++i) m.stepFrame({});
    assert(m.contacts==4 && m.lastHitter==1 && m.hud.receiver==0);
    for (int i=0;i<600 && !m.points;++i) m.stepFrame({});
    assert(m.points==1 && m.hud.score[0]+m.hud.score[1]==1);
}

static void testStringBed() {
    const auto socket=glm::rotate(glm::translate(glm::mat4(1),{1.12f,.94f,-.42f}),
                                  .61f,glm::normalize(glm::vec3(.3f,1,.1f)));
    const auto at=[&](glm::vec3 offset){
        const auto cork=glm::vec3(socket*glm::vec4(bedCenter+offset,1));
        return measureBed(socket,cork);
    };
    // Touching the incoming face off-centre counts. A tiny normal gap
    // outside the hoop, on the back face or through the bed does not.
    const auto hit=at({0,.0446f,-.013f});
    assert(hit.touching && hit.gap<.000001f);
    assert(!at({0,.20f,-.013f}).touching);
    assert(!at({.083f,.09f,-.013f}).touching);
    assert(!at({0,0,+.013f}).touching);
    assert(!at({0,0,0}).touching);
    assert(!at({0,0,-.020f}).touching);
}

static void testStrokeFlow() {
    // A constant-speed arc should keep both its phase and its direction
    // across a quaternion sign change in an exported clip.
    const glm::vec3 axis=glm::normalize(glm::vec3(-2,1,-.3f));
    const auto grip=glm::angleAxis(1.6f,glm::vec3(1,0,0));
    const auto turn=glm::angleAxis(.2f,axis)*grip;
    const glm::vec3 velocity(-4,2,-3),wrist(.12f,.5f,-.13f);
    auto release=stroke::tangent(wrist,wrist+velocity*.01f,grip,-turn,.01f);
    assert(glm::length(release.velocity-velocity)<.0001f);
    assert(glm::length(release.spin-20.f*axis)<.0001f);
    assert(glm::length(stroke::tangent(wrist,wrist,grip,-grip,.01f).spin)<.0001f);
    assert(std::abs(glm::dot(stroke::release(grip,turn,release.spin,-tick,0),grip))>.99999f);

    std::vector<stroke::UpperPose> keys(9);
    for (int i=0;i<9;++i) {
        const auto q=glm::angleAxis(.12f*(i-4),axis)*grip;
        keys[i].fill(i%2 ? -q : q);
    }
    assert(std::abs(glm::dot(stroke::soften(keys,4)[0],grip))>.99999f);
    keys[4][0]=glm::angleAxis(.9f,axis)*grip;
    const auto smooth=stroke::soften(keys,4);
    assert(glm::angle(smooth[0]*glm::inverse(grip))<.3f);
    assert(std::abs(glm::dot(smooth[1],grip))>.99999f);

    Match game(manualFixture(),true);
    game.hud.swingGuard=Guard::Up;
    game.players[0].motion=Motion::HighUpClear;
    const auto clear=stroke::style(game);
    game.players[0].motion=Motion::HighUpSmash;
    const auto smash=stroke::style(game);
    assert(clear.clear && !smash.clear && clear.overhead && smash.overhead);
    stroke::Detail a,b;
    stroke::follow(a,clear,.15f,.4f,1);
    stroke::follow(b,smash,.15f,.4f,1);
    assert(a.upper.x<0 && b.upper.x<2*a.upper.x);
}

static void testStrokeWrist() {
    const glm::quat identity(1,0,0,0);
    const glm::vec3 forearm=glm::normalize(glm::vec3(0,.4f,-1));
    const auto pronate=glm::angleAxis(.63f,forearm);
    const float axial=stroke::roll(pronate,forearm);
    assert(axial>0 && axial<.63f);
    assert(std::abs(stroke::roll(-pronate,forearm)-axial)<1e-6f);
    assert(std::abs(stroke::roll(glm::inverse(pronate),forearm)+axial)<1e-6f);
    assert(std::abs(stroke::roll(glm::angleAxis(.83f,glm::vec3(1,0,0)),forearm))<1e-6f);
    assert(glm::angle(stroke::limitWrist(identity,forearm,1))<.001f);
    for (const auto axis : {glm::vec3(.96f,.18f,-.20f),glm::vec3(0,-.94f,-.34f)}) {
        const auto adjusted=stroke::limitWrist(identity,glm::normalize(axis),1);
        const auto local=glm::inverse(adjusted)*glm::normalize(axis);
        assert(std::abs(std::asin(local.x))<.81f);
        assert(std::abs(std::atan2(local.y,-local.z)-.43f)<.75f);
    }

    // The wrist must stay inside reach even as the racket sweeps across
    // the contact point. Both the marker and the end of the blend are exact.
    const stroke::Style smash{1,.018f,.145f,false,false,true,false};
    const glm::vec3 lever(.18f,.45f,-.09f), velocity(-1,-3.2f,-3.9f);
    for (float d : {.76f,.92f,.99f,1.055f}) {
        const auto ball=d*glm::normalize(glm::vec3(.16f,.86f,-.42f));
        const auto grip=stroke::aim(smash,ball,lever,.60f);
        const auto wrist=ball-grip*lever;
        assert(glm::length(wrist)<.60f);
        const auto pose=.51f*forearm;
        for (int step=-12;step<=12;++step) {
            const float t=step*tick;
            const float influence=1-glm::smoothstep(0.f,.075f,std::abs(t));
            const auto hand=stroke::arc(pose,wrist,t*velocity,influence);
            const auto palm=stroke::release(identity,grip,{-22,-10,-4},t);
            assert(glm::length(hand)<.60f && std::abs(glm::length(palm)-1)<.00001f);
            if (!step) assert(glm::distance(hand+palm*lever,ball)<.00001f);
            if (!influence) assert(glm::distance(hand,pose)<.00001f && glm::angle(palm)<.001f);
        }
    }
}

static void testStrokeDetail() {
    const auto profiles=manualFixture();
    Match m(profiles,true);
    m.hud.guard=Guard::Right;
    stroke::Rhythm rhythm;
    runTicks(m,120);
    rhythm.advance(m);
    const auto ready=stroke::detail(m,rhythm,0,1.6f,false);
    assert(glm::length(ready.chest)>0 && glm::length(ready.upper-ready.freeUpper)>1);
    const auto phase=rhythm.phase;
    rhythm.advance(m); // the same frame can be evaluated twice
    assert(rhythm.phase==phase);
    m.hud.guard=Guard::Left;
    m.stepFrame({});
    rhythm.advance(m);
    assert(rhythm.phase>phase && rhythm.phase-phase<.03f && rhythm.side>0);
    m.hud.focusOffset={focusReach,0,0};
    assert(glm::length(stroke::detail(m,rhythm,0,1.6f,false).chest)<.1f*glm::length(ready.chest));

    // Outer fingers start closing first. A backhand braces the thumb.
    const auto loose=stroke::grip(-.2f,.36f,1,0,0);
    const auto loading=stroke::grip(-.07f,.36f,1,0,0);
    assert(loading[0]==loose[0] && loading[3]<loose[3]);
    assert(stroke::grip(-.07f,.36f,1,0,1)[4]<loading[4]);
    assert(stroke::grip(.36f,.36f,1,0,0)==loose);

    // Same clip, different dial settings. Reopening Q or changing its
    // displayed power must not retune a swing that has already started.
    const auto precision=[&](float power) {
        Match q(profiles,true);
        q.hud.guard=Guard::Left;
        Controls input;
        input.toggleFocus=true;
        input.aimDelta.y=-150;
        input.powerSteps=(power-.35f)/.05f;
        input.swing=Swing{Guard::Left,Swing::Button::Precision};
        q.stepFrame(input);
        assert(q.players[0].motion==Motion::LowLeftLift);
        q.hud.focusAim.power=.1f;
        assert(std::abs(q.precisionPower()-power)<1e-5f);
        const float hit=q.strokeMarker()+3*tick;
        const float end=profiles[0][int(q.players[0].motion)].duration;
        const auto sample=[&](float time,bool impact=false){
            return stroke::detail(q,rhythm,time,end,impact);
        };
        assert(sample(hit).upper==glm::vec3{}); // still inside the sweep
        q.contact.emplace();
        q.contact->swing=q.swingId;
        q.contact->elapsed=hit;
        q.hud.recoveryTotal=q.hud.recoveryLeft=(end-hit)/Match::swingTempo;
        const auto pin=sample(hit,true);
        assert(pin.chest==glm::vec3{} && pin.upper==glm::vec3{} && pin.hand==glm::vec3{});
        assert(sample(hit+.018f).lower==glm::vec3{});
        assert(sample(end).upper==glm::vec3{} && sample(end).hand==glm::vec3{});
        const auto lift=sample(hit+.13f);
        assert(lift.upper.x>0 && lift.upper.y<0);
        return std::pair{pin.open,lift.upper.x};
    };
    const auto soft=precision(.25f), hard=precision(.85f);
    assert(hard.first[3]<soft.first[3] && hard.second>soft.second*2);

    // GM keyboard returns can select different shots for the same motion.
    // Keep the selection through contact and release it with the clip.
    const auto keyboard=[&](Shot shot) {
        Match game(profiles,true);
        game.hud.assisted=true;
        stroke::Rhythm beat;
        game.stepFrame({.stroke=shot,.feed=2});
        beat.advance(game);
        assert(beat.selection==shot);
        for (int i=0;i<480 && game.lastHitter!=0;++i) {
            game.stepFrame({});
            beat.advance(game);
        }
        const Motion clip=game.players[0].motion;
        assert(game.lastHitter==0 && !game.selectedReturn() && beat.selection==shot);
        const auto& action=profiles[0][int(clip)];
        const auto pose=stroke::detail(game,beat,action.hit+.12f,action.duration,false);
        runTicks(game,180);
        beat.advance(game);
        assert(!beat.selection);
        return std::pair{clip,glm::length(pose.upper)};
    };
    const auto drop=keyboard(Shot::Drop), smash=keyboard(Shot::Smash);
    assert(drop.first==smash.first && drop.second<smash.second);

    // The dedicated Q brush keeps its own tangent for the whole cut.
    stroke::Detail brush;
    stroke::follow(brush,{1,0,0,true,false,false,true},.11f,.25f,.1f);
    assert(brush.upper==glm::vec3{} && brush.hand==glm::vec3{});
    m.simulationStep=0;
    rhythm.advance(m);
    assert(rhythm.phase==0 && rhythm.weight==0 && !rhythm.selection);
}

static void testReceivePreparation() {
    using V=glm::vec3;
    const V shoulder{.18f,1.14f,-.17f};
    for (auto g:{Guard::Left,Guard::Right,Guard::Up}) {
        const float side=g==Guard::Left?-1.f:1.f;
        const V ball=g==Guard::Up ? V(.48f,2.48f,-.83f) : V(side,.99f,-1.54f);
        const auto low=stroke::receivingPose(g,ball,shoulder,0,0);
        const auto high=stroke::receivingPose(g,ball,shoulder,1,0);
        assert(glm::distance(low.arm,high.arm)>.05f);
        assert(glm::distance(low.pole,high.pole)>.3f);
        if (g==Guard::Up) {
            const auto flat=stroke::receivingPose(g,{.4f,1.50f,-1},shoulder,0,0);
            assert(low.arm.y>flat.arm.y+.1f && low.arm.z>flat.arm.z+.15f);
            assert(high.balance.y>.29f && low.balance.y<0 && high.turn<0);
        } else {
            const auto q=stroke::receivingPose(g,ball,shoulder,0,1);
            const auto normal=q.grip()*V(0,0,-1);
            assert(q.arm.x*side>0 && q.pole.y<-.8f && q.balance.z>0);
            assert(q.shaft.x*side>.65f && std::abs(q.shaft.y)<.07f);
            assert(normal.y>.16f && normal.z<-.55f && q.reach<low.reach);
        }
        for (float high:{0.f,.25f,.5f,.75f,1.f}) for (float focus:{0.f,.5f,1.f}) {
            const auto pose=stroke::receivingPose(g,ball,shoulder,high,focus);
            assert(glm::length(pose.arm)>.26f && glm::length(pose.arm)<.59f);
            assert(glm::length(glm::cross(pose.arm,pose.pole))>.04f);
            assert(glm::distance(pose.grip()*V(0,1,0),glm::normalize(pose.shaft))<.0001f);
        }
    }

    Match m(manualFixture(),true);
    auto& h=m.hud;
    h.phase=Phase::Rally;
    h.receiver=0;
    h.guard=Guard::Right;
    auto& beat=h.beats[int(h.guard)];
    beat={true,false,0,.55f,{},{.87f,1.2f,-1.2f}};
    stroke::Preparation prep;
    const auto advance=[&](int n) {
        for(int i=0;i<n;++i) { ++m.simulationStep; prep.advance(m,false); }
    };
    advance(10);
    assert(prep.weight==0);
    beat.seconds=.20f;
    advance(6);
    const auto midway=prep.weight;
    prep.advance(m,false);
    assert(midway>0 && midway<.5f && prep.weight==midway);
    advance(11);
    assert(prep.weight==1 && prep.guard==Guard::Right);
    // The Q extension changes both the predicted time and the ball
    // position. Keep the current readiness and move towards the new cue.
    h.focused=true; h.focusGuard=Guard::Right; h.guard=Guard::Left;
    h.focusOffset={focusReach,0,0};
    beat.seconds=.50f; beat.local.y=.92f;
    advance(1);
    assert(prep.guard==Guard::Right && prep.focus==1 && prep.weight==1);
    assert(prep.ball.y>beat.local.y && prep.ball.y<1.2f);
    h.focused=false; h.focusGuard=Guard::Neutral; h.focusOffset={};
    h.beats[int(Guard::Left)]={true,true,0,.20f,{}, {-1,1,-1}};
    advance(1);
    assert(prep.guard==Guard::Right && prep.weight<1 && prep.weight>.9f);
    advance(40);
    assert(prep.guard==Guard::Left && prep.weight==1 && prep.ball.x<0);
    m.players[0].dash.frame=0;
    advance(8);
    assert(std::abs(prep.weight-.72f)<.0001f);
    m.players[0].dash={};
    h.jump.frame=0; advance(16);
    assert(prep.weight==0);
    h.jump={}; h.receiver=1; advance(18);
    assert(prep.weight==0);
    h.receiver=0; advance(18);
    assert(prep.weight==1);
    m.players[0].motion=Motion::LowLeftNet;
    advance(1);
    assert(prep.weight==0);
    m.simulationStep=0;
    prep.advance(m,false);
    assert(prep.guard==Guard::Neutral && prep.weight==0);
}

static void testReceiveTracking() {
    // Let the shuttle fly through the receiver without pressing a button.
    // The cue ends before entry on these descending feeds.
    struct Case { int feed; Guard guard; bool high; };
    for (const auto& c : {Case{3,Guard::Left,false},Case{4,Guard::Right,false},
                          Case{7,Guard::Up,true},Case{9,Guard::Left,false}}) {
        Match m(manualFixture(),true);
        m.hud.assisted=true;
        m.hud.guard=c.guard;
        if (c.high) m.stepFrame({.toggleStance=true});
        runTicks(m,50);
        feedBall(m,c.feed);
        stroke::Preparation prep;
        bool read=false, entered=false, left=false;
        float entryY=0;
        for (int i=0;i<400;++i) {
            m.stepFrame({});
            const auto last=prep.ball;
            prep.advance(m,false);
            const auto& h=m.hud;
            if (h.beats[int(c.guard)].ready) read=true;
            if (h.inRange==c.guard) {
                assert(read && prep.guard==c.guard && prep.weight>.99f);
                assert(!h.beats[int(c.guard)].ready);
                if (!entered) entryY=prep.ball.y;
                entered=true;
                const auto& p=m.players[0];
                const auto local=rotate(m.shuttle.pos-p.pos,-p.turn);
                assert(glm::distance(prep.ball,local)<=glm::distance(last,local)+1e-5f);
            } else if (entered) {
                assert(prep.ball.y<entryY-.25f && prep.release);
                assert(prep.weight<1 && prep.weight>.9f);
                left=true;
                break;
            } else if (read) {
                assert(prep.weight>.99f);
            }
        }
        assert(left);
        for (int i=0;i<24;++i) {
            const float before=prep.weight;
            m.stepFrame({});
            prep.advance(m,false);
            assert(prep.weight<=before && before-prep.weight<.08f);
        }
        assert(prep.weight==0 && m.contacts==1);
    }

    // An unpredicted entry still tracks the real local cork. Q chooses
    // the locked side and its translated zone even if the mouse has moved.
    Match m(manualFixture(),true);
    auto& h=m.hud;
    auto& p=m.players[0];
    h.phase=Phase::Rally;
    h.receiver=0;
    h.focused=true; h.focusGuard=Guard::Right; h.guard=Guard::Left;
    h.focusOffset={focusReach,0,0};
    p.pos={-.5f,0,3}; p.turn=.53f;
    stroke::Preparation prep;
    const auto place=[&](glm::vec3 local) {
        m.shuttle.pos=p.pos+rotate(local,p.turn);
        ++m.simulationStep;
        h.inRange=reachZone(Guard::Right,h.zoneOffset()).contains(local) ? Guard::Right : Guard::Neutral;
        prep.advance(m,false);
    };
    const glm::vec3 point{1.56f,1.22f,-.74f};
    assert(!reachZone(Guard::Right).contains(point));
    for (int i=0;i<18;++i) place(point);
    assert(prep.guard==Guard::Right && prep.weight==1 && glm::distance(prep.ball,point)<.0001f);
    place({1.4f,.82f,-.55f});
    assert(prep.ball.y<point.y && prep.ball.z>point.z);
    const auto saved=prep.ball;
    prep.advance(m,false);
    assert(prep.ball==saved);
    auto other=prep;
    place({1.90f,.82f,-.55f});
    assert(h.inRange==Guard::Neutral && prep.weight<1);
    m.shuttle.pos={-6,0,2};
    other.advance(m,false);
    assert(other.ball==prep.ball && other.weight==prep.weight);
}

static void testReceiveApproach() {
    using footwork_detail::focusApproach;
    // Sweep a cork into each locked Q volume. The preview is visual
    // only, including on the last valid tick of the authored sweep.
    for (const auto g:{Guard::Left,Guard::Right,Guard::Up}) {
        Match m(manualFixture(),true);
        auto& h=m.hud;
        auto& p=m.players[0];
        h.phase=Phase::Rally; h.receiver=0;
        h.focused=h.swinging=h.swingSpin=true;
        h.focusGuard=h.swingGuard=g;
        h.focusOffset=focusAxis(g)*focusReach;
        p.pos={.3f,0,3.2f}; p.turn=.28f;
        p.motion=directMotion(g,false,false);
        p.elapsed=tick;
        const auto zone=reachZone(g,h.focusOffset);
        const auto flight=[&](int first) {
            h.pathNext=1;
            h.trajectory.clear();
            for (int i=0;i<35;++i) {
                auto q=zone.center;
                if (g==Guard::Up) q.y+=zone.radii.y+(first-i-.5f)*.03f;
                else q.z-=zone.radii.z+(first-i-.5f)*.03f;
                h.trajectory.push_back(p.pos+rotate(q,p.turn));
            }
            m.shuttle.pos=h.trajectory.front();
        };
        flight(13);
        const auto predicted=focusApproach(m);
        assert(predicted && zone.contains(predicted->cork));
        assert(std::abs(predicted->marker-m.strokeMarker())<.00001f);
        assert(!m.contact && !m.strikeTarget() && !h.beats[int(g)].ready);
        flight(25);
        const auto edge=focusApproach(m);
        assert(edge && std::abs(edge->marker-26*tick)<.00001f);
        assert(glm::length((edge->cork-zone.center)/zone.radii)>.999f);
        flight(26); // outside the original tolerance
        assert(!focusApproach(m));
        flight(4); // live entry still leaves time to start the normal step
        assert(!focusApproach(m));
        flight(14);
        h.jump.frame=1;
        assert(!focusApproach(m));
        h.jump={}; h.focused=false;
        assert(!focusApproach(m));
        h.focused=true; h.pathNet=true;
        assert(!focusApproach(m));
    }

    // A stride may briefly hide the cue. Keep the arms loading but
    // don't carry that prediction through an actual change of guard.
    Match m(manualFixture(),true);
    auto& h=m.hud;
    h.phase=Phase::Rally; h.receiver=0; h.guard=Guard::Right;
    m.players[0].motion=Motion::Move;
    auto& beat=h.beats[int(Guard::Right)];
    beat={true,false,0,.46f,{},{.7f,1.4f,-1.35f}};
    stroke::Preparation prep;
    const auto next=[&]{ ++m.simulationStep; prep.advance(m,false); };
    next(); next();
    const float start=prep.weight;
    beat={};
    for (int i=0;i<10;++i) next();
    assert(prep.weight>start && prep.weight<=.5f && !beat.active && !m.contact);
    const float carried=prep.weight;
    h.guard=Guard::Left;
    next();
    assert(prep.weight<carried);
    for (int i=0;i<20;++i) next();
    assert(prep.weight==0);
}

static void testMovementContacts() {
    using namespace footwork_detail;
    const V right{1,0,0}, forward{0,0,-1};
    struct Contact {
        V start{};
        int frames=0;
        void check(V point) {
            if (point.y>.001f) { frames=0; return; }
            if (!frames++) start=point;
            if (frames>=3) assert(glm::distance(flat(start),flat(point))<.01f);
        }
    };
    for (float stance:{0.f,1.f}) {
        assert(openingFoot(right,stance)==1 && openingFoot(-right,stance)==0);
        assert(openingFoot(forward,stance)==(stance==0));
        assert(openingFoot(-forward,stance)==(stance==1));
        for (auto direction:{right,-right,forward,-forward}) {
            const bool high=stance>0;
            const float pace=5.15f*((high?direction.z<0:direction.z>0)?.70f:1.f);
            const auto ready=[&](V base) {
                Pose p;
                p.hip=base+V(.03f,high?.912f:.752f,.037f);
                p.feet[0]=planted(base+(high?V(-.236f,0,-.225f):V(-.271f,0,.215f)),high?-.105f:.559f);
                p.feet[1]=planted(base+(high?V(.236f,0,.275f):V(.257f,0,-.268f)),high?-.96f:-.122f);
                return p;
            };
            Locomotion track;
            V root{};
            auto pose=ready(root);
            Contact toeHold[2],heelHold[2];
            float height=0;
            int contacts[2]{};
            for (int i=0;i<190;++i) {
                // Two runs separated by the same eight-tick stop as the GM recording.
                const int t=i<64?i:i-64;
                const float speed=t>=0 && t<56 ? std::min(pace,(t+1)*43*tick) : 0;
                const auto last=root;
                root+=direction*((i<64?1.f:-1.f)*tick*speed);
                const auto guard=ready(root);
                if (speed>0 || track.active) pose=track.walk(guard,pose,{root,0},last,stance,tick);
                if (i==5) {
                    const int first=openingFoot(direction,stance);
                    assert(pose.feet[first].anchor.y>.01f && pose.feet[1-first].anchor.y<.001f);
                }
                if (i>=20 && i<56) height+=pose.hip.y/36.f;
                for (int j=0;j<2;++j) {
                    const auto& shoe=pose.feet[j];
                    toeHold[j].check(shoe.anchor);
                    heelHold[j].check(shoe.anchor+shoe.rot*V(0,0,.262f));
                    if (speed>0 && toeHold[j].frames==3) ++contacts[j];
                }
                if (track.active) {
                    const auto held=track.walk(guard,pose,{root,0},root,stance,0);
                    assert(held.hip==pose.hip && held.feet[0].anchor==pose.feet[0].anchor &&
                           held.feet[1].anchor==pose.feet[1].anchor);
                }
            }
            assert(!track.active && contacts[0]>=2 && contacts[1]>=2);
            assert(high ? height>.837f && height<.91f : height>.72f && height<.80f);
        }
    }
}

static void testOverheadSteps() {
    using namespace footwork_detail;
    assert(forehandOverhead(Motion::LowUpClear));
    assert(!forehandOverhead(Motion::HighUpDrive));
    for (const auto motion:{Motion::HighUpClear,Motion::HighUpSmash}) {
        assert(forehandOverhead(motion));
        Match m(manualFixture());
        m.hud.stanceBlend=1;
        m.contact.emplace();
        m.contact->motion=motion;
        Base base{{0,0,6},0};
        auto pose=OverheadSteps::landingTarget(base,base.point({.016f,.986f,-.044f}));
        OverheadSteps steps;
        steps.receive(pose,m,base,1.8f,0);
        const auto lead=[&]() { return pose.feet[0].ankle().z-pose.feet[1].ankle().z; };
        float bottom=1;
        int supports[2]{};
        for (int i=1;i<=115;++i) {
            const auto last=base.position;
            if (i<=35) base.position.z-=3*tick;
            const auto before=pose;
            pose=steps.advance(base,last,m,tick);
            bottom=std::min(bottom,pose.hip.y);
            if (i==1) assert(pose.feet[0].anchor.y==0 && pose.feet[1].anchor.y>.02f);
            if (i>=4 && i<=12) assert(lead()>.3f && pose.feet[1].anchor.y==0);
            for (int j=0;j<2;++j) {
                const auto a=before.feet[j].anchor;
                const auto b=pose.feet[j].anchor;
                if (a.y<.001f && b.y<.001f) {
                    assert(glm::distance(flat(a),flat(b))<.002f);
                    if (i<=35) ++supports[j];
                }
            }
        }
        assert(supports[0]>10 && supports[1]>10);
        assert(std::abs(bottom-(motion==Motion::HighUpSmash?.735f:.766f))<.003f);
        assert(steps.settled() && std::abs(lead()-.162f)<.001f);
        // A repeated swing can keep the upper body busy while the
        // logical player starts moving again. A planted sole must hold.
        const auto last=base.position;
        base.position.x+=.025f;
        const auto moved=steps.advance(base,last,m,tick);
        assert(!steps.settled());
        assert(glm::distance(pose.feet[0].anchor,moved.feet[0].anchor)<.002f ||
               glm::distance(pose.feet[1].anchor,moved.feet[1].anchor)<.002f);
    }

    // Keep the torso extended through a moving overhead miss. Losing
    // the visual forecast must neither teleport the hip nor score a hit.
    Match m(manualFixture());
    Base base{{0,0,6},0};
    auto& player=m.players[0];
    player.motion=Motion::HighUpSmash;
    player.elapsed=m.strokeMarker();
    m.hud.stanceBlend=1;
    m.hud.swinging=true;
    m.hud.receiver=0;
    m.hud.pathNext=1;
    m.hud.trajectory={base.point({.33f,2.325f,-1.35f})};
    Pose start;
    start.hip=base.point({0,.87f,0});
    start.feet[0]=planted(base.point({-.23f,0,-.20f}),0);
    start.feet[1]=planted(base.point({.23f,0,.27f}),0);
    OverheadSteps steps;
    const auto reach=steps.drive(m,base,start,base.position,tick,false);
    assert(steps.anticipated && base.local(reach.hip).z<-.30f);
    m.hud.recoveryTotal=m.hud.recoveryLeft=.4f;
    const auto miss=steps.drive(m,base,reach,base.position,tick,false);
    assert(glm::distance(reach.hip,miss.hip)<.01f);
    m.hud.recoveryLeft=.2f;
    const auto end=steps.drive(m,base,miss,base.position,tick,false);
    assert(glm::distance(end.hip,start.hip)<.001f && !m.contact && !steps.landed());
}

static void testTravelFacing() {
    using namespace footwork_detail;
    for (int hz : {30,60,120}) for (float high : {0.f,1.f})
    for (auto guard : {Guard::Neutral,Guard::Up,Guard::Left,Guard::Right}) {
        stroke::RunningGuard run;
        const auto& facing=run.facing;
        const float dt=1.f/hz;
        const Base base{{0,0,3},.6f};
        const auto move=[&](V dir,int steps,bool tracking=false) {
            const auto delta=rotate(dir*(5*dt),base.turn);
            for (int i=0;i<steps;++i) run.advance({},base,delta,high,guard,dt,true,tracking);
        };
        // Turn in court space even when no mouse direction has been chosen.
        move({1,0,0},hz/10);
        assert(facing.eyes.angle<facing.chest.angle && facing.chest.angle<facing.hips.angle);
        assert(facing.hips.angle<0);
        if (guard==Guard::Neutral) assert(run.weight==0);
        move({1,0,0},hz/2);
        // A pose already facing the opposite sideline must still turn.
        assert(.52f+facing.chest.offset(.52f)<-.4f && facing.eyes.angle<-.65f);
        const float right=facing.eyes.angle;
        run.advance({},base,{},high,guard,0,false);
        assert(facing.eyes.angle==right);
        move({-1,0,0},1);
        assert(facing.eyes.angle>right && facing.eyes.angle<0);
        move({-1,0,0},hz/2);
        assert(-.77f+facing.chest.offset(-.77f)>.4f && facing.eyes.angle>.65f);
        const float left=facing.chest.angle;
        move({-1,0,0},hz/2,true);
        assert(facing.eyes.angle<.2f && std::abs(facing.chest.angle-left)<.002f);
        move({0,0,1},hz/2);
        const float rear=guard==Guard::Left ? facing.chest.angle : -facing.chest.angle;
        assert(rear>.5f && rear<1.2f);
        move({},hz);
        assert(facing.eyes.weight==0 && facing.chest.weight==0 && facing.hips.weight==0);
    }
}

static void testRunningGuard() {
    using namespace footwork_detail;
    // Same step in either half of the court. Reversing the feet must
    // reverse the shoulder lead even with an unchanged clip clock.
    for (float high : {0.f,1.f}) for (auto guard : {Guard::Up,Guard::Left,Guard::Right}) {
        for (float turn : {0.f,.68f}) {
            Base base{{.25f,0,3},turn};
            const V forward{0,0,-1};
            const auto feet=[&](V dir,float lead,float open) {
                const auto step=pattern(dir,high);
                const V offset{step.width+open,0,step.stagger+lead};
                return Pose{base.position,{planted(base.point(-offset),turn),planted(base.point(offset),turn)}};
            };
            const auto march=[&](stroke::RunningGuard& run,V dir,float lead,float open,int count) {
                const auto stance=feet(dir,lead,open);
                for (int i=0;i<count;++i)
                    run.advance(stance,base,rotate(dir*(4*tick),turn),high,guard,tick,true);
                return run.pose(high,1.f);
            };
            stroke::RunningGuard run;
            const auto left=march(run,forward,.30f,0,32);
            assert(run.weight>.98f && left.chest.y>3 && left.spine.y>0 && left.neck.y<0);
            const auto hold=run.pose(high,1.f);
            run.advance({},base,{},high,Guard::Neutral,0,false);
            assert(run.pose(high,1.f).upper==hold.upper);
            march(run,forward,-.30f,0,1);
            assert(run.arm>run.drive); // Forearm trails the change of support.
            const auto right=march(run,forward,-.30f,0,31);
            assert(right.chest.y< -3 && right.upper.x<left.upper.x && right.freeUpper.x>left.freeUpper.x);
            assert(run.pose(high,0).upper==V{} && run.pose(high,0).chest==V{});
            // A side shuffle has no front/back separation beyond the
            // stance stagger. Its open and closed steps still drive the arms.
            const auto wide=march(run,{1,0,0},0,.22f,32);
            const auto close=march(run,{1,0,0},0,-.20f,32);
            assert(wide.chest.y<0 && close.chest.y>0 && wide.freeUpper.z<close.freeUpper.z);
            for (int i=0;i<60;++i) run.advance({},base,{},high,guard,tick,true);
            assert(run.weight==0 && run.pose(high,1).hand==V{});
        }
    }
}

static void testStrokeFootwork() {
    using namespace footwork_detail;
    // Move swings the left shoe first. Stance transfer starts on the
    // opposite support, even when the clip is being played backwards.
    assert(support(Motion::Move,.25f).foot==1);
    assert(support(Motion::Move,.75f).foot==0);
    assert(support(Motion::SwitchStance,.75f).foot==1);
    assert(support(Motion::SwitchStance,.25f).foot==0);
    assert(support(Motion::SwitchStance,.25f).phase==.5f);
    const glm::vec3 pivot(.81f,0,2.91f);
    const auto facing=glm::angleAxis(.7f,glm::vec3(0,1,0));
    assert(clearance(pivot,facing*glm::angleAxis(-.51f,glm::vec3(1,0,0)))==0);
    assert(clearance(pivot,facing*glm::angleAxis(.51f,glm::vec3(1,0,0)))<-.12f);

    // A loaded toe must stay put until the shoe clears the court,
    // including the 30 and 60 Hz presentation samples between physics ticks.
    for (const int rate:{30,60,120}) {
        float last=0;
        for (int i=0;i<=rate;++i) {
            const float u=float(i)/rate, progress=stride(u);
            assert(progress>=last && progress>=0 && progress<=1);
            const float lift=clearanceArc(u)*.031f;
            if (lift<.001f) assert(progress==0 || progress==1);
            last=progress;
        }
        assert(last==1);
    }
    // The ballistic part and both ends of the knee bend meet with
    // matching vertical velocities. Repeating a frame cannot add height.
    for (float speed:{.85f,2.1f,3.6f}) {
        constexpr float duration=.123f, eps=.0001f;
        const auto up=[&](float t){return transfer(.80f,.986f,0,speed,t,duration);};
        const auto down=[&](float t){return transfer(.986f,.74f,-speed,0,t,duration);};
        assert(up(-eps)==up(0) && up(duration)==down(0) && down(duration)==down(duration+eps));
        assert(std::abs((up(duration)-up(duration-eps))/eps-speed)<.02f);
        assert(std::abs((down(eps)-down(0))/eps+speed)<.02f);
        assert(std::abs((down(duration)-down(duration-eps))/eps)<.02f);
    }

    // The last steps can go backwards on a clear or forwards on a smash.
    // The pose must plan from the same approach the game will execute.
    for (int feed:{2,7,8,9,0}) {
        Match m(manualFixture(),true);
        m.hud.assisted=true;
        const auto guard=feed==9?Guard::Left:feed==0?Guard::Right:Guard::Up;
        m.hud.guard=guard;
        feedBall(m,feed);
        for (int n=0;n<360 && !m.hud.beats[int(guard)].ready;++n) m.stepFrame({});
        const auto beat=m.hud.beats[int(guard)];
        assert(beat.ready);
        const auto start=m.players[0].pos;
        m.stepFrame({.swing=Swing{guard,feed==7 || feed==8}});
        const auto forecast=m.strikeBase();
        assert(guard==Guard::Up ? forecast.z>start.z : forecast.z<start.z);
        Match reverse=m;
        reverse.stepFrame({.direction={1,0}});
        assert(reverse.strikeBase()==reverse.players[0].pos);
        for (int n=0;n<30 && !m.contact;++n) m.stepFrame({});
        assert(m.contact && m.strikeBase()==m.contact->base);
        assert(glm::distance(m.contact->base,forecast)<.05f);
        assert(glm::distance(m.contact->cork,beat.point)<.001f);
        checkMouseReturn(m,guard);

        // Reverse during the approach and switch stance. The old plan
        // is cancelled, but the locked stroke still uses the live base.
        reverse.stepFrame({.direction={0,guard==Guard::Up?1.f:-1.f},.toggleStance=true});
        for (int n=0;n<30 && !reverse.contact;++n) reverse.stepFrame({});
        assert(reverse.hud.stanceBlend>0 && reverse.hud.stanceBlend<1);
        assert(reverse.contact && reverse.contact->motion==m.contact->motion);
        checkMouseReturn(reverse,guard);
    }
}

static void testReachZones() {
    const auto profiles=manualFixture();
    for (const auto& c:directCases) {
        const auto zone=reachZone(c.guard);
        assert(zone.contains(zone.center));
        assert(!zone.contains(zone.center+zone.radii*.8f)); // inside the box, outside the ellipsoid

        // Each test flight stays laterally outside the old racket tolerance,
        // even at the best possible time and without any assisted footwork.
        auto local=zone.center;
        const float sign=c.guard==Guard::Right?1.f:-1.f;
        local.x+=sign*.7f*zone.radii.x;
        assert(zone.contains(local) && std::abs(local.x-c.center.x)>contactRadius);
        Match m(profiles,true);
        m.hud.assisted=false;
        m.hud.showZones=true;
        m.hud.guard=c.guard;
        feedBall(m,8);
        m.players[0].pos.x+=sign*.4f;
        m.shuttle={m.players[0].pos+local,{0,0,8}};
        m.stepFrame({});
        assert(m.hud.inRange==c.guard && m.contacts==1);
        auto idle=m, far=m, early=m;
        const Controls click{.swing=Swing{c.guard,c.heavy}};
        m.stepFrame(click);
        for (int t=0;t<60 && m.contacts==1;++t) m.stepFrame({});
        assert(m.contacts==2 && m.lastHitter==0 && m.lastShot==c.shot);
        assert(m.shuttle.vel.x*sign>0 && m.hud.inRange==Guard::Neutral);
        checkMouseReturn(m,c.guard);
        runTicks(m,120);
        assert(m.contacts==2);

        // Simply selecting a guard never returns the shuttle. Nor can the
        // correct stroke reach an incoming flight outside its lateral bound.
        runTicks(idle,160);
        assert(idle.contacts==1);
        far.shuttle.pos.x+=sign*zone.radii.x;
        far.stepFrame(click);
        runTicks(far,160);
        assert(far.contacts==1);

        // Start outside the reach volume and enter it during the swing.
        // A later guard change must not redirect the stroke already underway.
        early.shuttle.pos.z=early.players[0].pos.z+zone.center.z-1.1f;
        early.shuttle.vel={0,1,6};
        assert(!zone.contains(early.shuttle.pos-early.players[0].pos));
        early.stepFrame(click);
        early.hud.guard=c.guard==Guard::Left?Guard::Right:Guard::Left;
        runTicks(early,60);
        assert(early.contacts==2 && early.lastShot==c.shot);
    }

    // A fast drive can clip the edge between simulation samples.
    const auto zone=reachZone(Guard::Right);
    const auto a=zone.center+zone.radii*glm::vec3(.99f,0,-.2f);
    const auto b=zone.center+zone.radii*glm::vec3(.99f,0,.2f);
    float enter=0, leave=1;
    assert(!zone.contains(a) && !zone.contains(b));
    assert(zone.intersect(a,b,enter,leave) && enter>0 && enter<leave && leave<1);
    assert(zone.contains(glm::mix(a,b,(enter+leave)*.5f)));

    Match fast(profiles,true);
    fast.hud.assisted=false;
    fast.hud.guard=Guard::Right;
    feedBall(fast,6);
    // Cross both sides within one step while the player is turning. The
    // normal belongs to the contact transform, not either endpoint.
    auto swept=fast;
    auto& receiver=swept.players[0];
    receiver.turn=.6f;
    const auto from=zone.center+zone.radii*glm::vec3(.62f,.24f,-1.2f);
    swept.shuttle={receiver.pos+rotate(from,receiver.turn),rotate({0,0,2.6f/tick},receiver.turn)};
    auto visible=swept;
    visible.hud.showZones=visible.hud.showTrajectory=true;
    swept.hud.showZones=swept.hud.showTrajectory=false;
    for (Match* m : {&swept,&visible}) {
        m->stepFrame({.swing=Swing{Guard::Right,false}});
        assert(m->contacts==2 && m->contact && m->contact->turn>m->players[0].turn && m->contact->turn<.6f);
        checkMouseReturn(*m,Guard::Right);
    }
    assert(swept.shuttle.pos==visible.shuttle.pos && swept.shuttle.vel==visible.shuttle.vel);

    fast.shuttle={fast.players[0].pos+a,(b-a)/tick};
    fast.stepFrame({.swing=Swing{Guard::Right,false}});
    assert(fast.contacts==2 && fast.lastShot==Shot::NetShot);
    checkMouseReturn(fast,Guard::Right);
    assert(zone.contains(fast.shuttle.pos-fast.players[0].pos));
    assert(glm::length(fast.racketCorrection())>contactRadius);
    runTicks(fast,20);
    assert(fast.racketCorrection()==glm::vec3{});

    // An offset, turning player can hit a cork outside a world-aligned zone.
    Match turned(profiles,true);
    turned.hud.assisted=false;
    turned.hud.guard=Guard::Right;
    feedBall(turned,6);
    auto& p=turned.players[0];
    p.turn=-.61f;
    p.pos.x=-1.2f;
    turned.shuttle={p.pos+rotate(zone.center+glm::vec3(.65f,0,0),p.turn),{0,0,3}};
    turned.stepFrame({});
    assert(!zone.contains(turned.shuttle.pos-p.pos) && turned.hud.inRange==Guard::Right);
    turned.stepFrame({.swing=Swing{Guard::Right,true}});
    for(int i=0;i<36 && turned.contacts==1;++i) turned.stepFrame({});
    assert(turned.contacts==2 && turned.lastShot==Shot::Lift);
    checkMouseReturn(turned,Guard::Right);
}

static void testTimingSliders() {
    const auto profiles=manualFixture();
    const auto noNotes=[](const HudView& h) {
        for (const auto& beat:h.beats) assert(!beat.active && !beat.ready);
    };
    for (const auto& c:directCases) {
        Match m(profiles,true);
        m.hud.assisted=true;
        m.hud.guard=c.guard;
        m.hud.showTrajectory=false;
        feedBall(m,c.guard==Guard::Left?3:c.guard==Guard::Right?4:c.heavy?8:7);
        const auto& note=m.hud.beats[int(c.guard)];
        bool approaching=false;
        for (int t=0;t<360 && !note.ready;++t) {
            if (note.active && note.progress>0 && note.progress<1) approaching=true;
            m.stepFrame({});
        }
        assert(approaching && note.active && note.ready && note.progress==1);
        const auto expected=note.point;
        m.hud.paused=true;
        runTicks(m,18);
        assert(note.ready && note.point==expected);
        m.hud.paused=false;
        m.stepFrame({.swing=Swing{c.guard,c.heavy}});
        m.hud.guard=Guard::Neutral;
        for (int t=0;t<40 && m.contacts==1;++t) m.stepFrame({});
        assert(m.contacts==2 && m.lastShot==c.shot && m.hud.peakHit);
        checkMouseReturn(m,c.guard);
        checkRecoveryClock(m,profiles[0]);
        assert(glm::distance(m.hud.trajectory.front(),expected)<.001f);
        assert(std::abs(m.hud.contactHeight-expected.y)<.001f);
        assert(m.contact && m.contact->swing==m.swingId && m.contact->step==m.simulationStep);
        const auto event=*m.contact;
        // At 30 Hz a rendered hit can be three ticks behind simulation.
        // Hold that exact pose once and repay the gap over several frames.
        auto display=m;
        runTicks(display,3);
        const float held=display.players[0].elapsed-event.elapsed;
        float shown=display.strokePoseTime(held);
        assert(std::abs(shown-event.elapsed)<.00001f);
        for (int t=0;t<6;++t) {
            runTicks(display,4);
            const float next=display.strokePoseTime(held);
            assert(next>shown && next-shown<4.3f*tick);
            shown=next;
        }
        assert(std::abs(shown-display.players[0].elapsed)<.00001f);
        assert(event.fraction>=0 && event.fraction<=1 && event.motion==c.low);
        assert(event.cork==m.shuttle.pos && event.outgoing==m.shuttle.vel && event.incoming.z>0);
        assert(m.strikeTarget() && glm::distance(event.base+rotate(*m.strikeTarget(),event.turn),expected)<.001f);
        noNotes(m.hud);
        runTicks(m,4);
        assert(m.contact && m.contact->cork==event.cork && m.shuttle.pos!=event.cork);
        m.stepFrame({.swing=Swing{c.guard,c.heavy}});
        assert(m.contact && m.swingId==event.swing && m.hud.recoveryLeft>0);
        for (int i=0;i<60 && m.hud.recoveryLeft>0;++i) m.stepFrame({});
        m.stepFrame({.swing=Swing{c.guard,c.heavy}});
        assert(!m.contact && m.swingId!=event.swing && !m.hud.contactMeasured);
        m.stepFrame({.feed=3});
        assert(!m.contact && !m.strikeTarget());
    }

    // From the back court the same long serve passes through Up, then
    // Right. With fixed feet, the first entry on descent is the highest
    // possible contact. Check it independently of the slider's prediction.
    Match idle(profiles,true);
    idle.hud.assisted=false;
    idle.hud.guard=Guard::Right;
    feedBall(idle,2);
    const glm::vec3 base(.4f,0,6.4f);
    idle.players[0].pos=base;
    bool overlap=false;
    for (Guard g:{Guard::Up,Guard::Right}) {
        const auto& h=idle.hud;
        const auto& note=h.beats[int(g)];
        for (int t=0;t<300 && !note.ready;++t) {
            idle.stepFrame({});
            assert(!h.beats[int(Guard::Left)].active);
            overlap |= h.beats[int(Guard::Up)].active && h.beats[int(Guard::Right)].active;
        }
        assert(note.ready && h.phase==Phase::Rally);
        const auto zone=reachZone(g);
        float enter=0, leave=1;
        int i=h.pathNext;
        for (;i<int(h.trajectory.size());++i) {
            enter=0; leave=1;
            if (zone.intersect(h.trajectory[i-1]-base,h.trajectory[i]-base,enter,leave)) break;
        }
        assert(i<int(h.trajectory.size()));
        const auto peak=glm::mix(h.trajectory[i-1],h.trajectory[i],enter);
        assert(glm::distance(note.point,peak)<.01f);
        auto wrong=idle;
        wrong.stepFrame({.swing=Swing{Guard::Left,true}});
        runTicks(wrong,60);
        assert(wrong.contacts==1 && !wrong.hud.peakHit);
        auto hit=idle;
        hit.hud.guard=g;
        hit.stepFrame({.swing=Swing{g,true}});
        for (int t=0;t<40 && hit.contacts==1;++t) hit.stepFrame({});
        assert(hit.hud.peakHit && hit.contacts==2 && !hit.hud.trajectory.empty());
        assert(glm::distance(hit.hud.trajectory.front(),peak)<.01f);
    }
    auto reset=idle;
    reset.stepFrame({.resetFeed=true});
    noNotes(reset.hud);
    // A missed cue leaves the ordinary reach window intact.
    auto late=idle;
    for (int t=0;t<40 && late.hud.inRange!=Guard::Right;++t) late.stepFrame({});
    assert(late.hud.inRange==Guard::Right && !late.hud.beats[int(Guard::Right)].active);
    late.stepFrame({.swing=Swing{Guard::Right,false}});
    runTicks(late,36);
    assert(late.contacts==2 && !late.hud.peakHit && late.lastShot==Shot::NetShot);
    runTicks(idle,120);
    assert(overlap && idle.contacts==1 && !idle.hud.peakHit);
    noNotes(idle.hud);
}

static void testTrajectoryReach() {
    HudView h;
    h.phase=Phase::Rally;
    h.receiver=0;
    h.player={-.81f,0,3.2f};
    h.playerTurn=.57f;
    h.guard=Guard::Left;
    const auto world=[&](glm::vec3 p){return h.player+rotate(p,h.playerTurn);};
    // Neither endpoint is inside. One long segment must still change
    // colour twice, including in reverse traversal and with F6 hidden.
    const auto check=[&](glm::vec3 a,glm::vec3 b,glm::vec3 enter,glm::vec3 exit,int crossings=2) {
        const glm::vec3 ends[]={world(enter),world(exit),world(b)};
        int n=0,hits=0;
        hud_detail::TrajectoryReach(h).split(world(a),world(b),[&](glm::vec3 point,bool inside){
            assert(n<3 && inside==(n==1) && glm::distance(point,ends[n])<.0001f);
            ++n;
        },[&](const ReachZone& zone,glm::vec3 hit,Guard direction,float fraction) {
            assert(direction!=Guard::Neutral && fraction>=0 && fraction<1);
            assert(glm::distance(glm::mix(a,b,fraction),hit)<.0001f);
            assert(std::abs(glm::length((hit-zone.center)/zone.radii)-1)<.0001f);
            assert(glm::length(glm::cross(hit-a,b-a))<.0001f);
            ++hits;
        });
        assert(n==3 && hits==crossings);
    };
    // Overlapping zones have four surface crossings but one blue span.
    check({-2,1,-.72f},{2,1,-.72f},{-1.44f,1,-.72f},{1.44f,1,-.72f},4);
    check({.1f,2,1},{.1f,2,-2},{.1f,2,.30f},{.1f,2,-1.50f});
    h.showZones=true;
    check({.1f,2,1},{.1f,2,-2},{.1f,2,.30f},{.1f,2,-1.50f});
    h.focused=true;
    h.focusGuard=Guard::Up;
    h.focusOffset={0,focusReach,0};
    h.jump.frame=(FocusJump::takeoff+FocusJump::landing)*.5f;
    const auto zone=reachZone(Guard::Up,h.zoneOffset());
    const glm::vec3 shift{0,0,zone.radii.z};
    check(zone.center-2.f*shift,zone.center+2.f*shift,zone.center-shift,zone.center+shift);
    // The outer slow-motion shell and the other two guards are inactive.
    const auto left=world(reachZone(Guard::Left).center);
    assert(focusSlowZone(Guard::Up,h.zoneOffset()).contains(reachZone(Guard::Left).center));
    int pieces=0;
    hud_detail::TrajectoryReach(h).split(left,left,[&](glm::vec3,bool inside){
        assert(!inside);
        ++pieces;
    },[](const ReachZone&,glm::vec3,Guard,float){assert(false);});
    assert(pieces==1);
    // No surface patch at consecutive interior samples or a stopped shuttle.
    const auto centre=world(zone.center);
    const auto inside=[](glm::vec3,bool blue){assert(blue);};
    const auto noPatch=[](const ReachZone&,glm::vec3,Guard,float){assert(false);};
    hud_detail::TrajectoryReach(h).split(centre,centre,inside,noPatch);
    hud_detail::TrajectoryReach(h).split(centre,world(zone.center+.5f*shift),inside,noPatch);

    // The return leaves the very same volume. Show one unmodified line
    // without a patch, including the solid history and the first dash.
    h.receiver=1;
    for (bool zones:{false,true}) {
        h.showZones=zones;
        const auto outside=world(zone.center+2.f*shift);
        int plain=0;
        for (auto start:{centre,outside}) {
            const auto end=start==centre?outside:centre;
            hud_detail::TrajectoryReach(h).split(start,end,[&](glm::vec3 p,bool blue){
                assert(!blue && p==end);
                ++plain;
            },noPatch);
        }
        assert(plain==2);
    }
    h.receiver=0;
    check(zone.center-2.f*shift,zone.center+2.f*shift,zone.center-shift,zone.center+shift);
}

static void testReachMarkers() {
    HudView h;
    h.phase=Phase::Rally;
    h.receiver=0;
    h.trajectory={{2,1,-.72f},{-2,1,-.72f}};
    hud_detail::ReachMarkers markers;
    const auto frame=[&](float dt) {
        markers.advance(h,dt);
        markers.patches.clear();
        if (h.showTrajectory) {
            // Like F8, walk backwards. Left is emitted first but the
            // incoming shuttle crosses right first within this one tick.
            hud_detail::TrajectoryReach(h).split(h.trajectory.back(),h.trajectory.front(),
                [](glm::vec3,bool){},[&](const ReachZone& zone,glm::vec3 p,Guard dir,float t) {
                    markers.patches.push_back({zone,p,dir,1.f-t,1.f});
                });
        }
        markers.resolve();
        return markers.style(Guard::Right);
    };
    const auto start=frame(tick);
    assert(markers.patches.size()==4 && start.opacity==0 && start.stroke(0).whiteTip==0);
    // The centre cross grows continuously before the outer wires start.
    const auto early=frame(.105f);
    assert(early.stroke(0).whiteTip==1 && early.stroke(0).blueTip==0);
    assert(early.stroke(2).whiteTip>0 && early.stroke(2).whiteTip<1);
    assert(early.stroke(3).whiteTip==0 && early.fill(0,0)==0);
    const auto paused=frame(0);
    assert(paused.stroke(2).whiteTip==early.stroke(2).whiteTip);
    const auto branch=frame(.073f);
    assert(branch.stroke(3).whiteTip==1 && branch.stroke(3).blueTip==0);
    assert(branch.stroke(1).blueTip>0 && branch.stroke(1).blueTip<1);
    assert(branch.fill(0,0)==0);
    const auto mid=frame(.116f);
    assert(mid.stroke(3).blueTip==1 && mid.fill(0,0)>0 && mid.fill(1,1)==0);
    const auto film=frame(.050f);
    assert(film.fill(3,0)>film.fill(2,1) && film.fill(2,1)>0);
    assert(film.fill(-2,1)==film.fill(1,-2));
    const auto primary=frame(.50f), secondary=markers.style(Guard::Left);
    assert(primary.span==.72f && primary.opacity==1 && primary.pale==0);
    assert(primary.stroke(10).settled==1 && primary.fill(5,6)==1);
    assert(secondary.span<primary.span && secondary.opacity<primary.opacity);
    assert(secondary.pale>primary.pale && secondary.pale<.1f);
    assert(primary.whiteFront==secondary.whiteFront && primary.filmFront==secondary.filmFront);

    // A single eased path through all the branches. The first part
    // accelerates gently, then the last quarter glides to a stop.
    using Markers=hud_detail::ReachMarkers;
    const auto sweep=Markers::sweep;
    assert(sweep(0)==0 && sweep(1)==1 && sweep(.25f)>0);
    assert(sweep(.5f)-sweep(.25f)>sweep(.25f));
    assert(sweep(.75f)-sweep(.5f)>1.f-sweep(.75f));
    assert(1.f-sweep(.99f)<.001f);
    for (int fps:{30,60,120}) {
        markers={};
        auto previous=frame(0);
        for (int i=1;i<=fps;++i) {
            const auto current=frame(1.f/fps);
            assert(current.whiteFront>=previous.whiteFront && current.blueFront>=previous.blueFront);
            assert(current.whiteFront>=current.blueFront && current.filmFront>=previous.filmFront);
            if (i==fps/2) assert(std::abs(current.blueFront-11.f*sweep(.38f/.48f))<.0001f);
            for (int j=0;j<Markers::half;++j) {
                assert(current.fill(j,0)>=previous.fill(j,0));
                if (current.blueFront<j) assert(current.fill(j,0)==0);
            }
            previous=current;
        }
        assert(previous.stroke(10).settled==1 && previous.fill(5,6)==1);
    }

    // Reprojecting a moving player, changing path length, and locking a
    // single guard do not restart the reveal on an existing volume.
    h.player.x=.1f;
    h.trajectory.insert(h.trajectory.begin()+1,glm::vec3(0,1,-.72f));
    h.focused=true;
    h.focusGuard=Guard::Left;
    frame(.10f);
    assert(markers.patches.size()==2 && markers.style(Guard::Left).opacity==1);
    h.focused=false;
    assert(frame(tick).opacity==0 && markers.style(Guard::Left).opacity>0);
    assert(frame(.45f).stroke(0).settled==1);
    h.showTrajectory=false;
    frame(tick);
    h.showTrajectory=true;
    assert(frame(tick).opacity==0);
    frame(.17f);
    h.receiver=1;
    frame(tick);
    assert(markers.patches.empty());
    h.receiver=0;
    assert(frame(tick).stroke(0).whiteTip==0);
}

static void testTrajectoryPreview() {
    Match shown(manualFixture(),true);
    shown.hud.assisted=false;
    shown.hud.showTrajectory=true;
    auto hidden=shown;
    hidden.hud.showTrajectory=false;
    feedBall(shown,8);
    feedBall(hidden,8);
    const auto& h=shown.hud;
    const auto end=landing(shown.shuttle);
    assert(h.trajectory.size()>2 && !h.pathNet && h.trajectory.front()==shown.shuttle.pos);
    assert(glm::distance(h.trajectory.back(),end)<.001f);
    const auto next=h.pathNext;
    shown.hud.paused=true;
    runTicks(shown,12);
    assert(h.pathNext==next);
    shown.hud.paused=false;
    for (int t=0;t<600 && h.phase==Phase::Rally;++t) {
        assert(h.pathNext>0 && h.pathNext<int(h.trajectory.size()));
        const auto predicted=h.trajectory[h.pathNext];
        shown.stepFrame({});
        hidden.stepFrame({});
        assert(glm::distance(predicted,shown.shuttle.pos)<.001f);
        assert(shown.shuttle.pos==hidden.shuttle.pos && shown.shuttle.vel==hidden.shuttle.vel);
    }
    assert(h.phase==Phase::Practice && h.trajectory.empty() && h.pathNext==0);
    assert(h.verdict==hidden.hud.verdict && glm::distance(shown.shuttle.pos,end)<.001f);

    // GM does not plan an AI counter, but the player's new path is still
    // required. Its endpoint must replace the old feed prediction.
    feedBall(shown,3);
    shown.hud.guard=Guard::Left;
    shown.shuttle={shown.players[0].pos+reachZone(Guard::Left).center,{0,0,2}};
    shown.stepFrame({.swing=Swing{Guard::Left,false}});
    for (int t=0;t<60 && shown.lastHitter==1;++t) shown.stepFrame({});
    assert(shown.lastHitter==0 && !h.trajectory.empty());
    // Back-half contact must still fly forward. Trace the actual return
    // against F8 all the way to the first impact.
    checkMouseReturn(shown,Guard::Left);
    assert(shown.contact->cork.z>shown.contact->base.z+reachZone(Guard::Left).center.z);
    assert(!h.pathNet && h.trajectory.back().z<0);
    const auto path=h.trajectory;
    for (int i=1;i<int(path.size());++i) {
        assert(h.pathNext==i);
        shown.stepFrame({});
        assert(glm::distance(shown.shuttle.pos,path[i])<.001f);
    }
    assert(h.phase==Phase::Practice && h.verdict==Verdict::In);
    shown.stepFrame({.resetFeed=true});
    assert(h.phase==Phase::Practice && h.trajectory.empty() && h.pathNext==0);

    // A dying mouse save just under the tape can still hit the net.
    feedBall(shown,0);
    shown.hud.guard=Guard::Right;
    shown.players[0].pos={0,0,.722f};
    shown.shuttle={{.7f,.2f,.002f},{0,-.4f,.01f}};
    shown.stepFrame({.swing=Swing{Guard::Right,false}});
    for (int n=0;n<32 && !shown.contact;++n) shown.stepFrame({});
    checkMouseReturn(shown,Guard::Right);
    assert(h.pathNet && h.trajectory.back().z==0);
    runTicks(shown,600);
    assert(h.verdict==Verdict::Net && shown.shuttle.pos.z==0);

    // Start a synthetic service just below the tape. Both preview and
    // simulation must stop at the net rather than drawing through to a floor.
    auto profiles=manualFixture();
    feedBall(shown,1);
    const auto& server=shown.players[1];
    const glm::vec3 start{0,.7f,-.02f};
    profiles[1][int(Motion::Serve)].center=offset(1,start-server.pos,-server.turn);
    Match net(profiles,true);
    net.hud.showTrajectory=true;
    feedBall(net,1);
    assert(net.hud.pathNet && !net.hud.showLanding && !net.hud.trajectory.empty());
    const auto blocked=net.hud.trajectory.back();
    assert(blocked.z==0 && glm::distance(blocked,landing(net.shuttle))<.001f);
    runTicks(net,600);
    assert(net.hud.verdict==Verdict::Net && glm::distance(net.shuttle.pos,blocked)<.001f);
    assert(!net.hud.pathNet && net.hud.trajectory.empty());
    hidden.hud.showZones=true;
    hidden.restart();
    assert(!hidden.hud.showTrajectory && hidden.hud.showZones && hidden.hud.trajectory.empty());
}

static void testFocus() {
    const auto profiles=manualFixture();
    Match m(profiles,true);
    feedBall(m,2);
    runTicks(m,30);
    auto reference=m;
    const auto originalLanding=m.hud.trajectory.back();
    const int next=m.hud.pathNext;
    const auto ball=m.shuttle.pos;
    m.stepFrame({.toggleStance=true,.toggleFocus=true});
    reference.stepFrame({.toggleStance=true});
    assert(m.hud.focused && m.hud.readyGuard()==Guard::Up && m.hud.focusSpeed==.5f);
    assert(m.hud.stanceBlend==reference.hud.stanceBlend);
    assert(m.hud.trajectory[next-1]==ball && m.hud.trajectory[next]==m.shuttle.pos);
    // A distant feed stays at full speed, even when Q is already locked
    // or the GM target changes before entry.
    assert(m.hud.flightScale==1 && m.shuttle.pos==reference.shuttle.pos);
    m.stepFrame({});
    reference.stepFrame({});
    assert(glm::distance(m.shuttle.pos,reference.shuttle.pos)<.0001f);
    assert(glm::distance(m.hud.trajectory.back(),originalLanding)<.001f);
    for (int delta:{-1,-10,3,10,-5}) {
        const auto speed=std::clamp(m.hud.focusSpeed+delta*.1f,.1f,1.f);
        auto expected=m.shuttle;
        step(expected,tick);
        m.stepFrame({.focusSpeedSteps=delta});
        assert(m.hud.flightScale==1);
        assert(std::abs(m.hud.focusSpeed-speed)<.00001f);
        assert(glm::distance(m.shuttle.pos,expected.pos)<.00001f);
        assert(m.hud.trajectory[m.hud.pathNext-1]==m.shuttle.pos);
    }
    runTicks(m,30);
    assert(m.hud.focusOffset==glm::vec3(0,focusReach,0));
    m.hud.guard=Guard::Left;
    runTicks(m,30);
    assert(m.hud.readyGuard()==Guard::Up && m.hud.focusOffset==glm::vec3(0,focusReach,0));
    m.stepFrame({.toggleFocus=true});
    assert(!m.hud.focused && m.hud.focusGuard==Guard::Neutral && m.hud.focusOffset.y>0);
    m.hud.guard=Guard::Left;
    m.stepFrame({.toggleFocus=true});
    runTicks(m,25);
    assert(m.hud.focusGuard==Guard::Left && m.hud.focusOffset==glm::vec3(-focusReach,0,0));
    m.stepFrame({.toggleFocus=true});
    runTicks(m,25);
    assert(m.hud.focusOffset==glm::vec3(0));
    m.stepFrame({.toggleFocus=true});
    for (int t=0;t<700 && m.hud.phase==Phase::Rally;++t) {
        assert(m.hud.focused && m.hud.focusGuard==Guard::Left);
        m.stepFrame({});
    }
    assert(!m.hud.focused && m.hud.phase==Phase::Practice);
    assert(m.hud.focusGuard==Guard::Neutral && m.hud.flightScale==1);
    m.hud.guard=Guard::Right;
    feedBall(m,3);
    assert(!m.hud.focused && m.hud.readyGuard()==Guard::Right);
    m.stepFrame({});
    assert(m.hud.readyGuard()==Guard::Right && m.hud.focusGuard==Guard::Neutral);

    // The extra strip on the selected side must be hittable with exactly
    // the old radius and surface-normal return mapping.
    for (Guard g:{Guard::Left,Guard::Right,Guard::Up}) {
        Match aimed(profiles,true);
        aimed.hud.guard=g;
        aimed.hud.assisted=false;
        feedBall(aimed,2);
        aimed.stepFrame({.toggleFocus=true});
        runTicks(aimed,30);
        const auto original=reachZone(g);
        const auto zone=reachZone(g,aimed.hud.focusOffset);
        assert(zone.radii==original.radii);
        assert(zone.center==original.center+focusAxis(g)*focusReach);
        const auto local=zone.center+.9f*zone.radii*focusAxis(g);
        assert(zone.contains(local) && !original.contains(local));
        aimed.shuttle={aimed.players[0].pos+local,{0,0,.1f}};
        aimed.stepFrame({});
        assert(aimed.hud.inRange==g);
        const auto opposite=g==Guard::Left ? Guard::Right : Guard::Left;
        aimed.hud.guard=opposite;
        aimed.stepFrame({.swing=Swing{opposite,false}});
        assert(aimed.hud.swingGuard==g && aimed.hud.swingSpin);
        for (int i=0;i<40 && aimed.contacts==1;++i) aimed.stepFrame({});
        assert(aimed.contacts==2 && !aimed.hud.focused);
        assert(aimed.lastShot==Shot::SpinNet && aimed.hud.focusGuard==Guard::Neutral);
        checkMouseReturn(aimed,g);
        auto outgoing=aimed.shuttle;
        step(outgoing,tick);
        aimed.stepFrame({});
        assert(aimed.shuttle.pos==outgoing.pos);
        assert(aimed.spin.elapsed==tick);
        aimed.stepFrame({.swing=Swing{g,false}});
        assert(aimed.contact && aimed.swingId==1 && aimed.spin.elapsed==2*tick);
    }
    for (int feed:{2,3,4,9,0}) {
        Match rally(profiles,true);
        rally.hud.assisted=true;
        const auto guard=feed==2?Guard::Up:feed==3 || feed==9?Guard::Left:Guard::Right;
        rally.hud.guard=guard;
        feedBall(rally,feed);
        // Reach the receiving position before Q stops the approach.
        runTicks(rally,feed==2?135:feed==3 || feed==4?75:16);
        rally.stepFrame({.toggleFocus=true});
        const auto& beat=rally.hud.beats[int(guard)];
        for (int t=0;t<650 && !beat.ready;++t) rally.stepFrame({});
        assert(beat.ready);
        const auto point=beat.point;
        rally.stepFrame({.swing=Swing{guard,false}});
        for (int t=0;t<50 && rally.contacts==1;++t) rally.stepFrame({});
        assert(rally.contacts==2 && rally.hud.peakHit && !rally.hud.focused);
        assert(rally.lastShot==Shot::SpinNet);
        assert(glm::distance(point,rally.shuttle.pos)<.001f);
        checkMouseReturn(rally,guard);
        auto f=rally.shuttle;
        const auto floor=landing(f);
        assert(floor.z<-.29f && floor.z>-1.30f);
        for (int i=0;f.pos.z>0 && i<300;++i) {
            const auto prev=f.pos;
            const auto event=step(f,tick);
            assert(event==Impact::None);
            if (f.pos.z<=0) {
                const auto p=glm::mix(prev,f.pos,prev.z/(prev.z-f.pos.z));
                const float gap=p.y-flight_detail::radius-flight_detail::tape(p.x);
                assert(gap>.03f && gap<.05f);
            }
        }
        assert(f.pos.z<=0);
        if (feed==3 || feed==4) {
            const auto normal=launch(rally.shuttle.pos,mouseReturnTarget(rally.shuttle.pos,{0,0,-1},Shot::NetShot),Shot::NetShot);
            assert(floor.z>landing(normal).z+.40f);
        }
    }
    // Preserve an accepted click across the Q edge and GM speed changes
    // during the same wind-up, including a shared input frame.
    for (int feed:{9,0}) for (int delay:{0,3}) {
        Match fast(profiles,true);
        fast.hud.assisted=true;
        const auto guard=feed==9?Guard::Left:Guard::Right;
        fast.hud.guard=guard;
        feedBall(fast,feed);
        const auto& beat=fast.hud.beats[int(guard)];
        for (int t=0;t<120 && !beat.ready;++t) fast.stepFrame({});
        assert(beat.ready);
        fast.stepFrame({.swing=Swing{guard,false},.toggleFocus=delay==0});
        if (delay) {
            runTicks(fast,delay-1);
            fast.stepFrame({.toggleFocus=true});
        }
        runTicks(fast,5);
        fast.stepFrame({.focusSpeedSteps=-1});
        runTicks(fast,7);
        fast.stepFrame({.focusSpeedSteps=1});
        for (int t=0;t<100 && fast.contacts==1;++t) fast.stepFrame({});
        assert(fast.contacts==2 && fast.hud.peakHit && fast.swingId==1);
        assert(fast.lastShot==(delay?Shot::NetShot:Shot::SpinNet));
        checkMouseReturn(fast,guard);
    }
    Match game(profiles);
    game.stepFrame({.toggleFocus=true,.focusSpeedSteps=3});
    assert(game.hud.focused && game.hud.focusSpeed==.5f);
    game.restart();
    assert(!game.hud.focused && game.hud.focusOffset==glm::vec3(0));
}

static void testFocusSlowZone() {
    for (int feed:{2,7,8,9,0}) for (int tune:{0,-2,3}) {
        Match m(manualFixture(),true);
        m.hud.assisted=true;
        const auto guard=feed==9?Guard::Left:feed==0?Guard::Right:Guard::Up;
        m.hud.guard=guard;
        m.stepFrame({.toggleStance=true});
        runTicks(m,50);
        feedBall(m,feed);
        runTicks(m,feed==2?120:guard==Guard::Up?108:12);
        const auto original=m.hud.trajectory.back();
        int outside=0, inside=0;
        float last=1;
        for (int i=0;i<180 && inside<24;++i) {
            const auto before=m.shuttle;
            m.stepFrame({.toggleFocus=i==0,.focusSpeedSteps=i==0?tune:0});
            const auto& h=m.hud;
            const auto inner=reachZone(guard,h.zoneOffset());
            const auto outer=focusSlowZone(guard,h.zoneOffset());
            assert(outer.center==inner.center && glm::all(glm::greaterThan(outer.radii,inner.radii)));
            const auto local=rotate(before.pos-h.player,-h.playerTurn);
            if (!outer.contains(local)) {
                ++outside;
                assert(!inside && h.flightScale==1);
            } else {
                ++inside;
                assert(h.flightScale<=last && h.flightScale>=h.focusSpeed);
                if (inside<18) assert(h.flightScale<last && h.flightScale>h.focusSpeed);
                else assert(h.flightScale==h.focusSpeed);
            }
            last=h.flightScale;
            auto expected=before;
            step(expected,tick*h.flightScale);
            assert(m.shuttle.pos==expected.pos && m.shuttle.vel==expected.vel);
            assert(m.shuttle.pos==h.trajectory[h.pathNext-1]);
        }
        assert(outside>5 && inside==24);
        assert(glm::distance(original,m.hud.trajectory.back())<.001f);
        m.stepFrame({.toggleFocus=true});
        assert(m.hud.flightScale==1 && !m.hud.focused);
    }
    // Locking after the ball has entered still starts at normal speed.
    Match near(manualFixture(),true);
    near.hud.assisted=true;
    near.hud.guard=Guard::Right;
    feedBall(near,4);
    runTicks(near,75);
    near.stepFrame({.toggleFocus=true});
    assert(near.hud.flightScale>.99f && near.hud.flightScale<1);
    runTicks(near,18);
    assert(near.hud.flightScale==.5f);
    near.stepFrame({.focusSpeedSteps=-2});
    assert(std::abs(near.hud.flightScale-.3f)<.00001f);
    assert(near.shuttle.pos==near.hud.trajectory[near.hud.pathNext-1]);
}

static void testFocusJump() {
    for (bool high:{false,true}) for (bool focus:{false,true})
    for (auto g:{Guard::Left,Guard::Right,Guard::Up}) {
        Match m(manualFixture(),true);
        m.hud.guard=g;
        m.stepFrame({.toggleStance=high});
        runTicks(m,50);
        feedBall(m,2);
        m.stepFrame({.toggleFocus=focus,.space=true});
        const bool jump=high && focus && g==Guard::Up;
        assert(m.hud.jump.active()==jump && m.hud.queued!=jump);
        if (!jump) assert(!m.hud.swinging);
    }
    Match ready(manualFixture(),true);
    auto& h=ready.hud;
    h.guard=Guard::Up;
    ready.stepFrame({.toggleStance=true,.toggleFocus=true});
    runTicks(ready,50);
    const auto start=h.player;
    const auto standing=reachZone(Guard::Up,h.zoneOffset());
    for (int i=1;i<=FocusJump::duration;++i) {
        ready.stepFrame({.space=i==1 || i==35 || i==113});
        const auto zone=reachZone(Guard::Up,h.zoneOffset());
        assert(h.jump.frame==i && zone.radii==standing.radii && h.player==start);
        assert(h.jump.active()==(i<FocusJump::duration) && !h.queued && !h.swinging);
        if (i<=FocusJump::takeoff || i>=FocusJump::landing) assert(zone.center==standing.center);
        if (i==66) {
            assert(std::abs(zone.center.y-standing.center.y-.32f)<.00001f);
            h.paused=true;
            runTicks(ready,8);
            assert(h.jump.frame==i);
            h.paused=false;
        }
    }
    ready.stepFrame({.space=true});
    runTicks(ready,40);
    ready.stepFrame({.toggleFocus=true});
    runTicks(ready,35,{.direction={1,0}});
    assert(h.jump.active() && !h.focused && h.player==start);
    runTicks(ready,75,{.direction={1,0}});
    assert(!h.jump.active() && h.player.x>start.x);

    for (int feed:{2,7,8}) {
        Match m(manualFixture(),true);
        m.hud.assisted=true;
        m.hud.guard=Guard::Up;
        m.stepFrame({.toggleStance=true});
        runTicks(m,50);
        feedBall(m,feed);
        runTicks(m,feed==2?120:108);
        const auto feet=m.players[0].pos;
        m.stepFrame({.toggleFocus=true,.space=true});
        const auto& beat=m.hud.beats[int(Guard::Up)];
        for (int i=0;i<120 && !beat.ready;++i) {
            assert(m.hud.trajectory[m.hud.pathNext-1]==m.shuttle.pos);
            m.stepFrame({});
        }
        assert(beat.ready && m.hud.jump.active());
        const auto point=beat.point;
        assert(!standing.contains(point-feet));
        const auto button=feed==2?Swing::Button::Precision:Swing::Button::Both;
        m.stepFrame({.swing=Swing{Guard::Up,button}});
        const auto forecast=m.strikeJump();
        for (int i=0;i<40 && !m.contact;++i) m.stepFrame({});
        assert(m.contact && m.hud.peakHit && !m.hud.focused && m.hud.jump.active());
        assert(glm::distance(m.contact->cork,point)<.001f && m.players[0].pos==feet);
        assert(std::abs(m.contact->jump.frame-forecast.frame)<=1);
        assert(m.contact->flightScale==.5f && m.hud.flightScale==1);
        assert(reachZone(Guard::Up,m.contact->jump.offset(m.contact->focusOffset)).contains(point-feet));
        if (feed==2) assert(m.lastShot==Shot::Precision && m.shuttle.vel==precisionVelocity({}));
        else {
            assert(m.lastShot==Shot::Smash);
            checkMouseReturn(m,Guard::Up);
        }
        runTicks(m,80);
        assert(!m.hud.jump.active() && m.hud.jump.height()==0);
    }
}

static void testFocusButtons() {
    using Button=Swing::Button;
    const auto profiles=manualFixture();
    for (auto g:{Guard::Left,Guard::Right,Guard::Up}) for (bool high:{false,true}) {
        Match ready(profiles,true);
        ready.hud.assisted=true;
        ready.hud.guard=g;
        ready.stepFrame({.toggleStance=high});
        runTicks(ready,55);
        feedBall(ready,g==Guard::Up?2:g==Guard::Left?3:4);
        runTicks(ready,g==Guard::Up?135:high?82:75);
        ready.stepFrame({.toggleFocus=true});
        for (int i=0;i<720 && !ready.hud.beats[int(g)].ready;++i) ready.stepFrame({});
        assert(ready.hud.beats[int(g)].ready);
        for (auto button:{Button::Light,Button::Heavy,Button::Both,Button::Join}) {
            auto m=ready;
            const auto opposite=g==Guard::Left?Guard::Right:Guard::Left;
            const bool join=button==Button::Join;
            m.stepFrame({.swing=Swing{opposite,join?Button::Light:button}});
            if (join) m.stepFrame({.swing=Swing{opposite,Button::Join}});
            assert(m.hud.swingGuard==g && m.swingId==1);
            assert(m.hud.swingSpin==(!high && button==Button::Light));
            for (int i=0;i<45 && m.contacts==1;++i) m.stepFrame({});
            assert(m.contacts==2 && m.hud.peakHit && m.hud.focusGuard==Guard::Neutral);
            const Shot expected=button==Button::Light ? (!high?Shot::SpinNet:g==Guard::Up?Shot::Drive:Shot::NetShot)
                                : button==Button::Heavy ? (g==Guard::Up?Shot::Clear:Shot::Lift)
                                : high?Shot::Smash:Shot::NetKill;
            assert(m.lastShot==expected);
            checkMouseReturn(m,g);
            checkRecoveryClock(m,profiles[0]);
            m.hud.guard=opposite;
            const auto feet=m.players[0].pos;
            m.stepFrame({.direction={1,0}});
            assert(m.players[0].pos.x>feet.x && m.hud.recoveryLeft>0);
            assert(m.hud.readyGuard()==opposite && !m.hud.focused && m.hud.flightScale==1);
            m.stepFrame({.toggleFocus=true});
            assert(m.hud.focused && m.hud.focusGuard==opposite);
            m.stepFrame({.toggleFocus=true});
            m.stepFrame({});
            assert(m.hud.readyGuard()==opposite && m.hud.focusGuard==Guard::Neutral);
        }
    }
}

static void testFocusVolume() {
    for (int feed:{3,4,2}) {
        Match m(manualFixture(),true);
        m.hud.assisted=true;
        const auto guard=feed==2?Guard::Up:feed==3?Guard::Left:Guard::Right;
        m.hud.guard=guard;
        feedBall(m,feed);
        runTicks(m,feed==2?135:75);
        m.stepFrame({.toggleFocus=true});
        m.stepFrame({.aimDelta={-30,10}});
        const auto& h=m.hud;
        assert(h.focused && !h.precisionAiming && h.inRange==Guard::Neutral);
        for (int i=0;i<300 && h.inRange!=guard;++i) {
            m.stepFrame({});
            assert(!h.precisionAiming);
        }
        assert(h.inRange==guard);
        m.stepFrame({.powerSteps=2});
        assert(!h.precisionAiming && h.focusAim.power>.4f);
        auto exhausted=m;
        exhausted.players[0].energy=0;
        exhausted.stepFrame({.aimDelta={20,-30}});
        assert(!exhausted.hud.precisionAiming && exhausted.hud.tiredLife==0);
        m.stepFrame({.aimDelta={80,-40}});
        assert(h.precisionAiming);
        m.stepFrame({});
        assert(h.precisionAiming);
        auto cancel=m;
        cancel.stepFrame({.toggleFocus=true});
        assert(!cancel.hud.precisionAiming);
        auto shot=m;
        const auto launch=precisionVelocity(h.focusAim);
        shot.stepFrame({.swing=Swing{guard,Swing::Button::Precision}});
        for (int i=0;i<60 && !shot.contact;++i) shot.stepFrame({});
        assert(shot.contact && shot.contact->outgoing==launch && !shot.hud.precisionAiming);
        for (int i=0;i<180 && h.inRange==guard;++i) m.stepFrame({});
        assert(h.inRange==Guard::Neutral && !h.precisionAiming);
    }
}

static void testPrecisionShot() {
    using Button=Swing::Button;
    const auto profiles=manualFixture();
    Match m(profiles,true);
    m.hud.guard=Guard::Right;
    const Controls moving{.direction={1,1},.dash=true};
    runTicks(m,12,moving);
    const auto base=m.players[0].pos;
    assert(glm::length(m.players[0].velocity)>1);
    m.stepFrame({.direction={1,1},.dash=true,.toggleFocus=true});
    runTicks(m,50,moving);
    assert(m.players[0].pos==base && m.players[0].velocity==glm::vec3{});
    assert(m.players[0].motion==Motion::ReadyLow);
    m.stepFrame({.aimDelta={1000,2000},.powerSteps=50});
    const auto& aim=m.hud.focusAim;
    assert(aim.yaw==50 && aim.pitch==-30 && aim.power==1);
    m.stepFrame({.aimDelta={-2000,-2000},.powerSteps=-50});
    assert(aim.yaw==-50 && aim.pitch==65 && aim.power==.05f);
    m.stepFrame({.toggleFocus=true});
    m.stepFrame({.swing=Swing{Guard::Right,Button::Precision}});
    assert(!m.hud.swinging && !m.swingId);
    runTicks(m,10,moving);
    assert(m.players[0].pos!=base);
    m.stepFrame({.toggleFocus=true});
    assert(aim.yaw==0 && aim.pitch==18 && aim.power==.35f);

    // A distant ball stays unreachable, even with automatic footwork on.
    m.resetPractice();
    m.hud.guard=Guard::Right;
    feedBall(m,4);
    const auto start=m.players[0].pos;
    m.stepFrame({.toggleFocus=true});
    runTicks(m,55);
    assert(m.players[0].pos==start);
    m.stepFrame({.swing=Swing{Guard::Right,Button::Precision}});
    runTicks(m,80,moving);
    assert(m.players[0].pos==start && !m.contact && m.contacts==1);

    // Hold opposite movement inputs across the cue, including GM 100%
    // where switching focus cannot rely on a shuttle speed change.
    for (int feed:{3,4,2}) for (float speed:{.5f,1.f}) {
        Match ready(profiles,true);
        ready.hud.assisted=true;
        const auto g=feed==2?Guard::Up:feed==3?Guard::Left:Guard::Right;
        ready.hud.guard=g;
        feedBall(ready,feed);
        runTicks(ready,feed==2?135:75);
        const auto feet=ready.players[0].pos;
        ready.stepFrame({.toggleFocus=true,.focusSpeedSteps=speed==1?5:0});
        const auto& beat=ready.hud.beats[int(g)];
        for (int i=0;i<300 && !beat.ready;++i) ready.stepFrame(moving);
        assert(beat.ready && ready.players[0].pos==feet);
        for (float sign:{-1.f,1.f}) {
            auto shot=ready;
            shot.stepFrame({.direction={-1,0},.swing=Swing{g,Button::Precision},
                            .aimDelta={sign*100,-sign*200},.powerSteps=sign*3});
            assert(shot.hud.swingPrecision && !shot.hud.swingSpin && shot.hud.swingGuard==g);
            const auto a=shot.hud.focusAim;
            assert(a.yaw==sign*12 && a.pitch==18+sign*24);
            assert(std::abs(a.power-(.35f+sign*.15f))<.0001f);
            for (int j=0;j<50 && !shot.contact;++j)
                shot.stepFrame({.aimDelta={-300,200},.powerSteps=8});
            assert(shot.contact && shot.lastShot==Shot::Precision && shot.hud.peakHit);
            checkRecoveryClock(shot,profiles[0]);
            assert(shot.players[0].pos==feet && !shot.hud.focused);
            assert(glm::distance(shot.contact->cork,beat.point)<.001f);
            const auto v=shot.shuttle.vel;
            assert(shot.contact->outgoing==v && shot.shuttle.pos==shot.contact->cork);
            assert(std::abs(glm::length(v)-36*a.power)<.0001f);
            assert(std::abs(glm::degrees(std::atan2(v.x,-v.z))-a.yaw)<.0001f);
            assert(std::abs(glm::degrees(std::asin(v.y/glm::length(v)))-a.pitch)<.0001f);
            const auto next=shot.hud.trajectory[1];
            shot.stepFrame({});
            assert(shot.shuttle.pos==next);
        }
    }
}

static void testPrecisionServe() {
    auto profiles=manualFixture();
    auto& clip=profiles[0][int(Motion::Serve)];
    clip.hit=17*tick; // Prove the serve uses the rig's marker, not a fixed timeout.
    Match ready(profiles);
    const auto& h=ready.hud;
    const auto start=ready.players[0].pos+rotate(clip.center,ready.players[0].turn);
    const Controls press{.swing=Swing{Guard::Neutral,Swing::Button::Precision}};
    assert(h.serveDial() && !h.serveLocked && !h.focused && h.showAim && h.servePreview==Verdict::In);
    assert(glm::distance(h.aim,glm::vec3(-1.29f,flight_detail::radius,-2.51f))<.005f);
    const auto initial=h.serveAim;
    const auto held=ready.shuttle.pos;
    ready.hud.paused=true;
    ready.stepFrame(press);
    ready.hud.paused=false;
    runTicks(ready,360);
    assert(!ready.contacts && !h.queued && ready.shuttle.pos==held && ready.players[0].energy==1);
    auto tired=ready;
    tired.players[0].energy=0;
    tired.stepFrame(press);
    assert(tired.hud.tiredLife>0 && !tired.hud.queued && !tired.hud.serveLocked);
    runTicks(tired,60);
    tired.stepFrame(press);
    assert(tired.hud.serveLocked);

    auto dial=ready;
    dial.stepFrame({.toggleFocus=true,.aimDelta={3000,-3000},.powerSteps=100});
    const auto& a=dial.hud.serveAim;
    assert(a.yaw==50 && a.pitch==65 && a.power==1 && dial.hud.focused);
    dial.stepFrame({.aimDelta={-3000,3000},.powerSteps=-100});
    assert(a.yaw==-50 && a.pitch==-30 && a.power==.05f);
    assert(!dial.hud.queued && !dial.players[0].striking() && dial.shuttle.pos==held);
    assert(dial.hud.focusAim.yaw==0 && dial.hud.focusAim.pitch==18 && dial.hud.focusAim.power==.35f);
    dial.stepFrame(press);
    assert(dial.hud.serveLocked && !dial.hud.swinging && !dial.swingId);

    const auto serve=[&](FocusAim target,Verdict verdict) {
        auto m=ready;
        auto c=press;
        c.aimDelta={(target.yaw-initial.yaw)/.12f,(initial.pitch-target.pitch)/.12f};
        c.powerSteps=(target.power-initial.power)/.05f;
        m.stepFrame(c);
        const auto& view=m.hud;
        const auto predicted=view.aim;
        assert(view.servePreview==verdict && view.serveLocked && view.queued && view.serveDial());
        assert(m.players[0].motion==Motion::Serve && !m.players[0].elapsed && m.shuttle.pos==held);
        assert(std::abs(m.players[0].energy-.965f)<.00001f);
        const auto velocity=precisionVelocity(target);
        for (int i=1;i<=17;++i) {
            m.stepFrame({.direction={1,1},.stroke=Shot::Clear,.swing=press.swing,.aimDelta={500,300},.powerSteps=8});
            if (i<17) {
                assert(!m.contacts && view.phase==Phase::Serve && view.aim==predicted);
                assert(view.serveLocked && m.shuttle.vel==glm::vec3{} && m.shuttle.pos.y>start.y);
            }
        }
        assert(m.contacts==1 && !m.swingId && !view.serveDial() && !view.serveLocked && !view.showAim);
        assert(view.phase==Phase::Rally && view.recoveryLeft>0 && view.verdict==Verdict::None);
        assert(m.shuttle.pos==start && glm::distance(m.shuttle.vel,velocity)<.0001f);
        assert(view.trajectory.front()==start && glm::distance(view.trajectory.back(),predicted)<.0001f);
        assert(view.pathNet==(verdict==Verdict::Net));
        if (verdict==Verdict::In) return;
        for (int n=0;n<600 && !m.points;++n) m.stepFrame({});
        assert(m.points==1 && view.winner==1 && view.verdict==verdict && m.contacts==1);
        runTicks(m,190);
        assert(view.phase==Phase::Serve && view.server==1 && !view.serveDial() && !view.showAim);
        // The receiver's middle edge cannot consume or retarget the CPU serve.
        auto cpu=m;
        m.stepFrame(c);
        cpu.stepFrame({});
        for (int n=0;n<210 && m.contacts==1;++n) { m.stepFrame({}); cpu.stepFrame({}); }
        assert(m.contacts==2 && m.lastHitter==1 && m.shuttle.pos==cpu.shuttle.pos && m.shuttle.vel==cpu.shuttle.vel);
    };
    serve(initial,Verdict::In);
    serve({0,0,.5f},Verdict::Net);
    serve({0,initial.pitch,initial.power},Verdict::ServiceFault);
    serve({-20,30,1},Verdict::Out);

    Match gm(profiles,true);
    gm.stepFrame({.feed=1,.swing=press.swing,.aimDelta={100,100},.powerSteps=2});
    assert(!gm.hud.serveDial() && !gm.hud.queued && gm.hud.phase==Phase::Feeding);
    runTicks(gm,25);
    assert(gm.contacts==1 && gm.lastHitter==1 && gm.lastShot==Shot::ShortServe);
}

static glm::mat4 projection(const CourtCamera& camera,float ratio) {
    return glm::perspectiveRH_ZO(glm::radians(camera.verticalFov()),ratio,.05f,100.f);
}

static void testFirstPersonCamera() {
    constexpr float aspect=16.f/9;
    for (bool shoulder:{false,true}) {
        Match m(manualFixture(),true);
        auto& h=m.hud;
        h.shoulderView=shoulder;
        CourtCamera camera;
        const auto original=camera.update(m,0,aspect);
        const auto base=m.players[0].pos;
        FocusFrame frame{base+glm::vec3(.40f,1.22f,-.73f),base+glm::vec3(.53f,1.54f,-.98f),
                         m.shuttle.pos,false,base+glm::vec3(0,1.39f,-.17f),base+glm::vec3(0,1.08f,0)};
        auto pose=original;
        const auto transition=[&](int count) {
            for (int i=0;i<count;++i) {
                const auto last=pose;
                const float lens=camera.verticalFov();
                pose=camera.update(m,tick,aspect,&frame);
                assert(glm::distance(last[3],pose[3])<(shoulder?.16f:.55f));
                assert(glm::dot(last[2],pose[2])>.99f && std::abs(camera.verticalFov()-lens)<2.5f);
                assert(glm::distance(glm::vec3(pose[3]),frame.head+glm::vec3(0,.085f,0))>.12f);
            }
        };
        h.firstPerson=true;
        transition(18);
        h.firstPerson=false;
        transition(9);
        h.firstPerson=true;
        transition(60);
        const auto eye=glm::vec3(pose[3]);
        assert(glm::distance(eye,frame.head)<.23f && eye.y>frame.head.y && camera.verticalFov()>70);
        const auto vp=projection(camera,aspect)*glm::inverse(pose);
        for (auto p:{frame.hand,frame.face}) {
            const auto clip=vp*glm::vec4(p,1);
            assert(clip.w>.05f && std::abs(clip.x)<clip.w && std::abs(clip.y)<clip.w);
        }
        frame.head.y+=.024f;
        pose=camera.update(m,tick,aspect,&frame);
        assert(pose[3].y>eye.y && pose[3].y<eye.y+.01f);
        frame.head.y-=.024f;
        const auto turn=[&](glm::vec2 delta) {
            camera.mouseLook(h,delta);
            for (int i=0;i<80;++i) {
                const auto last=pose;
                pose=camera.update(m,tick,aspect,&frame);
                assert(glm::dot(pose[2],last[2])>.99f && std::abs(pose[0].y)<.0001f);
                const auto centre=frame.head+glm::vec3(0,.085f,0);
                assert(glm::dot(glm::vec3(pose[2]),centre-glm::vec3(pose[3]))>.12f);
            }
            return -glm::vec3(pose[2]);
        };
        m.players[0].turn=.35f;
        pose=camera.update(m,tick,aspect,&frame);
        const auto yaw=[&](float dx) {
            const auto local=rotate(turn({dx,0}),-m.players[0].turn);
            return glm::degrees(std::atan2(local.x,-local.z));
        };
        assert(std::abs(yaw(6000)-78)<.01f && std::abs(yaw(6000)-78)<.01f);
        assert(std::abs(yaw(-10)-76.5f)<.01f);
        assert(std::abs(yaw(-6000)+78)<.01f && std::abs(yaw(10)+76.5f)<.01f);
        m.players[0].turn=0;
        pose=camera.update(m,tick,aspect,&frame);
        const auto up=turn({0,-4000}),down=turn({0,4000});
        assert(up.y>.96f && up.y<.99f && down.y<-.94f && down.y>-.98f);
        const auto saved=turn({850,-480});
        assert(!m.simulationStep && !m.contacts && m.players[0].pos==base);
        h.guard=Guard::Up;
        m.stepFrame({.toggleStance=true});
        for (int i=0;i<48;++i) {
            m.stepFrame({});
            frame.head.y=base.y+1.39f+.20f*h.stanceBlend;
            transition(1);
        }
        m.stepFrame({.toggleFocus=true});
        frame.ball=base+glm::vec3(.18f,1.85f,-2.1f);
        camera.mouseLook(h,{800,600});
        transition(12);
        h.focused=false;
        transition(5);
        h.focused=true;
        transition(60);
        CourtCamera reference;
        h.firstPerson=false;
        auto close=reference.update(m,0,aspect);
        for (int i=0;i<60;++i) close=reference.update(m,tick,aspect,&frame);
        h.firstPerson=true;
        assert(camera.focused() && glm::distance(close[3],pose[3])<.001f);
        assert(glm::distance(close[2],pose[2])<.001f && camera.verticalFov()==reference.verticalFov());
        const auto standing=pose[3].y;
        const auto ready=frame;
        m.stepFrame({.aimDelta={80,50},.space=true});
        assert(h.focusAim.yaw>9 && h.focusAim.pitch==12 && h.jump.active());
        for (int n=1;n<=65;++n) {
            frame.head.y=ready.head.y+h.jump.height();
            frame.hand.y=ready.hand.y+h.jump.height();
            frame.face.y=ready.face.y+h.jump.height();
            frame.ball.y=ready.ball.y+h.jump.height();
            pose=camera.update(m,tick,aspect,&frame);
            m.stepFrame({});
        }
        assert(pose[3].y>standing+.26f);
        m.stepFrame({.toggleFocus=true});
        transition(60);
        assert(glm::distance(-glm::vec3(pose[2]),saved)<.001f);
        h.focused=true;
        transition(40);
        h.swinging=true;
        transition(5);
        h.focused=h.swinging=false;
        frame.impact=true;
        transition(1);
        frame.impact=false;
        transition(90);
        assert(!camera.inCloseUp() && glm::distance(-glm::vec3(pose[2]),saved)<.001f);
        h.firstPerson=false;
        transition(60);
        assert(!camera.blendingEyes());
        runTicks(m,100);
        m.stepFrame({.toggleStance=true});
        runTicks(m,48);
        for (int i=0;i<240;++i) pose=camera.update(m,tick,aspect);
        assert(h.shoulderView==shoulder && glm::distance(pose[3],original[3])<.001f);
    }

    // At a steep downward pitch the lens must still go around the head,
    // including when the opposite grip is selected during a turn.
    for (int hz:{30,60,120}) for (float side:{-1.f,1.f}) {
        Match m(manualFixture(),true);
        m.hud.firstPerson=true;
        m.hud.guard=side<0?Guard::Left:Guard::Right;
        const auto base=m.players[0].pos;
        FocusFrame frame{base+glm::vec3(side*.4f,1.2f,-.8f),base+glm::vec3(side*.7f,1.4f,-.95f),
                         base+glm::vec3(side*.85f,1.4f,-2.f),false,
                         base+glm::vec3(0,1.32f,-.2f),base+glm::vec3(0,1.11f,-.1f)};
        CourtCamera camera;
        camera.mouseLook(m.hud,{-520*side,420});
        const auto start=camera.update(m,0,aspect,&frame);
        auto pose=start;
        for (bool focus:{true,false}) {
            m.hud.focused=focus;
            glm::vec3 velocity{};
            for (int i=0;i<hz/2;++i) {
                const auto last=pose;
                pose=camera.update(m,1.f/hz,aspect,&frame);
                assert(glm::distance(glm::vec3(pose[3]),frame.head+glm::vec3(0,.085f,0))>.12f);
                const auto next=glm::vec3(pose[3]-last[3])*float(hz);
                assert(glm::length(next)<13.f && glm::distance(velocity,next)*hz<180.f);
                velocity=next;
            }
        }
        assert(glm::distance(start[2],pose[2])<.001f);
    }

    Match game(manualFixture());
    game.hud.firstPerson=true;
    CourtCamera camera;
    const auto pose=camera.update(game,tick,aspect);
    camera.mouseLook(game.hud,{500,-100});
    assert(camera.update(game,tick,aspect)==pose);
    game.stepFrame({.swing=Swing{Guard::Neutral,Swing::Button::Precision}});
    runTicks(game,22);
    assert(game.contacts==1);
    for (int i=0;i<60;++i) camera.update(game,tick,aspect);
    const auto after=camera.update(game,tick,aspect);
    assert(std::abs(rotate(glm::vec3(after[2]),-game.players[0].turn).x)<.001f);
    game.stepFrame({.direction={1,0},.dash=true});
    runTicks(game,10);
    const auto moved=camera.update(game,tick,aspect);
    const auto eyeMotion=glm::vec3(moved[3]-after[3])+.14f*glm::vec3(moved[2]-after[2]);
    assert(glm::distance(eyeMotion,game.players[0].pos-glm::vec3(1.03f,0,3.18f))<.001f);
    game.restart();
    assert(game.hud.firstPerson && game.hud.serveDial());
}

static void testFocusReacquire() {
    // Release, flick across the chest, then re-enter before the camera
    // finishes pulling out. A short arc must keep the incoming ball and
    // the moving grip in frame without jumping to a high court view.
    constexpr float aspect=16.f/9;
    for (bool left:{false,true}) {
        Match m(manualFixture(),true);
        CourtCamera camera;
        const auto base=m.players[0].pos;
        const float sign=left?-1.f:1.f;
        m.hud.guard=left?Guard::Right:Guard::Left;
        const glm::vec3 head=base+glm::vec3(0,1.39f,-.17f);
        const glm::vec3 chest=base+glm::vec3(0,1.1f,0);
        auto pose=camera.update(m,0,aspect);
        for (int i=-45;i<=52;++i) {
            if (i==2) m.hud.guard=left?Guard::Left:Guard::Right;
            m.stepFrame({.toggleFocus=i==-45 || i==0 || i==5});
            const float u=glm::smoothstep(2.f,28.f,float(i));
            const auto hand=base+glm::vec3(sign*glm::mix(-.71f,.66f,u),1.17f,-.62f);
            const auto face=hand+glm::vec3(sign*glm::mix(-.18f,.21f,u),.4f,-.11f);
            const auto ball=base+glm::vec3(.05f,2.35f,-3.6f+.018f*i);
            const FocusFrame frame{hand,face,ball,false,head,chest};
            const auto previous=pose;
            pose=camera.update(m,tick,aspect,&frame);
            if (i<0) continue;
            const auto eye=glm::vec3(pose[3]);
            assert(eye.y<3.3f && glm::distance(eye,glm::vec3(previous[3]))<.35f);
            const auto vp=projection(camera,aspect)*glm::inverse(pose);
            for (auto p:{hand,face,ball}) {
                const auto v=vp*glm::vec4(p,1);
                assert(v.w>0 && std::abs(v.x)<v.w && std::abs(v.y)<v.w);
                const auto ray=p-eye;
                const float t=std::clamp(glm::dot(head-eye,ray)/glm::dot(ray,ray),0.f,1.f);
                assert(glm::distance(head,eye+t*ray)>.10f);
            }
        }
    }
}

static void testFocusSwingCamera() {
    constexpr float aspect=16.f/9;
    for (float dt:{tick,2*tick,4*tick}) for (bool shoulder:{false,true}) {
        Match m(manualFixture(),true);
        auto& h=m.hud;
        h.shoulderView=shoulder;
        h.guard=h.swingGuard=Guard::Left;
        h.focused=true;
        const auto grip=m.players[0].pos+glm::vec3(-.74f,1.15f,-.6f);
        FocusFrame frame{grip,grip+glm::vec3(-.18f,.36f,-.14f),grip+glm::vec3(-.3f,.6f,-.6f)};
        CourtCamera camera;
        auto pose=camera.update(m,0,aspect);
        for (int i=0;i<48;++i) pose=camera.update(m,dt,aspect,&frame);
        assert(camera.verticalFov()==CourtCamera::fov);

        // Start in motion. An abrupt reversal of the animated wrist must
        // leave the camera coasting in the same direction, slowing down.
        frame.hand.x+=dt;
        frame.face.x+=dt;
        frame.ball.x+=dt;
        const auto previous=pose;
        pose=camera.update(m,dt,aspect,&frame);
        auto step=pose[3]-previous[3];
        auto still=camera;
        auto moving=frame;
        h.swinging=true;
        for (int i=0;i<12;++i) {
            moving.hand.x=grip.x+(i%2?.68f:-.32f);
            moving.face.y=grip.y+(i%2?1.2f:-.25f);
            moving.ball=moving.face;
            const auto next=camera.update(m,dt,aspect,&moving);
            assert(next==still.update(m,dt,aspect,&frame));
            const auto delta=next[3]-pose[3];
            if (i==0) assert(glm::dot(delta,step)>0);
            assert(glm::length(delta)<glm::length(step)+.00001f);
            step=delta;
            pose=next;
        }
        // A miss can rejoin a displaced grip without snapping to it.
        auto miss=camera;
        h.swinging=false;
        auto next=miss.update(m,dt,aspect,&moving);
        assert(glm::distance(next[3],pose[3])<.05f);
        for (int i=0;i<40;++i) next=miss.update(m,dt,aspect,&moving);
        assert(miss.focused() && glm::distance(next[3],pose[3])>.1f);

        h.focused=false;
        moving.impact=true;
        pose=camera.update(m,dt,aspect,&moving);
        assert(camera.focused());
        moving.impact=false;
        next=camera.update(m,dt,aspect,&moving);
        assert(!camera.focused() && camera.inCloseUp());
        assert(std::abs(camera.verticalFov()-CourtCamera::fov)<.03f);
        assert(glm::distance(next[3],pose[3])<.05f && glm::dot(next[2],pose[2])>.9999f);
        assert(camera.update(m,0,aspect,&moving)==next);
        // A new Q during the pull must start from the displayed view.
        h.focused=true;
        pose=camera.update(m,dt,aspect,&frame);
        assert(camera.focused() && glm::distance(next[3],pose[3])<.18f);
    }
}

static void testStanceCamera() {
    for (float ratio:{707.f/484,16.f/9}) {
        Match m(manualFixture(),true);
        CourtCamera camera;
        auto pose=camera.update(m,0,ratio);
        const auto base=m.players[0].pos;
        const auto lowEye=pose[3];
        const float lowFov=camera.verticalFov();
        const auto screenY=[&](float height) {
            const auto p=projection(camera,ratio)*glm::inverse(pose)*glm::vec4(base+glm::vec3(0,height,0),1);
            return .5f-.5f*p.y/p.w;
        };
        const float lowArm=screenY(1.f)-screenY(1.5f);
        assert(lowFov>CourtCamera::fov && screenY(0)>1.f);
        // The view follows the transfer, including reversal before the
        // ready clip, without a cut on the input edge or on pause.
        float fovStep=0;
        const auto change=[&](int frames) {
            for (int i=0;i<frames;++i) {
                const float before=camera.verticalFov();
                m.stepFrame({.toggleStance=i==0});
                const auto next=camera.update(m,tick,ratio);
                const float after=camera.verticalFov();
                const float delta=after-before;
                assert(std::abs(delta)<.5f && std::abs(delta-fovStep)<.06f);
                fovStep=delta;
                assert(glm::distance(next[3],pose[3])<.11f && glm::dot(next[2],pose[2])>.999f);
                assert(camera.update(m,0,ratio)==next && camera.verticalFov()==after);
                pose=next;
            }
        };
        change(180);
        assert(camera.verticalFov()<CourtCamera::fov && pose[3].z>lowEye.z+1.f);
        assert(screenY(0)<.92f && screenY(1.80f)>.05f);
        assert(lowArm>1.25f*(screenY(1.f)-screenY(1.5f)));
        change(17);
        change(80);
        change(200);
        assert(std::abs(camera.verticalFov()-lowFov)<.01f && glm::distance(pose[3],lowEye)<.002f);
    }
}

static void testCourtCamera() {
    constexpr float aspect=16.f/10, dt=2*tick;
    Match m(manualFixture(),true);
    CourtCamera camera;
    auto pose=camera.update(m,0,aspect);
    const auto shoulder=glm::vec3(pose[3]);
    assert(m.hud.shoulderView && shoulder.x>m.players[0].pos.x &&
           shoulder.z>m.players[0].pos.z && shoulder.y<3.f);

    // Reverse before reaching the wide view. Neither direction may cut.
    const auto switchView=[&](bool close,int frames) {
        m.hud.shoulderView=close;
        for (int i=0;i<frames;++i) {
            const auto next=camera.update(m,dt,aspect);
            assert(glm::distance(next[3],pose[3])<1 && glm::dot(next[2],pose[2])>.99f);
            pose=next;
        }
    };
    switchView(false,12);
    assert(pose[3].y>shoulder.y && pose[3].y<8.1f);
    assert(camera.update(m,0,aspect)==pose);
    switchView(true,60);
    assert(glm::distance(glm::vec3(pose[3]),shoulder)<.001f);
    switchView(false,60);
    assert(camera.verticalFov()==CourtCamera::fov);
    assert(glm::distance(glm::vec3(pose[3]),glm::vec3(1.18f,8.1f,12.95f))<.001f);
    m.restart();
    assert(!m.hud.shoulderView);

    // The close-up uses the post-IK sample, including the rendered
    // impact after game speed has already returned to normal.
    for (float ratio:{16.f/9,1.f,9.f/16}) for (float side:{-1.f,1.f}) {
        CourtCamera close;
        m.hud.shoulderView=side>0;
        m.hud.guard=side>0?Guard::Right:Guard::Left;
        const auto base=m.players[0].pos;
        FocusFrame frame{base+glm::vec3(side*.79f,1.1f,-.50f),
                         base+glm::vec3(side*.94f,1.5f,-.69f),
                         base+glm::vec3(side*1.25f,2.1f,-1.2f)};
        const auto original=close.update(m,0,ratio);
        m.hud.focused=true;
        for (int i=0;i<18;++i) pose=close.update(m,dt,ratio,&frame);
        assert(close.focused() && pose!=original && close.update(m,0,ratio,&frame)==pose);
        assert(close.verticalFov()==CourtCamera::fov);
        const auto vp=projection(close,ratio)*glm::inverse(pose);
        for (auto p:{frame.hand,frame.face,frame.ball}) {
            const auto v=vp*glm::vec4(p,1);
            assert(v.w>0 && std::abs(v.x)<v.w && std::abs(v.y)<v.w);
        }
        m.hud.focused=false;
        frame.impact=true;
        frame.ball=frame.face;
        close.update(m,dt,ratio,&frame);
        assert(close.focused());
        frame.impact=false;
        for (int i=0;i<42;++i) pose=close.update(m,dt,ratio,&frame);
        assert(!close.inCloseUp() && pose==original);
    }

    // Project live feeds through the same lens as the HUD. The shuttle must
    // remain visible through the interception, even with the path hidden.
    for (bool high:{false,true}) for (bool assist:{false,true}) for (int key=0;key<10;++key) {
        const float ratio=assist?aspect:4.f/3.f;
        Match feed(manualFixture(),true);
        if (high) {
            feed.stepFrame({.toggleStance=true});
            runTicks(feed,80);
        }
        feed.hud.assisted=assist;
        feed.hud.guard=key==2||key==7||key==8?Guard::Up:
                       key==3||key==5||key==9?Guard::Left:Guard::Right;
        CourtCamera visible, hidden;
        bool airborne=false, reachable=false;
        feed.stepFrame({.feed=key});
        for (int i=0;i<300 && feed.hud.phase!=Phase::Practice;++i) {
            feed.hud.showTrajectory=true;
            const auto view=visible.update(feed,dt,ratio);
            feed.hud.showTrajectory=false;
            assert(hidden.update(feed,dt,ratio)==view);
            assert(visible.verticalFov()==hidden.verticalFov());
            if (feed.hud.phase==Phase::Rally) {
                airborne=true;
                const auto vp=projection(visible,ratio)*glm::inverse(view);
                const auto p=vp*glm::vec4(feed.shuttle.pos,1);
                assert(p.w>0 && std::abs(p.x)<p.w && std::abs(p.y)<p.w);
                const auto head=vp*glm::vec4(feed.players[0].pos+glm::vec3(0,1.65f,0),1);
                assert(head.w>0 && std::abs(head.x)<head.w && std::abs(head.y)<head.w*.85f);
                reachable |= feed.hud.inRange==feed.hud.guard;
            }
            runTicks(feed,2);
        }
        assert(airborne && feed.hud.phase==Phase::Practice);
        if (assist && (key==3 || key==4 || key==7 || key==8)) assert(reachable);
    }
}

static void testReceivingCamera() {
    // The render cadence changes, the flight still runs at 120 Hz. Measure
    // the court geometry directly even when neither marker is drawn.
    for (int interval:{1,2,4}) for (int key:{2,7,8,3,0}) for (bool assisted:{false,true})
    for (float ratio:{16.f/9.f,4.f/3.f}) for (int retreatAt:{-1,0,90}) {
        const bool high=key==2 || key==7 || key==8;
        if (!high && (retreatAt>=0 || ratio<1.5f)) continue;
        Match m(manualFixture(),true);
        auto& h=m.hud;
        h.guard=high?Guard::Up:key==3?Guard::Left:Guard::Right;
        h.assisted=assisted;
        h.showTrajectory=false;
        CourtCamera camera;
        auto previous=camera.update(m,0,ratio);
        const float dt=interval*tick;
        glm::vec3 angularStep{};
        int landingChecks=0, netChecks=0, peakChecks=0;
        bool retreated=false;
        for (int t=0;t<420;t+=interval) {
            const bool back=retreatAt>=0 && !retreated && h.phase==Phase::Rally && h.pathNext>=retreatAt;
            m.stepFrame({.direction={0,back?-1.f:0.f},.dash=back,.feed=t==0?key:-1});
            if (back) {
                assert(m.players[0].dash.active() && h.highStance);
                retreated=true;
            }
            runTicks(m,interval-1);
            const auto pose=camera.update(m,dt,ratio);
            assert(camera.update(m,0,ratio)==pose);
            const glm::vec3 delta=pose[2]-previous[2];
            assert(glm::length(delta)<glm::radians(95.f)*dt);
            // No abrupt reversal as the shuttle lands or the lens settles.
            if (interval==2) assert(glm::length(delta-angularStep)<glm::radians(.65f));
            angularStep=delta;
            previous=pose;
            if (h.phase!=Phase::Rally) continue;
            const auto vp=projection(camera,ratio)*glm::inverse(pose);
            const auto screen=[&](glm::vec3 p) {
                const auto v=vp*glm::vec4(p,1);
                assert(v.w>0);
                return glm::vec2(.5f+.5f*v.x/v.w,.5f-.5f*v.y/v.w);
            };
            const auto ring=[&](glm::vec3 center,float radius) {
                for (int i=0;i<32;++i) {
                    const float a=glm::two_pi<float>()*i/32;
                    const auto p=screen(center+radius*glm::vec3(std::cos(a),0,std::sin(a)));
                    assert(p.x>.025f && p.x<.975f && p.y>.06f && p.y<.92f);
                }
            };
            const auto ball=screen(m.shuttle.pos);
            assert(ball.x>0 && ball.x<1 && ball.y>.075f && ball.y<.92f);
            if (high && m.shuttle.pos.y>4.65f) {
                const auto base=m.players[0].pos;
                const float height=screen(base).y-screen(base+glm::vec3(0,1.65f,0)).y;
                assert(height>(key==7?.25f:.28f));
                ++peakChecks;
            }
            if (key==3 && assisted && h.showIntercept) {
                ring(h.intercept,h.interceptRadius);
                ++netChecks;
            }
            // From net crossing through touchdown, the entire near rim
            // must clear the control strip, including during a diagonal dash.
            if ((high && m.shuttle.pos.z>=0) || int(h.trajectory.size())-h.pathNext<=40) {
                ring(h.landing,h.landingRadius);
                ++landingChecks;
            }
        }
        assert(landingChecks>0);
        if (key==3 && assisted) assert(netChecks>0);
        if (high) assert(peakChecks>0);
        assert(retreated==(retreatAt>=0));
    }
}

static void testFeedPresets() {
    Match m(fixture(),true);
    m.hud.assisted=true;
    assert(m.hud.gm && !m.hud.repeat && m.hud.phase==Phase::Practice);
    const Shot expected[] = {Shot::Smash, Shot::ShortServe, Shot::LongServe, Shot::Drop, Shot::Drop,
                             Shot::Drive, Shot::Drive, Shot::Clear, Shot::Clear, Shot::Smash};
    for (int key=0;key<10;++key) {
        feedBall(m,key);
        assert(m.lastShot==expected[key]);
        const Flight first=m.shuttle;
        // Let the live flight cross the net and reach the floor untouched.
        for (int t=0;t<600 && m.hud.phase==Phase::Rally;++t) m.stepFrame({});
        assert(m.hud.phase==Phase::Practice && m.hud.verdict==Verdict::In);
        const auto p=m.shuttle.pos;
        assert(inCourt(p,0) && p.y<.02f && glm::distance(p,landing(first))<.01f);
        assert(std::abs(p.x-feeds[key].x)<.02f && std::abs(p.z-feeds[key].depth)<.02f);
        if (key!=1 && key!=2) assert(key%2 ? p.x<0 : p.x>0);
        if (key==1) assert(p.z>=1.98f && p.z<4);
        if (key==2) assert(p.z>5);
        feedBall(m,key);
        assert(first.pos==m.shuttle.pos && first.vel==m.shuttle.vel);
        // Every preset must offer a reachable intercept from the default base.
        Match attempt = m;
        for (int t=0;t<600 && attempt.hud.receiver==0 && attempt.hud.phase==Phase::Rally;++t) {
            Controls c;
            if (!attempt.hud.queued && attempt.hud.timeToHit>0 && attempt.hud.timeToHit<.37f)
                c.stroke=Shot::Clear;
            attempt.stepFrame(c);
        }
        assert(attempt.lastHitter==0 && attempt.hud.attempt && attempt.hud.contactError<=.235f);
    }
    runTicks(m,600);
    assert(m.contacts==20 && !m.points && !m.hud.score[0] && !m.hud.score[1]);
}

static void testFeedControls() {
    Match m(fixture(),true);
    m.hud.assisted=true;
    const auto center=m.players[0].pos;
    m.stepFrame({.feed=7});
    feedBall(m,2); // change the requested shot during wind-up
    assert(m.lastShot==Shot::LongServe);
    m.hud.paused=true;
    const auto ball=m.shuttle.pos;
    m.stepFrame({.feed=3});
    runTicks(m,30);
    assert(m.shuttle.pos==ball && m.hud.phase==Phase::Rally);
    m.hud.paused=false;

    m.stepFrame({.stroke=Shot::Clear});
    assert(m.hud.queued);
    feedBall(m,8); // replace an incoming ball and clear the queued return
    assert(m.lastShot==Shot::Clear);
    for (int t=0;t<700 && m.hud.phase==Phase::Rally;++t) {
        Controls c{};
        if (!m.hud.queued && m.hud.timeToHit>0 && m.hud.timeToHit<.37f) c.stroke=Shot::Clear;
        m.stepFrame(c);
    }
    runTicks(m,300);
    assert(m.hud.phase==Phase::Practice && m.contacts==3 && !m.points);
    assert(m.lastHitter==0 && m.hud.attempt && m.hud.contactError<=.235f);

    runTicks(m,15,{.direction={-1,0}});
    const auto start=m.players[0].pos;
    assert(start.x<center.x);
    feedBall(m,4);
    assert(!m.hud.attempt && m.players[0].pos==start);
    m.stepFrame({.toggleRepeat=true});
    for (int t=0;t<900 && m.contacts==4;++t) m.stepFrame({});
    assert(m.hud.repeat && m.contacts==5 && m.lastShot==Shot::Drop);
    assert(m.players[0].pos==start);
    m.stepFrame({.resetFeed=true});
    runTicks(m,600);
    assert(!m.hud.repeat && m.hud.phase==Phase::Practice && m.players[0].pos==center);
    assert(m.contacts==5 && !m.points && !m.hud.queued);

    // A miss must clear the old aim and leave the measured error visible.
    m.hud.assisted=false;
    runTicks(m,55,{.direction={1,0}});
    m.stepFrame({.stroke=Shot::Drive,.feed=7});
    runTicks(m,500);
    assert(m.hud.phase==Phase::Practice && m.hud.attempt && m.hud.contactError>.235f);
    assert(!m.hud.queued && !m.hud.showAim && m.contacts==6 && !m.points);

    Match game(fixture());
    game.stepFrame({.feed=3});
    game.stepFrame({.toggleRepeat=true});
    game.stepFrame({.resetFeed=true});
    runTicks(game,300);
    assert(!game.hud.gm && !game.hud.repeat && game.hud.phase==Phase::Serve && !game.contacts);
}

enum class Strategy { Low, High, Switch };
static void testFullGame(Strategy strategy);

int main() {
    testGuardInput();
    testGuardClips();
    testStanceSwitch();
    testStanceMovement();
    testAssistAndTrajectoryDefaults();
    testDash();
    testDirectionalDash();
    testGuidedDashAndHeldRetreat();
    testHeldForwardChase();
    testRecoveryAndEnergy();
    testImmediateSwings();
    testMouseAttacks();
    testSurfaceNormals();
    testMouseAim();
    testDirectReturns();
    testLateReturns();
    testDuelMouseReturn();
    testStringBed();
    testStrokeFlow();
    testStrokeWrist();
    testStrokeDetail();
    testReceivePreparation();
    testReceiveTracking();
    testReceiveApproach();
    testMovementContacts();
    testOverheadSteps();
    testTravelFacing();
    testRunningGuard();
    testStrokeFootwork();
    testReachZones();
    testTimingSliders();
    testTrajectoryReach();
    testReachMarkers();
    testTrajectoryPreview();
    testFocus();
    testFocusSlowZone();
    testFocusJump();
    testFocusButtons();
    testFocusVolume();
    testPrecisionShot();
    testPrecisionServe();
    testFirstPersonCamera();
    testFocusReacquire();
    testFocusSwingCamera();
    testStanceCamera();
    testCourtCamera();
    testReceivingCamera();
    testFeedPresets();
    testFeedControls();
    assert(won(11,8,11) && !won(11,10,11) && won(15,14,11) && !won(14,13,11));
    assert(judge({-2.59f,0,-6.7f},1,true,1)==Verdict::In);
    assert(judge({-2.60f,0,-6.7f},1,true,1)==Verdict::Out);
    assert(judge({1.2f,0,-4.f},1,true,1)==Verdict::ServiceFault);
    assert(judge({.5f,0,1.8f},0,true,-1)==Verdict::ServiceFault);
    Match m(fixture());
    assert(m.hud.phase==Phase::Serve && m.hud.server==0);
    m.stepFrame({{},Shot::Drop});
    for(int t=0;t<25;t++) m.stepFrame({});
    assert(m.lastShot==Shot::ShortServe && m.contacts==1);
    m.hud.paused = true;
    const auto pos = m.shuttle.pos;
    for(int t=0;t<50;t++) m.stepFrame({});
    assert(m.shuttle.pos==pos);
    m.hud.paused = false;
    for(int t=0;t<1200 && !m.points;t++) m.stepFrame({});
    assert(m.points==1 && m.hud.winner==1 && m.hud.rally>=2);
    for(int t=0;t<200;t++) m.stepFrame({});
    assert(m.hud.server==1 && m.players[1].pos.x>0);
    m.hud.assisted = false;
    m.restart();
    assert(!m.hud.assisted && m.points==0 && m.contacts==0);
    for (auto strategy : {Strategy::Low, Strategy::High, Strategy::Switch}) testFullGame(strategy);
}

static void testFullGame(Strategy strategy) {
    Match m(fixture());
    m.hud.assisted=true;
    int longest=0, shots[int(Shot::Precision)+1]{};
    // Allow for long rallies and deuce, but still bound a stalled simulation.
    for(int t=0;t<120*900 && m.hud.phase!=Phase::Finished;++t) {
        Controls c;
        if (strategy==Strategy::High) c.toggleStance = t==0;
        if (strategy==Strategy::Switch && m.hud.showIntercept && !m.hud.queued)
            c.toggleStance = m.hud.highStance != (m.hud.intercept.z>m.players[0].pos.z+.2f);
        if (m.hud.phase==Phase::Serve && !m.hud.server && !m.hud.queued)
            c.stroke = m.points%2 ? Shot::Drop : Shot::Clear;
        if (m.hud.phase==Phase::Rally && m.hud.receiver==0 && !m.hud.queued &&
            m.hud.timeToHit>0 && m.hud.timeToHit<.37f)
            c.stroke = Shot((m.contacts/2+m.points)%4);
        if (c.stroke || m.hud.queued) c.direction.x = (m.contacts/2)%2 ? 1.f : -1.f;
        const unsigned before=m.contacts;
        m.stepFrame(c);
        if (strategy!=Strategy::Switch) assert(m.hud.highStance==(strategy==Strategy::High));
        if (before!=m.contacts) {
            ++shots[int(m.lastShot)];
            assert(m.players[m.lastHitter].striking());
            assert(m.shuttle.pos.y>0 && std::isfinite(m.shuttle.vel.y));
        }
        for(const auto& p:m.players) {
            assert(p.energy>=0 && p.energy<=1 && std::abs(p.pos.x)<=3.76f);
        }
        longest=std::max(longest,m.hud.rally);
    }
    std::cout<<"Final "<<m.hud.score[0]<<" - "<<m.hud.score[1]<<", hits "<<m.contacts
             <<", longest rally "<<longest<<", shots";
    for(auto n:shots) std::cout<<" "<<n;
    std::cout<<std::endl;
    assert(m.hud.phase==Phase::Finished && longest>=4);
    assert(m.points==m.hud.score[0]+m.hud.score[1]);
    assert(m.hud.score[0]>0 && m.hud.score[1]>0);
}

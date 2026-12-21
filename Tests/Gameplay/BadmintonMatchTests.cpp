#include "Projects/Badminton/CourtCamera.hpp"
#include "Projects/Badminton/Guard.hpp"
#include <cassert>
#include <iostream>

using namespace badminton;

// Contact fixtures are in metres relative to the two original character rigs.
// The host derives these from the actual skeletal clips on each game start.
static Profiles fixture() {
    return {{
        {{ {{},0,1.6f}, {{.871f,1.587f,-.880f},.5f,1.2f}, {{.728f,1.442f,-.909f},.2f,.467f},
           {{.781f,.621f,-.872f},11.f/60,.50f}, {{-.641f,1.307f,-.946f},11.f/60,.50f},
           {{.454f,2.235f,-.469f},11.f/60,.533f}, {{.451f,.957f,-.916f},11.f/60,.5f}, {{},0,.533f},
           {{},0,1.6f}, {{},0,1.6f}, {{},0,20.f/60} }},
        {{ {{},0,1.6f}, {{.839f,1.491f,-.831f},.5f,1.2f}, {{.703f,1.359f,-.861f},.2f,.467f},
           {{.752f,.565f,-.828f},11.f/60,.50f}, {{-.626f,1.229f,-.891f},11.f/60,.50f},
           {{.433f,2.112f,-.443f},11.f/60,.533f}, {{.442f,.881f,-.874f},11.f/60,.5f}, {{},0,.533f},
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

static Profiles manualFixture() {
    auto profiles=fixture();
    for (auto& rig:profiles) for (const auto& c:directCases) {
        for (Motion motion:{c.low,c.high}) {
            auto& clip=rig[int(motion)];
            clip.center=c.center;
            clip.hit=(c.heavy?14.f:10.f)/60;
            clip.duration=(c.heavy?41.f:30.f)/60;
            clip.sweep.fill(clip.center);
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
    for (int t=0;t<60;++t) {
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
static float travel(bool high, glm::vec2 direction, bool sprint) {
    Match m(fixture());
    m.hud.assisted=false;
    if (high) m.stepFrame({.toggleStance=true});
    runTicks(m,60);
    m.stepFrame({{},Shot::Clear});
    runTicks(m,60);
    const auto start = m.players[0].pos;
    runTicks(m,35,{.direction=direction,.sprint=sprint});
    assert(m.hud.phase==Phase::Rally && m.hud.receiver==1);
    const auto delta = m.players[0].pos-start;
    return glm::dot(delta,glm::normalize(glm::vec3(direction.x,0,-direction.y)));
}

static void testStanceMovement() {
    for (bool sprint : {false,true}) {
        for (float x : {0.f,1.f}) {
            assert(travel(false,{x,1},sprint)>travel(true,{x,1},sprint));
            assert(travel(true,{x,-1},sprint)>travel(false,{x,-1},sprint));
        }
        const float lateral = travel(false,{1,0},sprint);
        assert(lateral>0 && std::abs(lateral-travel(true,{1,0},sprint))<.001f);
    }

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
        assert(m.shuttle.vel.z<0 && std::abs(m.shuttle.vel.x)<.001f);
        const auto end=landing(m.shuttle);
        assert(std::abs(end.x-contact.x)<.01f && std::abs(end.z+c.depth)<.03f);
        runTicks(m,600);
        assert(m.contacts==2 && m.hud.verdict==Verdict::In && m.hud.phase==Phase::Practice);

        // Identical timing, wrong side. No magnetic snap to the opponent's ball.
        miss.hud.guard=c.guard==Guard::Left ? Guard::Right : Guard::Left;
        miss.stepFrame({.swing=Swing{miss.hud.guard,c.heavy}});
        runTicks(miss,120);
        assert(miss.contacts==1 && miss.lastHitter==1);

        // Use the actual feed trajectory and assistance, with no overrides.
        Match guided(profiles,true);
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
        assert(guided.contacts==2 && guided.lastShot==c.shot && guided.shuttle.vel.x==0);
        assert(guided.hud.attempt && std::isfinite(guided.hud.contactError));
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
        assert(m.shuttle.vel.z<0 && m.shuttle.vel.x==0 && m.hud.inRange==Guard::Neutral);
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
    fast.shuttle={fast.players[0].pos+a,(b-a)/tick};
    fast.stepFrame({.swing=Swing{Guard::Right,false}});
    assert(fast.contacts==2 && fast.lastShot==Shot::NetShot);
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
    runTicks(turned,36);
    assert(turned.contacts==2 && turned.lastShot==Shot::Lift);
}

static void testTimingSliders() {
    const auto profiles=manualFixture();
    const auto noNotes=[](const HudView& h) {
        for (const auto& beat:h.beats) assert(!beat.active && !beat.ready);
    };
    for (const auto& c:directCases) {
        Match m(profiles,true);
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
        assert(glm::distance(m.hud.trajectory.front(),expected)<.001f);
        assert(std::abs(m.hud.contactHeight-expected.y)<.001f);
        noNotes(m.hud);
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
    assert(h.trajectory.front().z>0 && h.trajectory.back().z<0);
    assert(glm::distance(h.trajectory.back(),landing(shown.shuttle))<.001f);
    shown.stepFrame({.resetFeed=true});
    assert(h.phase==Phase::Practice && h.trajectory.empty() && h.pathNext==0);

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
    assert(glm::distance(glm::vec3(pose[3]),glm::vec3(1.18f,8.1f,12.95f))<.001f);
    m.restart();
    assert(!m.hud.shoulderView);

    // Project live feeds through the same lens as the HUD. The shuttle must
    // remain visible through the interception, even with the path hidden.
    for (bool assist:{false,true}) for (int key=0;key<10;++key) {
        const float ratio=assist?aspect:4.f/3.f;
        const auto lens=glm::perspectiveRH_ZO(glm::radians(CourtCamera::fov),ratio,.05f,100.f);
        Match feed(manualFixture(),true);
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
            if (feed.hud.phase==Phase::Rally) {
                airborne=true;
                const auto vp=lens*glm::inverse(view);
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

static void testFeedPresets() {
    Match m(fixture(),true);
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
        Controls c{.sprint=true};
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
    testImmediateSwings();
    testDirectReturns();
    testReachZones();
    testTimingSliders();
    testTrajectoryPreview();
    testCourtCamera();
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
    int longest=0, shots[8]{};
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
        c.sprint = m.hud.stamina>.3f;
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

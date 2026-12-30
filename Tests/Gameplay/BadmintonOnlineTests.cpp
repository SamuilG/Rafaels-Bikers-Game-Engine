#include "BadmintonDuelFixture.hpp"
#include "Projects/Badminton/OnlineMatch.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>

using namespace badminton;

namespace {

void wireFormat() {
    CourtInput input;
    input.controls={.direction={-1,.5f},.stroke=Shot::Smash,.dash=true,.dashAxis=-.75f,
                    .toggleStance=true,.feed=3,.swing=Swing{Guard::Right,Swing::Button::Precision},
                    .toggleFocus=true,.aimDelta={-150,50},.powerSteps=-2,.space=true};
    input.guard=Guard::Left;
    input.assisted=false;
    input.rematch=true;
    const auto wire=input.encode();
    CourtInput decoded;
    assert(CourtInput::decode(wire,decoded) && decoded.encode()==wire);
    const auto& c=decoded.controls;
    assert(decoded.guard==Guard::Left && !decoded.assisted && decoded.rematch);
    assert(c.toggleStance && c.toggleFocus && c.space && c.dash && c.feed==-1);
    assert(c.stroke==Shot::Smash && c.swing && c.swing->guard==Guard::Right);
    assert(c.swing->button==Swing::Button::Precision && c.aimDelta==input.controls.aimDelta);
    assert(c.powerSteps==-2 && c.dashAxis && std::abs(*c.dashAxis+.75f)<.0001f);
    assert(glm::distance(c.direction,input.controls.direction)<.0001f);
    // A short tap, an initial press and subsequent held frames are distinct.
    for (bool edge:{false,true}) for (bool held:{false,true}) {
        CourtInput sample;
        sample.controls.dash=edge;
        sample.controls.dashHeld=held;
        assert(CourtInput::decode(sample.encode(),decoded));
        assert(c.dash==edge && c.dashHeld==held);
    }
    const auto reject=[&](int index,std::uint8_t value) {
        auto invalid=wire;
        invalid[index]=value;
        assert(!CourtInput::decode(invalid,decoded));
    };
    reject(1,4);   // Guard
    reject(2,5);   // Only four selectable keyboard shots
    reject(3,6);   // Swing button
    reject(3,33);  // Swing guard
    reject(16,0x04);
    reject(16,0x49);
}

template<class Poll>
void waitUntil(Poll poll) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (!poll()) {
        if (std::chrono::steady_clock::now()>=end)
            throw std::runtime_error("Timed out waiting for loopback match.");
        std::this_thread::yield();
    }
}

void connectPair(OnlineMatch& host,OnlineMatch& guest) {
    waitUntil([&] {
        host.poll();
        guest.poll();
        assert(!host.error() && !guest.error());
        return host.ready() && guest.ready();
    });
}

void heldDash(bool chase) {
    OnlineMatch host(duelFixture(),true,"",0,engine::net::ListenScope::Loopback);
    assert(host.port()!=0);
    OnlineMatch guest(duelFixture(),false,"127.0.0.1",host.port());
    connectPair(host,guest);
    CourtInput a,b;
    a.assisted=false;
    const MatchSpeed gm{4,chase?2:4};
    // Batch each host render as four ticks. Drain both sides to the same
    // simulation tick before comparing the two views of the runner.
    const auto render=[&] {
        const auto target=host.local().simulationStep+4;
        host.update(4*tick,a,InputWindow::Network,gm);
        for (int i=0;i<4;++i) guest.update(tick,b);
        waitUntil([&] {
            host.poll();
            guest.poll();
            host.update(0,a);
            guest.update(0,b);
            assert(host.ready() && guest.ready());
            return host.local().simulationStep==target && guest.local().simulationStep==target;
        });
        const auto& local=(chase?guest:host).local().players[0];
        const auto& remote=(chase?host:guest).remote().players[0];
        assert(local.pos==remote.pos && local.energy==remote.energy);
        assert(local.dash.frame==remote.dash.frame && local.dash.chain==remote.dash.chain);
        assert(local.dash.chase==remote.dash.chase && local.dash.chaseTarget==remote.dash.chaseTarget);
    };
    if (chase) {
        a.controls.stroke=Shot::Drop;
        b.guard=Guard::Left;
        for (int i=0;i<12 && !host.local().contacts;++i) render();
        const auto& receiver=guest.local();
        const auto& p=receiver.players[0];
        assert(receiver.hud.phase==Phase::Rally && receiver.hud.receiver==0);
        // Make space behind the service line to exercise the run after
        // the lunge. Both peers see the host's half-speed short serve.
        b.controls={.direction={0,-1},.dash=true,.dashAxis=-1.f};
        for (int i=0;i<15;++i) render();
        assert(!p.dash.active() && p.dash.high && receiver.hud.shuttleRate==.5f);
        b.controls={.direction={0,1},.dash=true,.dashAxis=1.f,.dashHeld=true};
        render();
        b.controls.direction={};
        bool ran=false;
        for (int i=0;i<40 && p.dash.chase!=Chase::Planted;++i) {
            render();
            ran|=p.dash.chase==Chase::Running && !p.dash.active() && p.motion==Motion::Move;
        }
        assert(ran && p.dash.chase==Chase::Planted && p.velocity==glm::vec3{});
        const auto stop=p.pos;
        render();
        assert(p.pos==stop);
        return;
    }
    // The server has no incoming landing marker to shorten the retreat.
    a.controls.stroke=Shot::Clear;
    for (int i=0;i<12 && !host.local().contacts;++i) render();
    assert(host.local().hud.phase==Phase::Rally);
    const auto& player=host.local().players[0];
    const auto start=player.pos.z;
    a.controls.dash=true;
    a.controls.dashAxis=-1.f;
    a.controls.dashHeld=true;
    render();
    assert(!a.controls.dash && !a.controls.dashAxis && a.controls.dashHeld);
    for (int i=1;i<20;++i) render();
    assert(player.dash.active() && player.pos.z>start+1.55f);
    a.controls.dashHeld=false;
    for (int i=0;i<12;++i) render();
    assert(!player.dash.active() && std::abs(player.pos.z-start-3.10f)<.001f);
}

void precisionServeOnline() {
    OnlineMatch host(duelFixture(),true,"",0,engine::net::ListenScope::Loopback);
    OnlineMatch guest(duelFixture(),false,"127.0.0.1",host.port());
    connectPair(host,guest);
    CourtInput a,b;
    const auto& h=host.local();
    const auto& g=guest.local();
    host.local().hud.firstPerson=true;
    const auto batch=[&](int count) {
        const auto goal=h.simulationStep+count;
        host.update(count*tick,a);
        for (int i=0;i<count;++i) guest.update(tick,b);
        waitUntil([&] {
            host.poll(); guest.poll();
            host.update(0,a); guest.update(0,b);
            assert(host.ready() && guest.ready());
            return h.simulationStep==goal && g.simulationStep==goal;
        });
        assert(h.shuttle.pos==guest.remote().shuttle.pos && h.shuttle.vel==guest.remote().shuttle.vel);
        assert(g.shuttle.pos==host.remote().shuttle.pos && g.shuttle.vel==host.remote().shuttle.vel);
        assert(h.hud.firstPerson && !guest.remote().hud.firstPerson && !g.hud.firstPerson);
    };
    const auto initial=h.hud.serveAim;
    a.controls.aimDelta={16.27f,-8.11f};
    a.controls.powerSteps=1.25f;
    batch(4);
    const auto& aim=h.hud.serveAim;
    assert(std::abs(aim.yaw-initial.yaw-.12f*16.25f)<.0001f);
    assert(std::abs(aim.pitch-initial.pitch-.12f*8.125f)<.0001f);
    assert(std::abs(aim.power-initial.power-.0625f)<.0001f);
    assert(a.controls.aimDelta==glm::vec2{} && !a.controls.powerSteps);
    for (int i=0;i<28;++i) batch(4);
    assert(!h.contacts && !g.hud.serveDial() && !g.hud.showAim);
    // Cross a checksum boundary while locked; each peer sees the same
    // last adjustment and exactly one middle press in the four-tick batch.
    a.controls={.swing=Swing{Guard::Neutral,Swing::Button::Precision},
                .aimDelta={-5.75f,aim.pitch/.12f},.powerSteps=3};
    batch(4);
    assert(h.hud.serveLocked && guest.remote().hud.serveLocked && !a.controls.swing);
    assert(h.hud.servePreview==Verdict::Net && h.hud.aim==guest.remote().hud.aim);
    const auto v=precisionVelocity(aim);
    a.controls={.stroke=Shot::Clear,.aimDelta={100,-300},.powerSteps=6};
    for (int i=0;i<4;++i) batch(4);
    batch(2);
    assert(!h.contacts && !g.contacts && h.hud.serveLocked);
    batch(1);
    assert(h.contacts==1 && g.contacts==1 && h.shuttle.vel==v && g.hud.pathNet);
    assert(!h.hud.serveLocked && !h.hud.serveDial() && g.hud.pathNext==1);
    for (int i=0;i<60 && !g.hud.serveDial();++i) batch(4);
    assert(g.points==1 && g.hud.server==0 && g.hud.serveDial() && !h.hud.serveDial());
    assert(g.hud.servePreview==Verdict::In && g.hud.serveAim.yaw>0);
    b.controls={.swing=Swing{Guard::Left,Swing::Button::Precision},.aimDelta={1.25f,-2},.powerSteps=.25f};
    batch(4);
    const auto reply=precisionVelocity(g.hud.serveAim);
    assert(g.hud.serveLocked && host.remote().hud.serveLocked && !h.hud.showAim);
    for (int i=0;i<4;++i) batch(4);
    batch(3);
    assert(g.contacts==2 && g.shuttle.vel==reply && h.hud.receiver==0 && h.hud.showLanding);
}

void playOnline() {
    OnlineMatch host(duelFixture(),true,"",0);
    auto guest=std::make_unique<OnlineMatch>(duelFixture(),false,"127.0.0.1",host.port());
    connectPair(host,*guest);
    CourtInput a,b;
    assert(!a.assisted && !b.assisted);
    b.assisted=true; // The guest returns the opening serve without movement input.
    a.controls.toggleStance=true;
    a.controls.direction={1,0};
    a.guard=Guard::Left;
    a.assisted=false;
    host.update(.5f*tick,a);
    assert(a.controls.toggleStance); // Still waiting for the first tick.
    host.update(3.75f*tick,a);
    assert(!a.controls.toggleStance && a.controls.direction==glm::vec2(1,0));
    assert(a.guard==Guard::Left && !a.assisted && !host.local().simulationStep);
    guest->update(4*tick,b);
    waitUntil([&] {
        host.poll();
        guest->poll();
        host.update(0,a);
        guest->update(0,b);
        return host.local().simulationStep==4 && guest->local().simulationStep==4;
    });
    // Four ticks in one batch must not apply the stance toggle four times.
    assert(host.local().hud.highStance && guest->remote().hud.highStance);
    assert(!guest->remote().hud.assisted && guest->remote().hud.guard==Guard::Left);
    assert(host.remote().hud.assisted && guest->local().hud.assisted);

    // The host renders at 30 Hz and the guest at 120 Hz. Let the real
    // sockets deliver at their own pace, including across digest boundaries.
    const auto render=[&] {
        host.poll();
        host.update(4*tick,a);
        for (int i=0;i<4;++i) {
            guest->poll();
            guest->update(tick,b);
        }
        assert(host.ready() && guest->ready());
    };
    a={};
    a.controls.stroke=Shot::Clear;
    const auto& h=host.local();
    const auto& g=guest->local();
    waitUntil([&] {
        // Return the opening serve, then win the game on unreturned serves.
        if (g.hud.phase==Phase::Rally && g.contacts==1 && !g.hud.queued)
            b.controls.stroke=Shot::Clear;
        if (g.hud.phase==Phase::Serve && !g.hud.server && !g.hud.queued)
            b.controls.stroke=Shot::Drop;
        render();
        return h.hud.phase==Phase::Finished && g.hud.phase==Phase::Finished;
    });
    assert(h.hud.score[1]==11 && g.hud.score[0]==11 && h.contacts==12 && g.contacts==12);
    assert(h.simulationStep==g.simulationStep && h.hud.winner==1 && g.hud.winner==0);
    host.local().hud.showTrajectory=false;
    host.local().hud.firstPerson=true;
    b.rematch=true;
    waitUntil([&] {
        render();
        return h.hud.phase==Phase::Serve && g.hud.phase==Phase::Serve;
    });
    assert(!b.rematch && !h.points && !g.contacts && h.hud.server==0 && g.hud.server==1);
    assert(!h.hud.showTrajectory && g.hud.showTrajectory);
    assert(h.hud.firstPerson && !g.hud.firstPerson && h.hud.serveDial() && !h.hud.serveLocked);
    guest.reset();
    waitUntil([&] {host.poll(); return host.error()!=nullptr;});
    assert(!host.ready());
}

void hostSpeeds() {
    OnlineMatch host(duelFixture(),true,"",0,engine::net::ListenScope::Loopback);
    OnlineMatch guest(duelFixture(),false,"127.0.0.1",host.port());
    connectPair(host,guest);
    CourtInput a,b;
    MatchSpeed gm;
    gm.adjust(-20,20);
    assert(gm.gameRate()==.25f && gm.shuttleRate()==2.f);
    const auto run=[&](float frame,unsigned steps) {
        const auto goal=host.local().simulationStep+steps;
        const auto update=[&](float dt) {
            host.poll();
            host.update(dt,a,InputWindow::Network,gm);
            guest.poll();
            guest.update(dt,b,InputWindow::Network,{8,1}); // Guest cannot override.
            assert(host.ready() && guest.ready());
        };
        update(frame);
        waitUntil([&] {
            update(0);
            return host.local().simulationStep==goal && guest.local().simulationStep==goal;
        });
    };
    run(tick,1);
    assert(host.rates().pack()==gm.pack() && guest.rates().pack()==gm.pack());
    a.controls.toggleStance=true;
    for (int i=0;i<130;++i) run(4*tick,1);
    assert(host.local().hud.highStance && guest.remote().hud.highStance);
    assert(host.local().hud.shuttleRate==2 && guest.local().hud.shuttleRate==2);
    gm={8,2};
    run(4*tick,1);
    for (int i=0;i<70;++i) run(tick,2);
    assert(host.rates().pack()==gm.pack() && guest.rates().pack()==gm.pack());
}

void stableLocalCadence() {
    struct Ready {
        enum : unsigned { maxLead=24 };
        unsigned capacity() const { return maxLead; }
        int remoteLead() const { return 1; }
    } session;
    OnlineClock clock;
    constexpr auto active=InputWindow::Foreground;
    for (int i=0;i<120;++i) {
        const auto batch=clock.plan(session,(i%2 ? 1.06f : .94f)*tick,tick,active);
        assert(batch.play==1 && batch.send==1);
        clock.finish(active,tick,batch.play,batch.play);
    }
    // A consistently slow renderer must still account for real elapsed time.
    unsigned total=0;
    for (int i=0;i<120;++i) {
        const auto batch=clock.plan(session,1.1f*tick,tick,active);
        clock.finish(active,tick,batch.play,batch.play);
        total+=batch.play;
    }
    assert(total==132);
    for (int level=1;level<=8;++level) {
        OnlineClock paced;
        unsigned steps=0;
        for (int i=0;i<120;++i) {
            const auto batch=paced.plan(session,tick,tick,active,.25f*level);
            paced.finish(active,tick,batch.play,batch.play);
            steps+=batch.play;
        }
        assert(steps==30*level);
    }
    // The background renderer misses one deadline and then sends two ticks.
    // Spreading them over two renders breaks the repeating 0/2 pattern.
    clock.finish(active,tick,clock.plan(session,tick,tick,active).play,0);
    for (int i=0;i<10;++i) {
        const auto batch=clock.plan(session,tick,tick,active);
        assert(batch.play==1);
        clock.finish(active,tick,batch.play,1);
    }
}

void localWindowPacing() {
    OnlineMatch host(duelFixture(),true,"",0,engine::net::ListenScope::Loopback);
    OnlineMatch guest(duelFixture(),false,"127.0.0.1",host.port());
    connectPair(host,guest);
    CourtInput a,b;
    constexpr auto active=InputWindow::Foreground, idle=InputWindow::Background;
    // A blocked renderer must not send a full 200 ms queue of stale inputs.
    for (int frame=0;frame<60;++frame) host.update(tick,a,active);
    a.controls.toggleStance=true;
    host.update(tick,a,active);
    assert(a.controls.toggleStance && !host.local().simulationStep);
    waitUntil([&] {
        guest.poll();
        guest.update(2*tick,b,idle);
        host.poll();
        host.update(tick,a,active);
        assert(host.ready() && guest.ready());
        return host.local().hud.highStance;
    });
    assert(!a.controls.toggleStance && host.local().simulationStep<=6);

    // Swap the input owner. The new foreground player must get past the
    // neutral reserve promptly, with exactly one edge applied on each peer.
    const auto before=guest.local().simulationStep;
    b.controls.toggleStance=true;
    waitUntil([&] {
        host.poll();
        host.update(2*tick,a,idle);
        guest.poll();
        guest.update(tick,b,active);
        assert(host.ready() && guest.ready());
        return guest.local().hud.highStance && host.remote().hud.highStance;
    });
    assert(!b.controls.toggleStance && guest.local().simulationStep-before<=8);
    assert(host.local().hud.highStance && guest.remote().hud.highStance);
}

void rejectIncompatibleGame() {
    auto profiles=duelFixture();
    OnlineMatch host(profiles,true,"",0);
    profiles[0][int(Motion::Serve)].center.x+=.1f;
    OnlineMatch guest(profiles,false,"127.0.0.1",host.port());
    waitUntil([&] {
        host.poll();
        guest.poll();
        assert(!host.ready() && !guest.ready());
        return host.error() && guest.error();
    });
}

void detectDivergence() {
    OnlineMatch host(duelFixture(),true,"",0);
    OnlineMatch guest(duelFixture(),false,"127.0.0.1",host.port());
    connectPair(host,guest);
    ++guest.local().hud.score[0]; // Simulate a state change outside the input stream.
    CourtInput idle;
    waitUntil([&] {
        host.poll();
        guest.poll();
        host.update(4*tick,idle);
        guest.update(4*tick,idle);
        return host.error() && guest.error();
    });
    assert(host.local().simulationStep>=120 && guest.local().simulationStep>=120);
    assert(!host.ready() && !guest.ready());
}

void recoverAfterStall() {
    OnlineMatch host(duelFixture(),true,"",0);
    OnlineMatch guest(duelFixture(),false,"127.0.0.1",host.port());
    connectPair(host,guest);
    CourtInput a,b;
    // A temporary stall on the guest must not leave the host playing with
    // 200 ms of queued commands for the rest of the match.
    for (int i=0;i<12;++i) host.update(2*tick,a);
    const auto render=[&] {
        guest.poll();
        guest.update(2*tick,b);
        host.poll();
        host.update(2*tick,a);
        assert(host.ready() && guest.ready());
    };
    for (int i=0;i<45;++i) render();
    const auto before=host.local().simulationStep;
    a.controls.toggleStance=true;
    waitUntil([&] {
        render();
        return host.local().hud.highStance;
    });
    assert(host.local().simulationStep-before<=8);
}

} // namespace

int main() {
    wireFormat();
    heldDash(false);
    heldDash(true);
    precisionServeOnline();
    playOnline();
    hostSpeeds();
    stableLocalCadence();
    localWindowPacing();
    rejectIncompatibleGame();
    detectDivergence();
    recoverAfterStall();
    std::puts("Badminton online tests passed.");
}

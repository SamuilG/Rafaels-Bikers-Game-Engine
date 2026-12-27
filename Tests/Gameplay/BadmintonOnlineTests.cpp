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

void heldRetreat() {
    OnlineMatch host(duelFixture(),true,"",0);
    OnlineMatch guest(duelFixture(),false,"127.0.0.1",host.port());
    connectPair(host,guest);
    CourtInput a,b;
    a.assisted=false;
    // Batch each host render as four ticks. Drain both sides to the same
    // simulation tick before comparing the actual retreat on the court.
    const auto render=[&] {
        const auto target=host.local().simulationStep+4;
        host.update(4*tick,a);
        for (int i=0;i<4;++i) guest.update(tick,b);
        waitUntil([&] {
            host.poll();
            guest.poll();
            host.update(0,a);
            guest.update(0,b);
            assert(host.ready() && guest.ready());
            return host.local().simulationStep==target && guest.local().simulationStep==target;
        });
        const auto& local=host.local().players[0];
        const auto& remote=guest.remote().players[0];
        assert(local.pos==remote.pos && local.energy==remote.energy);
        assert(local.dash.frame==remote.dash.frame && local.dash.chain==remote.dash.chain);
    };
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
    b.rematch=true;
    waitUntil([&] {
        render();
        return h.hud.phase==Phase::Serve && g.hud.phase==Phase::Serve;
    });
    assert(!b.rematch && !h.points && !g.contacts && h.hud.server==0 && g.hud.server==1);
    assert(!h.hud.showTrajectory && g.hud.showTrajectory);
    guest.reset();
    waitUntil([&] {host.poll(); return host.error()!=nullptr;});
    assert(!host.ready());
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
    heldRetreat();
    playOnline();
    rejectIncompatibleGame();
    detectDivergence();
    recoverAfterStall();
    std::puts("Badminton online tests passed.");
}

#include "BadmintonDuelFixture.hpp"
#include "Projects/Badminton/OnlineMatch.hpp"
#include "Projects/Badminton/RacketOnline.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using namespace badminton::racket;
using badminton::Guard;
constexpr float dt=1.f/hz;

void wireFormat() {
    Input decoded;
    for (auto guard:{Guard::Up,Guard::Left,Guard::Right}) {
        for (int n=0;n<=int(Move::Cancel);++n) {
            const Input input{{-.625f,1},guard,Move(n),n%2!=0,n%3!=0,n%5!=0};
            const auto bytes=RacketOnline::encode(input);
            assert(RacketOnline::decode(bytes,decoded) && RacketOnline::encode(decoded)==bytes);
            assert(glm::distance(decoded.direction,input.direction)<.00005f);
            assert(decoded.action==input.action && decoded.guard==guard && decoded.rematch==input.rematch);
            assert(decoded.free==input.free && decoded.sprint==input.sprint);
        }
    }
    assert(!RacketOnline::decode(RacketOnline::encode({.action=Move::Recoil}),decoded));
    assert(!RacketOnline::decode(RacketOnline::encode({.guard=Guard::Neutral}),decoded));
    auto bad=RacketOnline::encode({});
    bad[4]|=128;
    assert(!RacketOnline::decode(bad,decoded));
    bad=RacketOnline::encode({});
    bad[5]=4;
    assert(!RacketOnline::decode(bad,decoded));
    bad=RacketOnline::encode({});
    bad[6]=0x45; // No shuttle in Racket Clash.
    assert(!RacketOnline::decode(bad,decoded));
    bad=RacketOnline::encode({});
    bad[0]=bad[1]=255;
    assert(!RacketOnline::decode(bad,decoded));
}

template<class Poll>
void waitUntil(Poll poll) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (!poll()) {
        if (std::chrono::steady_clock::now()>=deadline)
            throw std::runtime_error("Timed out waiting for racket loopback.");
        std::this_thread::yield();
    }
}

void connectPair(RacketOnline& a,RacketOnline& b) {
    waitUntil([&] {
        a.poll();
        b.poll();
        assert(!a.error() && !b.error());
        return a.ready() && b.ready();
    });
    assert(a.side()==0 && b.side()==1);
}

void playOnline() {
    RacketOnline host(true,"",0,engine::net::ListenScope::Loopback);
    assert(host.port()!=0);
    auto guest=std::make_unique<RacketOnline>(false,"127.0.0.1",host.port());
    connectPair(host,*guest);
    auto& h=host.match();
    auto& g=guest->match();
    // Send a single attack edge across an incomplete frame, then four steps.
    // The guest waits, so no local prediction can move the host yet.
    h.stage=g.stage=Stage::Fight;
    h.players[0].pos.z=g.players[0].pos.z=.70f;
    h.players[1].pos.z=g.players[1].pos.z=-.70f;
    Input a{{0,1},Guard::Left,Move::Drive},b{{1,0},Guard::Right};
    assert(host.update(.5f*dt,a)==0 && a.action==Move::Drive);
    assert(host.update(3.75f*dt,a)==0 && a.action==Move::Ready);
    assert(a.guard==Guard::Left && a.direction.y==1);
    const auto before=h.clock;
    guest->update(4*dt,b);
    waitUntil([&] {
        host.poll();
        guest->poll();
        host.update(0,a);
        guest->update(0,b);
        return h.clock==before+4 && g.clock==before+4;
    });
    assert(h.digest()==g.digest() && g.players[0].move==Move::Drive);
    assert(h.players[1].guard==Guard::Right);

    // One player renders at 30 Hz, the other at 120 Hz. Cross a few checksum
    // intervals, then let the clock award the match to the guest.
    h.score[1]=g.score[1]=wins-1;
    h.players[0].hp=g.players[0].hp=1;
    h.timeLeft=g.timeLeft=3*hz;
    a={};
    b={};
    const auto render=[&] {
        host.poll();
        host.update(4*dt,a);
        for (int i=0;i<4;++i) {
            guest->poll();
            guest->update(dt,b);
        }
        assert(host.ready() && guest->ready());
    };
    waitUntil([&] {
        render();
        return h.stage==Stage::Finished && g.stage==Stage::Finished;
    });
    assert(h.players[1].hp==100-spec(Move::Drive).damage && h.players[1].hp==g.players[1].hp);
    assert(h.winner==1 && g.winner==1 && h.score[1]==wins && g.score[1]==wins);
    b.rematch=true;
    waitUntil([&] {
        render();
        return h.stage==Stage::Countdown && g.stage==Stage::Countdown;
    });
    assert(!b.rematch && !h.score[1] && !g.score[1]);
    guest.reset();
    waitUntil([&] {host.poll(); return host.error()!=nullptr;});
    assert(!host.ready());
}

void retainInputDuringStall() {
    RacketOnline host(true,"",0);
    RacketOnline guest(false,"127.0.0.1",host.port());
    connectPair(host,guest);
    host.match().stage=guest.match().stage=Stage::Fight;
    Input a,b;
    for (int i=0;i<12;++i) host.update(2*dt,a);
    a.action=Move::Slip;
    host.update(dt,a);
    assert(a.action==Move::Slip && !host.match().clock);
    waitUntil([&] {
        host.poll();
        guest.poll();
        host.update(2*dt,a);
        guest.update(2*dt,b);
        assert(host.ready() && guest.ready());
        return guest.match().players[0].move==Move::Slip;
    });
    assert(a.action==Move::Ready && guest.match().players[1].move==Move::Ready);
}

void hostSpeed() {
    RacketOnline host(true,"",0,engine::net::ListenScope::Loopback);
    RacketOnline guest(false,"127.0.0.1",host.port());
    connectPair(host,guest);
    Input a,b;
    for (int frame=0;frame<140;++frame) {
        const auto target=host.match().clock+1;
        const float seconds=frame?dt*2:dt;
        const auto update=[&](float elapsed) {
            host.poll();
            guest.poll();
            host.update(elapsed,a,badminton::InputWindow::Network,{2,8});
            guest.update(elapsed,b,badminton::InputWindow::Network,{8,4});
            assert(host.ready() && guest.ready());
        };
        update(seconds);
        waitUntil([&] {
            update(0);
            return host.match().clock==target && guest.match().clock==target;
        });
        assert(host.rates().gameRate()==.5f && guest.rates().gameRate()==.5f);
        assert(host.rates().shuttleRate()==1.f && host.match().digest()==guest.match().digest());
    }
}

void localWindows() {
    using badminton::InputWindow;
    RacketOnline host(true,"",0,engine::net::ListenScope::Loopback);
    RacketOnline guest(false,"127.0.0.1",host.port());
    connectPair(host,guest);
    host.match().stage=guest.match().stage=Stage::Fight;
    Input a,b;
    constexpr auto idle=InputWindow::Background, active=InputWindow::Foreground;
    // Switching to the editor should never let two idle peers run ahead.
    for (int i=0;i<20;++i) {
        host.poll();
        guest.poll();
        assert(host.update(0,a,idle)==0 && guest.update(0,b,idle)==0);
    }
    assert(host.match().clock==0 && guest.match().clock==0);
    for (int frame=0;frame<80;++frame) {
        const auto target=(frame+1)*2;
        host.poll();
        guest.poll();
        host.update(2*dt,a,idle);
        guest.update(2*dt,b,idle);
        waitUntil([&] {
            host.poll();
            guest.poll();
            host.update(0,a,idle);
            guest.update(0,b,idle);
            assert(host.ready() && guest.ready());
            return host.match().clock==target && guest.match().clock==target;
        });
        assert(host.match().digest()==guest.match().digest());
    }
    const auto before=host.match().clock;
    a.action=Move::Slip;
    waitUntil([&] {
        host.poll();
        host.update(dt,a,active);
        guest.poll();
        guest.update(2*dt,b,idle);
        assert(host.ready() && guest.ready());
        return guest.match().players[0].move==Move::Slip;
    });
    assert(host.match().clock-before<=8 && a.action==Move::Ready);
}

void mirroredExchange() {
    RacketOnline host(true,"",0),guest(false,"127.0.0.1",host.port());
    connectPair(host,guest);
    auto& h=host.match();
    auto& g=guest.match();
    for (auto* m:{&h,&g}) {
        m->stage=Stage::Fight;
        m->players[0].pos.z=.63f;
        m->players[1].pos.z=-.63f;
    }
    // Drive an entire exchange through the sockets. No peer predicts
    // commands for the other or resubmits edges on redraw.
    const auto tick=[&](Input a,Input b) {
        const auto goal=h.clock+1;
        host.update(dt,a);
        guest.update(dt,b);
        waitUntil([&] {
            host.poll();
            guest.poll();
            host.update(0,a);
            guest.update(0,b);
            assert(!host.error() && !guest.error());
            return h.clock==goal && g.clock==goal;
        });
        assert(h.digest()==g.digest() && h.event==g.event && h.source==g.source);
        for (int i=0;i<2;++i)
            assert(h.display(i).move==g.display(i).move && h.display(i).age==g.display(i).age);
    };
    const auto wait=[&](int frames){while (frames-- > 0) tick({},{});};
    tick({.guard=Guard::Left,.action=Move::Drive},{});
    wait(spec(Move::Drive).hit-12);
    tick({},{.guard=Guard::Right,.action=Move::Drive});
    wait(11);
    assert(h.event==Event::Parry && g.source==1 && g.players[1].charge==2);
    wait(h.stop+h.players[0].duration());
    tick({},{.action=Move::Grip});
    wait(spec(Move::Grip).hit);
    assert(g.event==Event::Grab && h.players[0].counterable());
    tick({},{.direction={1,0},.action=Move::Grip});
    wait(h.stop+techTicks-1);
    tick({.action=Move::Grip},{});
    assert(g.event==Event::Tech && g.source==0);
    wait(h.stop+hz);
    tick({.direction={-.61f,.74f},.free=true,.sprint=true},{.action=Move::Sweep});
    assert(g.players[0].free && g.players[0].sprinting && h.players[1].move==Move::Sweep);
    wait(hz);
}

void rejectSingles() {
    badminton::OnlineMatch host(badminton::duelFixture(),true,"",0);
    RacketOnline guest(false,"127.0.0.1",host.port());
    waitUntil([&] {
        host.poll();
        guest.poll();
        assert(!host.ready() && !guest.ready());
        return host.error() && guest.error();
    });
}

void detectDivergence() {
    RacketOnline host(true,"",0);
    RacketOnline guest(false,"127.0.0.1",host.port());
    connectPair(host,guest);
    ++guest.match().score[0];
    Input a,b;
    waitUntil([&] {
        host.poll();
        guest.poll();
        host.update(4*dt,a);
        guest.update(4*dt,b);
        return host.error() && guest.error();
    });
    assert(!host.ready() && !guest.ready());
}
} // namespace

int main() {
    wireFormat();
    playOnline();
    mirroredExchange();
    retainInputDuringStall();
    hostSpeed();
    localWindows();
    rejectSingles();
    detectDivergence();
    std::puts("Badminton racket online tests passed.");
}

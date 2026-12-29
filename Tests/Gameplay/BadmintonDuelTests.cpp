#include "BadmintonDuelFixture.hpp"
#include "Projects/Badminton/Duel.hpp"
#include <cassert>
#include <cstdio>

using namespace badminton;

namespace {

void mirrored(glm::vec3 a, glm::vec3 b) {
    assert(glm::distance(a,glm::vec3(-b.x,b.y,-b.z))<.00001f);
}

// Check both views at every tick, including contact, point and serve changes.
void advance(Duel& duel, Controls host={}, Controls guest={},float speed=1.f) {
    duel.step(host,guest,speed);
    const auto& a=duel.view(0);
    const auto& b=duel.view(1);
    assert(a.hud.online && b.hud.online && a.hud.host && !b.hud.host);
    assert(a.simulationStep==b.simulationStep && a.hud.phase==b.hud.phase);
    assert(a.contacts==b.contacts && a.points==b.points && a.hud.rally==b.hud.rally);
    assert(a.hud.server==1-b.hud.server && a.hud.receiver==1-b.hud.receiver);
    assert(a.hud.verdict==b.hud.verdict);
    if (a.hud.phase==Phase::Point || a.hud.phase==Phase::Finished)
        assert(a.hud.winner==1-b.hud.winner);
    if (a.contacts) assert(a.lastHitter==1-b.lastHitter && a.lastShot==b.lastShot);
    mirrored(a.shuttle.pos,b.shuttle.pos);
    mirrored(a.shuttle.vel,b.shuttle.vel);
    mirrored(a.hud.shuttle,b.hud.shuttle);
    assert(a.hud.flightScale==b.hud.flightScale);
    if (a.hud.phase==Phase::Rally) {
        assert(a.hud.pathNext==b.hud.pathNext && a.hud.pathNext>0);
        assert(a.hud.trajectory.size()==b.hud.trajectory.size());
        mirrored(a.hud.trajectory.at(a.hud.pathNext-1),b.hud.trajectory.at(b.hud.pathNext-1));
        mirrored(a.hud.trajectory.back(),b.hud.trajectory.back());
    }
    for (int i=0;i<2;++i) {
        assert(a.hud.score[i]==b.hud.score[1-i]);
        const auto& p=a.players[i];
        const auto& q=b.players[1-i];
        mirrored(p.pos,q.pos);
        mirrored(p.velocity,q.velocity);
        assert(p.energy==q.energy && p.motion==q.motion && p.elapsed==q.elapsed && p.rate==q.rate);
    }
}

void liveShuttleSpeed() {
    Duel duel(duelFixture());
    const auto& host=duel.view(0);
    const auto& guest=duel.view(1);
    advance(duel,{.stroke=Shot::Clear});
    for (int i=0;i<60 && !host.contacts;++i) advance(duel);
    assert(host.hud.phase==Phase::Rally);
    const glm::vec3 landing=host.hud.trajectory.back();
    for (float multiplier:{.25f,2.f,.5f,1.f}) {
        Flight expected=host.shuttle;
        for (int i=0;i<7;++i) {
            assert(step(expected,tick*multiplier)==Impact::None);
            advance(duel,{},{},multiplier);
            assert(host.hud.flightScale==multiplier && guest.hud.shuttleRate==multiplier);
            assert(glm::distance(expected.pos,host.shuttle.pos)<.0001f);
            assert(glm::distance(host.hud.trajectory.back(),landing)<.002f);
            assert(glm::distance(host.hud.trajectory[host.hud.pathNext-1],host.shuttle.pos)<.001f);
        }
    }
    assert(guest.hud.phase==Phase::Rally && host.contacts==1);
}

void manualServeAndMovement() {
    Duel duel(duelFixture());
    const auto& host=duel.view(0);
    const auto& guest=duel.view(1);
    // Only the server can launch a shuttle. Wait past the CPU's serve delay.
    advance(duel,{}, {.stroke=Shot::Clear,.toggleStance=true});
    advance(duel,{}, {.swing=Swing{Guard::Right,false}});
    assert(guest.hud.swinging && guest.players[0].striking() && !host.players[0].striking());
    for (int i=0;i<300;++i) advance(duel);
    assert(host.hud.server==0 && host.hud.phase==Phase::Serve && !host.contacts);
    assert(guest.hud.stanceBlend==1 && host.hud.stanceBlend==0);
    advance(duel,{.stroke=Shot::Clear});
    for (int i=0;i<40 && !host.contacts;++i) advance(duel);
    assert(host.contacts==1 && host.lastShot==Shot::LongServe);
    const float x=host.players[0].pos.x;
    const float z=guest.players[0].pos.z;
    advance(duel,{.direction={1,0}}, {.direction={0,1},.dash=true});
    for (int i=0;i<28;++i) advance(duel,{.direction={1,0}});
    assert(host.players[0].pos.x>x+.5f && guest.players[0].pos.z<z-.5f);
    assert(guest.players[0].dash.active() && !host.players[0].dash.active());
    for (int i=0;i<400 && !host.points;++i) advance(duel);
    assert(host.contacts==1 && host.points==1 && host.hud.winner==0);
}

void guestMouseReturn() {
    Duel duel(duelFixture());
    // Both receivers rely on automatic positioning while waiting for the cue.
    duel.view(0).hud.assisted=duel.view(1).hud.assisted=true;
    auto& guest=duel.view(1);
    guest.hud.guard=Guard::Up;
    advance(duel,{.stroke=Shot::Clear});
    const auto& cue=guest.hud.beats[int(Guard::Up)];
    for (int i=0;i<400 && !cue.ready;++i) advance(duel);
    assert(cue.ready && guest.hud.receiver==0);
    advance(duel,{}, {.swing=Swing{Guard::Up,true}});
    for (int i=0;i<40 && !guest.contact;++i) advance(duel);
    assert(guest.contact && guest.hud.peakHit && guest.lastShot==Shot::Clear);
    assert(guest.contacts==2 && guest.lastHitter==0 && duel.view(0).hud.showLanding);
    // The host receives this clear. Focus is local, the slowed flight is shared.
    auto& host=duel.view(0);
    for (int i=0;i<400 && !host.hud.beats[int(Guard::Up)].ready;++i) advance(duel);
    assert(host.hud.beats[int(Guard::Up)].ready);
    advance(duel,{.toggleFocus=true});
    assert(host.hud.focused && !guest.hud.focused);
    bool slowed=false;
    for (int i=0;i<240 && !host.points;++i) {
        advance(duel);
        if (host.hud.flightScale<1) slowed=true;
    }
    assert(slowed && !host.hud.focused && guest.hud.score[0]==1);
}

void rallyAndFinish() {
    Duel duel(duelFixture());
    duel.view(0).hud.assisted=duel.view(1).hud.assisted=true;
    const auto& host=duel.view(0);
    const auto& guest=duel.view(1);
    advance(duel,{.stroke=Shot::Clear});
    // Three keyboard returns, then the host deliberately lets the ball fall.
    for (int i=0;i<1600 && !host.points;++i) {
        Controls c[2];
        const int receiver=host.hud.receiver;
        const auto& h=duel.view(receiver).hud;
        if (host.contacts<4 && h.phase==Phase::Rally && !h.queued && h.timeToHit>0 && h.timeToHit<.37f)
            c[receiver].stroke=Shot::Clear;
        advance(duel,c[0],c[1]);
    }
    assert(guest.contacts==4 && guest.hud.score[0]==1 && guest.hud.server==0);
    for (int i=0;i<500;++i) advance(duel);
    assert(guest.hud.phase==Phase::Serve && guest.contacts==4);
    assert(guest.players[0].pos.x<0); // Odd score serves from the left.
    for (int i=0;i<6000 && guest.hud.phase!=Phase::Finished;++i) {
        Controls c;
        if (guest.hud.phase==Phase::Serve && !guest.hud.queued) c.stroke=Shot::Drop;
        advance(duel,{},c);
    }
    assert(guest.hud.phase==Phase::Finished && guest.hud.winner==0);
    assert(guest.hud.score[0]==11 && guest.hud.score[1]==0 && guest.contacts==14);
    advance(duel,{.stroke=Shot::Clear},{.stroke=Shot::Clear});
    assert(host.hud.phase==Phase::Finished && host.points==11 && host.contacts==14);
}

} // namespace

int main() {
    liveShuttleSpeed();
    manualServeAndMovement();
    guestMouseReturn();
    rallyAndFinish();
    std::puts("Badminton duel tests passed.");
}

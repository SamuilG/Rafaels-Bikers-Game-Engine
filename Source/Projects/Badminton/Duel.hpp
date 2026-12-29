#pragma once

#include "Match.hpp"

namespace badminton {

// Each human uses the near-court controls, clip measurements and aim math.
// Only the server (then the receiver) advances the shuttle and judges contacts.
// Both peers run these same two views in host/guest order.
class Duel {
    Match sides[2];

    static glm::vec3 opposite(glm::vec3 v) { return {-v.x,v.y,-v.z}; }

    static void mirrorAthlete(Match& dst,const Match& src) {
        auto& opponent=dst.players[1];
        opponent=src.players[0];
        opponent.pos=opposite(opponent.pos);
        opponent.velocity=opposite(opponent.velocity);
        opponent.dash.start=opposite(opponent.dash.start);
        opponent.dash.end=opposite(opponent.dash.end);
        opponent.dash.chaseTarget=opposite(opponent.dash.chaseTarget);
    }

    static void mirrorShuttle(Match& dst,const Match& src) {
        dst.shuttle={opposite(src.shuttle.pos),opposite(src.shuttle.vel)};
        dst.hud.shuttle=dst.shuttle.pos;
        dst.spin={opposite(src.spin.incoming),opposite(src.spin.outgoing),src.spin.side,src.spin.elapsed};
    }

    static void mirrorForecast(Match& dst,const Match& src) {
        auto& out=dst.hud;
        const auto& in=src.hud;
        out.trajectory.resize(in.trajectory.size());
        std::transform(in.trajectory.begin(),in.trajectory.end(),out.trajectory.begin(),opposite);
        out.landing=opposite(in.landing);
        out.pathNet=in.pathNet;
    }

    void ready() {
        for (auto& m:sides) m.ready();
        const int server=sides[0].hud.server;
        mirrorShuttle(sides[1-server],sides[server]);
    }

    void play(int active,const Controls* input,bool rateChanged) {
        auto& ball=sides[active];
        auto& other=sides[1-active];
        const bool serving=ball.hud.phase==Phase::Serve;
        if (serving) {
            ball.serve(input[active]);
            auto& waiting=other.players[0];
            if (!waiting.striking()) waiting.energy=std::min(1.f,waiting.energy+tick*.105f);
        } else {
            other.recover(input[1-active]);
            ball.rally(input[active]);
        }
        mirrorShuttle(other,ball);
        if (ball.points!=other.points) {
            other.exitFocus();
            other.clearPath();
            other.settle(1-ball.hud.winner,ball.hud.verdict);
        } else if (ball.contacts!=other.contacts) {
            other.clearSelection();
            other.beginFlight(1,ball.lastShot);
            mirrorForecast(ball,other);
            ball.hud.pathNext=other.hud.pathNext;
        } else if (!serving) {
            // A change to focus/jump resamples the receiver's remaining flight.
            if (rateChanged || input[active].toggleFocus || input[active].space)
                mirrorForecast(other,ball);
            other.hud.pathNext=ball.hud.pathNext;
            other.hud.flightScale=ball.hud.flightScale;
        }
    }

public:
    explicit Duel(const Profiles& rig) : sides{Match(rig),Match(rig)} {
        for (int i=0;i<2;++i) {
            auto& h=sides[i].hud;
            h.online=true;
            h.host=i==0;
            h.server=i;
        }
        ready();
        for (int i=0;i<2;++i) mirrorAthlete(sides[i],sides[1-i]);
    }

    Match& view(int i) { return sides[i]; }
    const Match& view(int i) const { return sides[i]; }

    void step(Controls host,Controls guest,float shuttleRate=1.f) {
        const auto& h=sides[0].hud;
        if (h.phase==Phase::Finished) return;
        Controls input[]{host,guest};
        const bool rateChanged=shuttleRate!=h.shuttleRate;
        for (int i=0;i<2;++i) sides[i].beginFrame(input[i],shuttleRate);
        if (h.phase==Phase::Point) {
            if (sides[0].clock>=1.55f) ready();
        } else play(h.phase==Phase::Serve ? h.server : h.receiver,input,rateChanged);
        for (int i=0;i<2;++i) sides[i].endFrame(input[i]);
        for (int i=0;i<2;++i) mirrorAthlete(sides[i],sides[1-i]);
    }
};

} // namespace badminton

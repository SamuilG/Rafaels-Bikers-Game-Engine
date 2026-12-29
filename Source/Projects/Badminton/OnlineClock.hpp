#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace badminton {

// Only 2P knows the other window has exclusive use of the input devices.
// A regular network game never reserves commands for an inactive player.
enum class InputWindow { Network, Foreground, Background };

// Absolute quarter-speed settings are repeated on held inputs. A batched
// frame, rematch or window handoff must never apply an adjustment twice.
struct MatchSpeed {
    int game=4, shuttle=4;

    float gameRate() const { return game*.25f; }
    float shuttleRate() const { return shuttle*.25f; }
    void adjust(int gameDelta,int shuttleDelta) {
        game=std::clamp(game+gameDelta,1,8);
        shuttle=std::clamp(shuttle+shuttleDelta,1,8);
    }
    std::uint8_t pack() const { return std::uint8_t((game<<4)|shuttle); }
    static MatchSpeed unpack(std::uint8_t v) { return {v>>4,v&15}; }
    bool valid(bool singles) const {
        return game>=1 && game<=8 && (singles ? shuttle>=1 && shuttle<=8 : shuttle==4);
    }
};

class OnlineClock {
    float accumulator=0;
public:
    struct Batch { unsigned send, play; };

    template<class Session>
    Batch plan(const Session& session,float dt,float tick,InputWindow window,float speed=1.f) {
        if (std::isfinite(dt)) accumulator+=std::clamp(dt,0.f,.1f)*speed;
        const unsigned capacity=session.capacity();
        if (window==InputWindow::Network) {
            unsigned count=std::min(capacity,unsigned(std::max(0.f,accumulator)/tick));
            accumulator=std::clamp(accumulator-count*tick,0.f,tick);
            // The normal LAN session catches up one extra tick per render.
            if (count && count<capacity && session.remoteLead()>int(count)+2) ++count;
            return {count,Session::maxLead};
        }

        // The simulation step stays fixed. Size the neutral reserve in real
        // time so slow motion does not multiply the cost of changing focus.
        // Reuse queued ticks on a focus change. Never predict a button edge.
        const bool background=window==InputWindow::Background;
        // Small timer jitter at 120 Hz would otherwise alternate zero and
        // two steps. Keep the normal cadence within 3/4 tick of wall time
        // and carry the signed remainder so sustained drift still corrects.
        const float cadence=(background?2.f:1.f)*speed;
        const float elapsed=accumulator/tick;
        const unsigned play=dt>.5f*tick && cadence==std::floor(cadence) && std::abs(elapsed-cadence)<.75f
            ? unsigned(cadence) : unsigned(std::clamp(std::round(elapsed),0.f,6.f));
        const unsigned target=play+(background?unsigned(std::ceil(3*speed)):0u);
        const unsigned queued=Session::maxLead-capacity;
        const int lead=int(std::ceil((background?4:2)*speed));
        const unsigned room=unsigned(std::max(0,session.remoteLead()+lead));
        const unsigned send=queued<target ? std::min({capacity,room,target-queued}) : 0;
        return {send,play};
    }

    void finish(InputWindow window,float tick,unsigned budget,unsigned played) {
        if (window==InputWindow::Network) return;
        // When the foreground runs out of remote inputs, rephase its clock.
        // Chasing that missed deadline forever consumes the entire neutral
        // reserve on every other frame (0,2,0,2). Keep the command itself
        // queued. Only the inactive renderer needs a short catch-up budget.
        const bool foreground=window==InputWindow::Foreground;
        accumulator-=(foreground?budget:played)*tick;
        accumulator=std::clamp(accumulator,-.75f*tick,foreground?.75f*tick:3*tick);
    }
};

} // namespace badminton


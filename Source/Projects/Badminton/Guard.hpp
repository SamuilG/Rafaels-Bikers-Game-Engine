#pragma once
#include "Match.hpp"
#include <string_view>

namespace badminton {

// Read the press edges once per rendered frame. Until the next physics
// tick the first edge can still be in the buffer, including during F3 hold.
inline void bufferMouseSwing(std::optional<Swing>& pending,Guard guard,
                             bool leftPressed,bool rightPressed,bool bothHeld) {
    if (!leftPressed && !rightPressed) return;
    if (leftPressed && rightPressed) pending=Swing{guard,Swing::Button::Both};
    else if (!bothHeld) pending=Swing{guard,rightPressed};
    else if (pending) pending->button=Swing::Button::Both;
    else pending=Swing{guard,Swing::Button::Join};
}

// Relative cursor travel, in window coordinates (+Y down). A completed
// gesture latches the selection. Only unfinished gestures can expire.
class GuardInput {
    glm::vec2 travel{};
    float quiet = 0;
public:
    void reset() { travel={}; quiet=0; }

    Guard sample(glm::vec2 delta, float dt, Guard current) {
        quiet+=dt;
        if (quiet>.10f) reset();
        if (delta==glm::vec2{}) return current;
        quiet=0;
        // Don't make a quick reversal pay back the tail of the last flick.
        if (glm::dot(travel,delta)<0) travel={};
        travel+=delta;
        constexpr float threshold = 14.f;
        if (glm::dot(travel,travel)<threshold*threshold) return current;

        const float x=travel.x, y=travel.y;
        reset();
        const Guard horizontal=x<0 ? Guard::Left : Guard::Right;
        const Guard vertical=y<0 ? Guard::Up : Guard::Neutral;
        // Give the selected sector a little extra width near a diagonal.
        const float bias=current==horizontal ? 1.18f : current==vertical ? .85f : 1.f;
        return std::abs(x)*bias>std::abs(y) ? horizontal : vertical;
    }
};

// Presentation only. The simulation keeps the original motions and clocks.
inline std::string_view guardClip(Motion motion, Guard guard, bool high) {
    struct Clips { const char *low, *high, *moveLow, *moveHigh, *transfer; };
    static constexpr Clips variants[] = {
        {"GuardLowUp",   "GuardHighUp",   "MoveLowUp",   "MoveHighUp",   "SwitchUp"},
        {"GuardLowLeft", "GuardHighLeft", "MoveLowLeft", "MoveHighLeft", "SwitchLeft"},
        {"GuardLowRight","GuardHighRight","MoveLowRight","MoveHighRight","SwitchRight"}
    };
    if (guard!=Guard::Neutral) {
        const auto& clips=variants[int(guard)-1];
        switch (motion) {
        case Motion::ReadyLow:     return clips.low;
        case Motion::ReadyHigh:    return clips.high;
        case Motion::Move:         return high ? clips.moveHigh : clips.moveLow;
        case Motion::SwitchStance: return clips.transfer;
        default: break;
        }
    }
    return motionNames[int(motion)];
}

} // namespace badminton

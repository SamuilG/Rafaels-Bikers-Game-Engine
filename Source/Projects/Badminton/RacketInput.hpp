#pragma once

#include "RacketMatch.hpp"

namespace badminton::racket {

// Accumulate short, slow gestures across renders. Hysteresis around the
// diagonals keeps the guard stationary while the hand recentres.
class StanceSelector {
    glm::vec2 accumulated{};
    float idle=0;
    bool stickActive=false;
public:
    void reset() { *this={}; }
    Guard sample(glm::vec2 delta,glm::vec2 stick,float dt,Guard current) {
        idle+=dt;
        if (idle>.088f || glm::dot(accumulated,delta)<0) accumulated={};
        if (delta!=glm::vec2{}) {
            idle=0;
            accumulated+=delta;
        }
        stickActive=glm::length(stick)>(stickActive?.32f:.50f);
        if (!stickActive && glm::dot(accumulated,accumulated)<64.f) return current;
        const auto d=stickActive?stick:accumulated;
        accumulated={};
        if (d.y>0 && std::abs(d.x)<.68f*d.y) return current;
        const float threshold=current==Guard::Up?.67f:.92f;
        if (-d.y>threshold*std::abs(d.x)) return Guard::Up;
        return d.x<0 ? Guard::Left : Guard::Right;
    }
};

} // namespace badminton::racket

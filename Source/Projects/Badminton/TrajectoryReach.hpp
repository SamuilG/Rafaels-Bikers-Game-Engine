#pragma once

#include "Match.hpp"
#include <algorithm>

namespace badminton::hud_detail {

// Clip in court space before perspective projection. The same player pose
// and three ellipsoids as F6 apply along the entire displayed path.
class TrajectoryReach {
    glm::vec3 player;
    float turn;
    struct Volume { ReachZone zone; Guard direction; };
    std::array<Volume,3> zones{};
    int count=0;
public:
    explicit TrajectoryReach(const HudView& h) : player(h.player), turn(h.playerTurn) {
        // A return starts inside the player's reach. Stop highlighting on
        // the contact frame, as soon as the opponent becomes the receiver.
        if (h.phase!=Phase::Rally || h.receiver!=0) return;
        const auto locked=h.focused ? h.activeGuard() : Guard::Neutral;
        for (auto dir : {Guard::Up,Guard::Left,Guard::Right})
            if (locked==Guard::Neutral || locked==dir)
                zones[count++]={reachZone(dir,h.zoneOffset()),dir};
    }

    // Emit consecutive endpoints and whether the segment ending there is
    // inside. Union overlaps so a dash doesn't acquire a seam between zones.
    void split(glm::vec3 start,glm::vec3 end,const auto& emit,const auto& surface) const {
        if (!count) {
            emit(end,false);
            return;
        }
        const auto a=rotate(start-player,-turn), b=rotate(end-player,-turn);
        std::array<glm::vec2,3> spans;
        int n=0;
        for (int i=0;i<count;++i) {
            // Leave the roots unclipped until we've identified the actual
            // crossings. Endpoints inside the volume are not surface hits.
            float enter=-1,leave=2;
            const auto& [zone,direction]=zones[i];
            if (!zone.intersect(a,b,enter,leave) || leave<0 || enter>1) continue;
            // Half-open segments share a single hit at a sample boundary.
            if (enter>=0 && enter<1) surface(zone,glm::mix(a,b,enter),direction,enter);
            if (leave>=0 && leave<1 && leave!=enter) surface(zone,glm::mix(a,b,leave),direction,leave);
            enter=std::max(0.f,enter);
            leave=std::min(1.f,leave);
            if (leave>enter) spans[n++]={enter,leave};
        }
        std::sort(spans.begin(),spans.begin()+n,[](auto x,auto y){return x.x<y.x;});
        float t=0;
        for (int i=0;i<n;++i) {
            const float lo=spans[i].x;
            float hi=spans[i].y;
            while (i+1<n && spans[i+1].x<=hi) hi=std::max(hi,spans[++i].y);
            if (lo>t) emit(glm::mix(start,end,lo),false);
            emit(glm::mix(start,end,hi),true);
            t=hi;
        }
        if (t<1) emit(end,false);
    }
};

// A single scene owns the animation. Both crossings of one volume share
// its reveal, even when a forecast is resampled or becomes flown history.
class ReachMarkers {
    struct Track {
        float age=0, secondary=0;
        bool visible=false;
    };
    std::array<Track,4> tracks{};
    float elapsed=0;
public:
    struct Patch {
        ReachZone zone;
        glm::vec3 hit;
        Guard direction;
        float time, opacity;
    };
    // Measure travel along the mesh in subdivision steps. A branch starts
    // when the wave reaches its junction on a central meridian.
    static constexpr int half=8, spacing=3;
    static constexpr float travel=.48f, blueDelay=.12f, fillDelay=blueDelay+.06f, duration=.82f;
    // Hermite profile with a responsive start, a gentle acceleration and
    // zero terminal speed. Ease the entire path, never individual segments.
    static float sweep(float progress) {
        const float u=std::clamp(progress,0.f,1.f);
        return 1.f-(1.f-u)*(1.f-u)*(1.f+1.22f*u);
    }
    struct Style {
        float span, opacity, pale;
        float whiteFront, blueFront, filmFront;
        struct Stroke { float whiteTip, blueTip, settled; };

        Stroke stroke(int distance) const {
            const float blue=std::clamp(blueFront-distance,0.f,1.f);
            return {std::clamp(whiteFront-distance,0.f,1.f),blue,
                    glm::smoothstep(0.f,4.5f,filmFront-distance)*glm::smoothstep(0.f,1.f,blue)};
        }

        float fill(int x,int y) const {
            if (filmFront>=17.5f) return 1.f;
            // The blue film spreads from the closest grid edge into each
            // cell. It never runs ahead of the blue line at that position.
            x=std::abs(x);
            y=std::abs(y);
            const int gap=std::min({x,y,std::abs(x-spacing),std::abs(y-spacing)});
            const float depth=filmFront-(x+y+1.5f*gap);
            return glm::smoothstep(0.f,3.5f,depth)*glm::smoothstep(-1.f,0.f,blueFront-(x+y));
        }
    };
    std::vector<Patch> patches;

    void advance(const HudView& h,float dt) {
        if (!h.showTrajectory || h.phase!=Phase::Rally || h.receiver!=0 || h.trajectory.size()<2) {
            tracks={};
            elapsed=0;
        } else elapsed+=dt;
    }

    void resolve() {
        // F8 traverses both parts of the path backwards. Use time along
        // the incoming flight, including fractions within the same tick.
        Guard first=Guard::Neutral;
        float earliest=0;
        std::array<bool,4> present{};
        for (const auto& patch:patches) {
            present[int(patch.direction)]=true;
            if (first==Guard::Neutral || patch.time<earliest) {
                first=patch.direction;
                earliest=patch.time;
            }
        }
        for (int i=1;i<4;++i) {
            auto& t=tracks[i];
            if (!present[i]) { t={}; continue; }
            const float target=i==int(first)?0.f:1.f;
            const float step=elapsed/.09f;
            t.secondary=t.visible?t.secondary+std::clamp(target-t.secondary,-step,step):target;
            t.age=t.visible?std::min(duration,t.age+elapsed):0.f;
            t.visible=true;
        }
        elapsed=0;
    }

    Style style(Guard direction) const {
        const auto& t=tracks[int(direction)];
        const float reveal=glm::smoothstep(0.f,.068f,t.age);
        // Sample the three fronts once per patch. The longest visible
        // wire has 11 steps; the film needs 14 plus its feathered edge.
        return {glm::mix(.72f,.50f,t.secondary),reveal*glm::mix(1.f,.72f,t.secondary),
                .035f*t.secondary,
                (half+spacing)*sweep(t.age/travel),
                (half+spacing)*sweep((t.age-blueDelay)/travel),
                17.5f*sweep((t.age-fillDelay)/(duration-fillDelay))};
    }
};

} // namespace badminton::hud_detail

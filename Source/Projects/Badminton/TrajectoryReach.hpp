#pragma once

#include "Match.hpp"
#include <algorithm>

namespace badminton::hud_detail {

// Clip in court space before perspective projection. The same player pose
// and three ellipsoids as F6 apply along the entire displayed path.
class TrajectoryReach {
    glm::vec3 player;
    float turn;
    std::array<ReachZone,3> zones{};
    int count=0;
public:
    explicit TrajectoryReach(const HudView& h) : player(h.player), turn(h.playerTurn) {
        // A return starts inside the player's reach. Stop highlighting on
        // the contact frame, as soon as the opponent becomes the receiver.
        if (h.phase!=Phase::Rally || h.receiver!=0) return;
        const auto locked=h.focused ? h.activeGuard() : Guard::Neutral;
        for (auto dir : {Guard::Up,Guard::Left,Guard::Right})
            if (locked==Guard::Neutral || locked==dir)
                zones[count++]=reachZone(dir,h.zoneOffset());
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
            const auto& zone=zones[i];
            if (!zone.intersect(a,b,enter,leave) || leave<0 || enter>1) continue;
            // Half-open segments share a single hit at a sample boundary.
            if (enter>=0 && enter<1) surface(zone,glm::mix(a,b,enter));
            if (leave>=0 && leave<1 && leave!=enter) surface(zone,glm::mix(a,b,leave));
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

} // namespace badminton::hud_detail

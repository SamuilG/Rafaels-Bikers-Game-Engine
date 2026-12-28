#pragma once

#include "RacketMatch.hpp"
#include <array>

namespace badminton::racket {

// Presentation deliberately stays out of the synchronized state. Gather the
// actual racket edge after the last IK pass and project it with today's lens.
struct Feedback {
    struct Edge {
        glm::vec3 base{},tip{};
        std::uint32_t tick=0;
    };
    struct Track {
        std::array<Edge,15> samples{};
        glm::vec3 crown{},centre{},bed{};
        glm::vec3 knee[2]{},foot[2]{};
        float lost=100,start=100;
        int previous=100;
        std::uint32_t hurt=0;
        int count=0;
        bool valid=false;

        void record(const Match& m,int i,glm::vec3 head,glm::vec3 chest,glm::vec3 a,glm::vec3 b) {
            const auto& p=m.players[i];
            crown=head;
            centre=chest;
            bed=glm::mix(a,b,(.462f-.32f)/(.59f-.32f));
            valid=true;
            if (p.hp<previous) {
                hurt=m.clock;
                start=std::max(lost,float(previous));
            }
            previous=p.hp;
            const float t=std::max(0.f,(float(m.clock-hurt)-25.f)/hz);
            lost=hurt?glm::mix(start,float(p.hp),glm::smoothstep(0.f,.29f,t)):float(p.hp);
            const auto& shown=m.display(i);
            if (!blade(shown.move) || shown.untilHit()>20 || shown.untilHit()<-19) {
                count=0;
                return;
            }
            if (count && samples[0].tick==m.clock) return;
            if (count && (m.clock-samples[0].tick>10 || glm::distance(b,samples[0].tip)>.82f)) count=0;
            count=std::min(count+1,int(samples.size()));
            for (int j=count-1;j>0;--j) samples[j]=samples[j-1];
            samples[0]={a,b,m.clock};
        }
    };
    Track track[2];
    int round=0;
    std::uint32_t contactEvent=0;
    glm::vec3 impact{};
    void startFrame(const Match& m) {
        if (round!=m.round) { *this={}; round=m.round; }
    }
    void finishFrame(const Match& m) {
        // World-space contact is captured exactly once, after both IK chains
        // have settled. A spark must not chase a racket during follow-through.
        if (contactEvent==m.eventId) return;
        contactEvent=m.eventId;
        impact=m.contact;
        if (m.stop && track[0].valid && track[1].valid) {
            if (m.event==Event::Parry || m.event==Event::Block || m.event==Event::Clash)
                impact=(track[0].bed+track[1].bed)*.5f;
            else if (m.event==Event::Hit || m.event==Event::Smash ||
                     (m.event==Event::Break && blade(m.impactMove)))
                impact=track[m.source].bed;
        }
    }
};

} // namespace badminton::racket

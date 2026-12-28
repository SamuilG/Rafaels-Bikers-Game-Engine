#pragma once

#include "RacketMatch.hpp"

namespace badminton::racket {

inline constexpr const char* music="duel_court";
inline constexpr const char* cueNames[]={
    "duel_tap","duel_drive","duel_smash","duel_block","duel_parry","duel_bump",
    "duel_swing","duel_air","duel_feint","duel_grip","duel_slip","duel_step",
    "duel_start","duel_end",music
};

// Audio is local. Detect marker crossings on the committed timeline, even
// when several simulation ticks run in one render or a hit freezes the poses.
class CourtAudio {
    struct Track {
        Move move=Move::Ready;
        glm::vec3 pos{};
        int age=0,step=0;
        float distance=0;
    } prev[2];
    Stage stage=Stage::Countdown;
    std::uint32_t eventId=0;
public:
    void reset(const Match& m) {
        stage=m.stage;
        eventId=m.eventId;
        for (int i=0;i<2;++i) {
            const auto& p=m.players[i];
            prev[i]={p.move,p.pos,p.age};
        }
    }

    static float musicGain(const Match& m) {
        return m.stage==Stage::Fight?.38f:m.stage==Stage::Finished?.45f:.62f;
    }

    template<class Play>
    void update(const Match& m,int local,Play play) {
        if (m.stage==Stage::Countdown) { reset(m); return; }
        if (m.stage!=stage && m.stage==Stage::Fight) play("duel_start",.83f,1.f);
        const auto range=glm::distance(m.players[0].pos,m.players[1].pos);
        const auto gain=[&](int i){
            return i==local?1.f:glm::mix(.93f,.29f,glm::smoothstep(1.5f,7.f,range));
        };
        if (m.stage==Stage::Fight) for (int i=0;i<2;++i) {
            const auto& p=m.players[i];
            auto& last=prev[i];
            const bool changed=p.move!=last.move || p.age<last.age;
            const float tone=i?.95f:1.04f;
            if (p.move==Move::Slip && changed) play("duel_slip",gain(i),tone);
            if (p.move==Move::Ready) {
                last.distance+=glm::distance(p.pos,last.pos);
                const float stride=p.sprinting?.77f:.48f;
                if (last.distance>=stride) {
                    last.distance=std::fmod(last.distance,stride);
                    play("duel_step",gain(i)*(p.sprinting?.98f:.57f),tone*(++last.step%2?.94f:1.10f));
                }
            } else last.distance=0;
            const bool light=p.move==Move::Tap;
            const int when=spec(p.move).hit-(light?12:17);
            if (blade(p.move) && p.age>=when && p.age<=spec(p.move).hit && (changed || last.age<when)) {
                const float pitch=tone*(p.move==Move::Smash?.82f:p.move==Move::Sweep?1.14f:1.f);
                play(light?"duel_swing":"duel_air",gain(i),pitch);
            }
            last.pos=p.pos;
            last.move=p.move;
            last.age=p.age;
        }
        if (m.eventId!=eventId) {
            eventId=m.eventId;
            const float pitch=m.impactLane==Guard::Left?.965f:m.impactLane==Guard::Right?1.044f:1.f;
            switch (m.event) {
            case Event::Hit:
                play(m.impactMove==Move::Tap?"duel_tap":"duel_drive",1.f,pitch);
                break;
            case Event::Block: case Event::Clash: play("duel_block",1.f,pitch); break;
            case Event::Parry: play("duel_parry",1.f,1.f); break;
            case Event::Smash: play("duel_smash",1.f,pitch); break;
            case Event::Grab: play("duel_grip",1.f,1.f); break;
            case Event::Tech: play("duel_bump",.78f,1.35f); break;
            case Event::Break: case Event::Throw: case Event::Line:
                play("duel_bump",1.f,m.event==Event::Line?.78f:1.f);
                break;
            case Event::Cancel: play("duel_feint",gain(m.source),pitch); break;
            default: break;
            }
        }
        // Give the last impact a little room before the round cadence.
        if (m.winner>=0 && stage==Stage::Fight && m.stageTicks<=3*hz-29)
            play("duel_end",.89f,m.winner==local?1.f:.825f);
        else if (m.winner>=0 && stage==Stage::Fight) return;
        stage=m.stage;
    }
};

} // namespace badminton::racket

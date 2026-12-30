#pragma once

#include "Duel.hpp"
#include "OnlineClock.hpp"
#include "Runtime/Network/Lockstep.hpp"

namespace badminton {

// Only player intent crosses the wire. The camera, debug overlays, GM inputs
// and presentation state are never read from the opponent.
struct CourtInput {
    Controls controls{};
    Guard guard=Guard::Neutral;
    bool assisted=false,rematch=false;

    using Wire=std::array<std::uint8_t,17>;
    Wire encode(MatchSpeed speed={}) const {
        Wire out{};
        const auto& c=controls;
        out[0]=std::uint8_t(int(c.dash) | c.toggleStance<<1 | c.toggleFocus<<2 | c.space<<3 |
                            assisted<<4 | rematch<<5 | c.dashAxis.has_value()<<6 | c.dashHeld<<7);
        out[1]=std::uint8_t(guard);
        if (c.stroke) out[2]=std::uint8_t(1+int(*c.stroke));
        if (c.swing) out[3]=std::uint8_t(1+int(c.swing->button)+8*int(c.swing->guard));
        // Signed fixed point, big endian. Decode the same values locally.
        const auto pack=[&](int i,float v,float scale) {
            const int q=std::isfinite(v) ? int(std::round(std::clamp(v*scale,-32767.f,32767.f))) : 0;
            out[i]=std::uint8_t((q+32768)>>8);
            out[i+1]=std::uint8_t(q+32768);
        };
        pack(4,c.direction.x,32767);
        pack(6,c.direction.y,32767);
        pack(8,c.dashAxis.value_or(0),32767);
        pack(10,c.aimDelta.x,8);
        pack(12,c.aimDelta.y,8);
        pack(14,c.powerSteps,256);
        out[16]=speed.pack();
        return out;
    }

    static bool decode(const Wire& in,CourtInput& result) {
        if (!MatchSpeed::unpack(in[16]).valid(true)) return false;
        if (in[1]>int(Guard::Right) || in[2]>1+int(Shot::Smash)) return false;
        result={};
        auto& c=result.controls;
        c.dash=in[0]&1;
        c.dashHeld=in[0]&128;
        c.toggleStance=in[0]&2;
        c.toggleFocus=in[0]&4;
        c.space=in[0]&8;
        result.assisted=in[0]&16;
        result.rematch=in[0]&32;
        result.guard=Guard(in[1]);
        if (in[2]) c.stroke=Shot(in[2]-1);
        if (in[3]) {
            const int g=in[3]/8,button=in[3]%8-1;
            if (g>int(Guard::Right) || button<0 || button>int(Swing::Button::Precision)) return false;
            c.swing=Swing{Guard(g),Swing::Button(button)};
        }
        const auto unpack=[&](int i,float scale) {
            return std::max(-32767,in[i]*256+in[i+1]-32768)/scale;
        };
        c.direction={unpack(4,32767),unpack(6,32767)};
        if (in[0]&64) c.dashAxis=unpack(8,32767);
        c.aimDelta={unpack(10,8),unpack(12,8)};
        c.powerSteps=unpack(14,256);
        return true;
    }
};

class OnlineMatch {
    using Session=engine::net::Lockstep<CourtInput::Wire{}.size()>;
    // Change when the input format or the simulation rules change.
    static constexpr std::uint32_t version=0x42444d05; // BDM, version 5
    const Profiles profiles;
    const int localSide;
    Duel duel;
    Session session;
    OnlineClock clock;
    MatchSpeed speed;

    // Compare gameplay values in a fixed order, excluding padding, pointers,
    // local presentation and insignificant sub-millimetre differences.
    struct Digest {
        std::uint32_t value=2166136261u;
        void add(std::uint32_t n) { value=(value^n)*16777619u; }
        void scalar(float v) { add(std::uint32_t(std::lround(v*10000))); }
        void vector(glm::vec3 v) { scalar(v.x); scalar(v.y); scalar(v.z); }
    };
    static std::uint32_t rigId(const Profile& profile) {
        Digest hash;
        for (const auto& clip:profile) {
            hash.scalar(clip.duration);
            hash.scalar(clip.hit);
            hash.vector(clip.center);
            for (auto point:clip.sweep) hash.vector(point);
        }
        return hash.value;
    }
    std::uint32_t digest() const {
        Digest hash;
        const auto& m=duel.view(0);
        hash.add(m.simulationStep);
        hash.add(speed.pack());
        hash.add(m.contacts);
        hash.add(unsigned(m.hud.phase));
        hash.add(m.hud.server);
        hash.add(m.hud.receiver);
        hash.add(unsigned(m.lastShot));
        hash.vector(m.shuttle.pos);
        hash.vector(m.shuttle.vel);
        for (int i=0;i<2;++i) {
            const auto& player=duel.view(i);
            const auto& p=player.players[0];
            hash.add(player.hud.score[0]);
            hash.add(unsigned(player.hud.readyGuard()));
            hash.add(player.hud.assisted);
            hash.add(player.hud.focused);
            if (player.hud.ownServe()) {
                const auto& h=player.hud;
                hash.add(h.queued);
                hash.add(h.serveLocked);
                if (h.serveDial()) {
                    hash.scalar(h.serveAim.yaw);
                    hash.scalar(h.serveAim.pitch);
                    hash.scalar(h.serveAim.power);
                } else hash.vector(h.aim);
            }
            hash.scalar(player.hud.stanceBlend);
            hash.vector(p.pos);
            hash.vector(p.velocity);
            hash.add(p.dash.chain);
            hash.add(unsigned(p.dash.chase));
            if (p.dash.chase==Chase::Running) {
                hash.add(unsigned(p.dash.chaseGuard));
                hash.vector(p.dash.chaseTarget);
            }
            hash.scalar(p.energy);
            hash.scalar(p.turn);
            hash.add(unsigned(p.motion));
            hash.scalar(p.elapsed);
        }
        return hash.value;
    }

    bool step(const CourtInput::Wire& host,const CourtInput::Wire& guest) {
        CourtInput frame[2];
        if (!CourtInput::decode(host,frame[0]) || !CourtInput::decode(guest,frame[1])) return false;
        if (guest[16]!=MatchSpeed{}.pack()) return false;
        speed=MatchSpeed::unpack(host[16]);
        if (local().hud.phase==Phase::Finished) {
            if (frame[0].rematch || frame[1].rematch) {
                auto& h=local().hud;
                const bool path=h.showTrajectory,zones=h.showZones,shoulder=h.shoulderView,eyes=h.firstPerson,pad=h.gamepad;
                duel=Duel(profiles);
                h.showTrajectory=path;
                h.showZones=zones;
                h.shoulderView=shoulder;
                h.firstPerson=eyes;
                h.gamepad=pad;
            }
            return true;
        }
        for (int i=0;i<2;++i) {
            auto& h=duel.view(i).hud;
            h.guard=frame[i].guard;
            h.assisted=frame[i].assisted;
        }
        duel.step(frame[0].controls,frame[1].controls,speed.shuttleRate());
        return true;
    }

public:
    OnlineMatch(const Profiles& rig,bool host,std::string_view address,std::uint16_t port,
                engine::net::ListenScope scope=engine::net::ListenScope::Any)
        : profiles(rig),localSide(host?0:1),duel(profiles),
          session(host,address,port,version,rigId(profiles[0]),scope) {}

    Match& local() { return duel.view(localSide); }
    const Match& remote() const { return duel.view(1-localSide); }
    std::uint16_t port() const { return session.localPort(); }
    void poll() { session.poll(); }
    bool ready() const { return session.ready(); }
    const char* error() const {
        using Failure=Session::Failure;
        switch (session.failure()) {
        case Failure::None: return nullptr;
        case Failure::Timeout: return "对手长时间未响应，请重新连接";
        case Failure::Incompatible: return "游戏版本或球员资源不一致，请更新后重试";
        case Failure::Diverged: return "比赛状态不同步，请使用相同版本重新连接";
        case Failure::Protocol: return "收到无效的比赛数据，连接已关闭";
        default: return session.tickCount() ? "与对手的连接已断开"
            : localSide ? "连接失败，请检查房主地址、端口和防火墙"
                        : "创建或连接失败，请检查端口是否占用";
        }
    }

    // Keep an unsent press across sub-tick frames or backpressure. A stalled
    // peer can delay play, but cannot accumulate seconds of stale local input.
    MatchSpeed rates() const { return speed; }
    unsigned update(float dt,CourtInput& pending,InputWindow window=InputWindow::Network,MatchSpeed requested={}) {
        if (!session.ready()) return 0;
        const auto [count,budget]=clock.plan(session,dt,tick,window,speed.gameRate());
        if (count) {
            if (localSide) requested={};
            std::array<CourtInput::Wire,Session::maxLead> batch;
            batch[0]=pending.encode(requested);
            CourtInput held=pending;
            held.controls={};
            held.controls.direction=pending.controls.direction;
            held.controls.dashHeld=pending.controls.dashHeld;
            held.rematch=false;
            std::fill_n(batch.begin()+1,count-1,held.encode(requested));
            if (!session.submit({batch.data(),count})) return 0;
            pending=held;
        }
        const auto played=session.advance([this](const auto& a,const auto& b){return step(a,b);},
                                          [this]{return digest();},budget);
        clock.finish(window,tick,budget,played);
        return played;
    }
};

} // namespace badminton

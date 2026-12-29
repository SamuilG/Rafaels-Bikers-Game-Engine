#pragma once

#include "RacketMatch.hpp"
#include "OnlineClock.hpp"
#include "Runtime/Network/Lockstep.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace badminton::racket {

// Direction and guard are always in the sender's own view. The simulation
// resolves both relative to the same host-first pair of fighters.
class RacketOnline {
public:
    using Wire=std::array<std::uint8_t,7>;

    static Wire encode(const Input& input,MatchSpeed speed={}) {
        Wire out{};
        // Big-endian fixed point. Zero and both endpoints round-trip exactly.
        const auto pack=[&](int at,float v) {
            const float axis=std::isfinite(v) ? std::clamp(v,-1.f,1.f) : 0.f;
            const int q=int(std::round(axis*32767.f))+32767;
            out[at]=std::uint8_t(q>>8);
            out[at+1]=std::uint8_t(q);
        };
        pack(0,input.direction.x);
        pack(2,input.direction.y);
        out[4]=std::uint8_t(int(input.action) | (int(input.guard)<<4) | (int(input.rematch)<<6));
        out[5]=std::uint8_t(int(input.free) | (int(input.sprint)<<1));
        out[6]=speed.pack();
        return out;
    }

    static bool decode(const Wire& wire,Input& input) {
        if (!MatchSpeed::unpack(wire[6]).valid(false)) return false;
        const int x=wire[0]*256+wire[1],y=wire[2]*256+wire[3];
        const auto guard=Guard((wire[4]>>4)&3);
        const auto action=Move(wire[4]&15);
        // Recoil, stagger and out are simulation results, never player inputs.
        if (x==65535 || y==65535 || (wire[4]&128) || wire[5]>3 || guard==Guard::Neutral || action>Move::Cancel)
            return false;
        input.direction={(x-32767)/32767.f,(y-32767)/32767.f};
        input.guard=guard;
        input.action=action;
        input.rematch=(wire[4]&64)!=0;
        input.free=(wire[5]&1)!=0;
        input.sprint=(wire[5]&2)!=0;
        return true;
    }

private:
    using Session=engine::net::Lockstep<Wire{}.size()>;
    // Distinct from badminton singles even when sharing its lobby and port.
    // Bump when the wire format or simulation rules change.
    static constexpr std::uint32_t version=0x52434c03; // RCL v3
    static constexpr float stepTime=1.f/hz;
    const int localSide;
    Match game;
    Session session;
    OnlineClock clock;
    MatchSpeed speed;

public:
    RacketOnline(bool host,std::string_view address,std::uint16_t port,
                 engine::net::ListenScope scope=engine::net::ListenScope::Any)
        : localSide(host?0:1),session(host,address,port,version,hz,scope) {}

    Match& match() { return game; }
    const Match& match() const { return game; }
    int side() const { return localSide; }
    std::uint16_t port() const { return session.localPort(); }
    void poll() { session.poll(); }
    bool ready() const { return session.ready(); }
    const char* error() const {
        using Failure=Session::Failure;
        switch (session.failure()) {
        case Failure::None: return nullptr;
        case Failure::Timeout: return "对手长时间未响应，请重新连接";
        case Failure::Incompatible: return "关卡或版本不一致，请双方进入同一版本的拍锋";
        case Failure::Diverged: return "对战状态不同步，请使用相同版本重新连接";
        case Failure::Protocol: return "收到无效的对战数据，连接已关闭";
        default: return session.tickCount() ? "与对手的连接已断开"
            : localSide ? "连接失败，请检查房主地址、端口和防火墙"
                        : "创建或连接失败，请检查端口是否占用";
        }
    }

    MatchSpeed rates() const { return speed; }
    unsigned update(float dt,Input& pending,InputWindow window=InputWindow::Network,MatchSpeed requested={}) {
        if (!session.ready()) return 0;
        const auto [count,budget]=clock.plan(session,dt,stepTime,window,speed.gameRate());
        if (count) {
            if (localSide) requested={};
            requested.shuttle=4;
            Input held=pending;
            held.action=Move::Ready;
            held.rematch=false;
            std::array<Wire,Session::maxLead> batch;
            batch[0]=encode(pending,requested);
            std::fill_n(batch.begin()+1,count-1,encode(held,requested));
            if (!session.submit({batch.data(),count})) return 0;
            pending=held;
        }
        const auto played=session.advance([this](const Wire& host,const Wire& guest) {
            Input a,b;
            if (!decode(host,a) || !decode(guest,b)) return false;
            if (guest[6]!=MatchSpeed{}.pack()) return false;
            speed=MatchSpeed::unpack(host[6]);
            game.step(a,b);
            return true;
        },[this]{ return game.digest()^speed.pack(); },budget);
        clock.finish(window,stepTime,budget,played);
        return played;
    }
};

} // namespace badminton::racket

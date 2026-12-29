#pragma once

#include "Peer.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <optional>

namespace engine::net {

// A session owns one TCP peer. Both machines enqueue fixed-size wire inputs
// independently of rendering, then consume matching ticks in host-first order.
// A new connection always starts a new timeline.
template<std::size_t Bytes>
class Lockstep {
public:
    using Input = std::array<std::uint8_t,Bytes>;
    enum class Failure { None, Transport, Timeout, Incompatible, Protocol, Diverged };
    static constexpr unsigned maxLead=24, checkInterval=120;
    static_assert(Bytes && 5+maxLead*Bytes<=Peer::maxPayload);

    Lockstep(bool host,std::string_view address,std::uint16_t port,
             std::uint32_t gameVersion,std::uint32_t content,ListenScope scope=ListenScope::Any)
        : local(host ? 0 : 1), version(gameVersion), contentId(content) {
        if (!(host ? peer.listen(port,scope) : peer.connect(address,port))) fail(Failure::Transport);
    }

    std::uint16_t localPort() const { return peer.localPort(); }
    Failure failure() const { return problem; }
    bool ready() const { return accepted && problem==Failure::None; }
    unsigned capacity() const { return ready() ? maxLead-unsigned(inputs[local].size()) : 0; }
    int remoteLead() const { return int(inputs[1-local].size())-int(inputs[local].size()); }
    std::uint32_t tickCount() const { return played; }

    void poll() {
        if (problem!=Failure::None) return;
        peer.poll();
        if (peer.state()==State::Listening || peer.state()==State::Connecting) return;
        const auto now=Clock::now();
        if (!sentHello) {
            if (peer.state()!=State::Connected) return fail(Failure::Transport);
            std::array<std::uint8_t,14> hello{'S','L',1,std::uint8_t(local)};
            put(hello.data()+4,version);
            put(hello.data()+8,contentId);
            hello[12]=std::uint8_t(Bytes>>8);
            hello[13]=std::uint8_t(Bytes);
            if (!peer.send(hello)) return fail(Failure::Transport);
            lastInput=now;
            sentHello=true;
        }
        // A final diagnostic/checksum can arrive together with the TCP FIN.
        while (peer.receive(packet)) {
            if (!accepted) {
                if (packet.size()!=14 || packet[0]!='S' || packet[1]!='L' || packet[2]!=1 ||
                    packet[3]!=1-local || get(packet.data()+4)!=version || get(packet.data()+8)!=contentId ||
                    (packet[12]*256u+packet[13])!=Bytes) return fail(Failure::Incompatible);
                accepted=true;
            } else if (packet[0]==1) {
                auto& remote=inputs[1-local];
                if (packet.size()<5+Bytes || (packet.size()-5)%Bytes || packet.size()>5+maxLead*Bytes ||
                    get(packet.data()+1)!=played+std::uint32_t(remote.size()) ||
                    remote.size()+(packet.size()-5)/Bytes>2*maxLead) return fail(Failure::Protocol);
                for (std::size_t i=5;i<packet.size();i+=Bytes)
                    std::copy_n(packet.data()+i,Bytes,remote.emplace_back().begin());
            } else if (packet[0]==2 && packet.size()==9 && get(packet.data()+1)==nextCheck &&
                       !checks[1-local]) {
                check(1-local,get(packet.data()+5));
                if (problem!=Failure::None) return;
            } else return fail(Failure::Protocol);
            lastInput=now;
        }
        if (peer.state()!=State::Connected) return fail(Failure::Transport);
        if (now-lastInput>std::chrono::seconds(10)) fail(Failure::Timeout);
    }

    // Batch a render frame's worth of ticks without repeating button edges.
    // Both local and remote simulation consume exactly the transmitted bytes.
    bool submit(std::span<const Input> batch) {
        if (batch.empty() || batch.size()>capacity()) return false;
        auto& queue=inputs[local];
        std::array<std::uint8_t,5+maxLead*Bytes> data;
        data[0]=1;
        put(data.data()+1,played+std::uint32_t(queue.size()));
        auto out=data.begin()+5;
        for (const auto& input:batch) out=std::copy(input.begin(),input.end(),out);
        if (!peer.send({data.data(),5+batch.size()*Bytes})) {
            fail(Failure::Transport);
            return false;
        }
        queue.insert(queue.end(),batch.begin(),batch.end());
        return true;
    }

    // The game validates its payload before stepping. Compare state only at
    // matching simulation ticks, even if the render rates are different.
    // A caller buffering neutral inputs may restrict play to elapsed ticks.
    template<class Step,class Digest>
    unsigned advance(Step step,Digest digest,unsigned budget=maxLead) {
        unsigned count=0;
        while (count<budget && ready() && !inputs[0].empty() && !inputs[1].empty()) {
            if (!step(inputs[0].front(),inputs[1].front())) {
                fail(Failure::Protocol);
                break;
            }
            for (auto& queue:inputs) queue.pop_front();
            ++count;
            if (++played%checkInterval) continue;
            if (checks[local]) {
                fail(Failure::Protocol);
                break;
            }
            const auto value=digest();
            std::array<std::uint8_t,9> message{2};
            put(message.data()+1,played);
            put(message.data()+5,value);
            if (!peer.send(message)) {
                fail(Failure::Transport);
                break;
            }
            check(local,value);
        }
        return count;
    }

private:
    using Clock=std::chrono::steady_clock;
    Peer peer;
    int local;
    std::uint32_t version,contentId,played=0,nextCheck=checkInterval;
    Failure problem=Failure::None;
    bool sentHello=false,accepted=false;
    Clock::time_point lastInput{};
    std::vector<std::uint8_t> packet;
    std::deque<Input> inputs[2];
    std::optional<std::uint32_t> checks[2];

    static void put(std::uint8_t* p,std::uint32_t v) {
        for (int i=0;i<4;++i) p[i]=std::uint8_t(v>>(24-i*8));
    }
    static std::uint32_t get(const std::uint8_t* p) {
        std::uint32_t v=0;
        for (int i=0;i<4;++i) v=(v<<8)|p[i];
        return v;
    }
    void fail(Failure reason) {
        problem=reason;
        peer.close();
    }
    void check(int side,std::uint32_t value) {
        checks[side]=value;
        if (!checks[1-side]) return;
        if (checks[0]!=checks[1]) return fail(Failure::Diverged);
        for (auto& c:checks) c.reset();
        nextCheck+=checkInterval;
    }
};

} // namespace engine::net

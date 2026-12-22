#include "Runtime/Network/Lockstep.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
using namespace std::chrono_literals;
using engine::net::Peer;
using engine::net::State;
using Bytes = std::vector<std::uint8_t>;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void waitFor(auto ready, const char* message) {
    auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!ready()) {
        check(std::chrono::steady_clock::now() < deadline, message);
        std::this_thread::sleep_for(1ms);
    }
}

void connectPair(Peer& host, Peer& guest, std::uint16_t port) {
    check(host.listen(port), "listen");
    check(host.state() == State::Listening && host.localPort(), "listener state");
    check(guest.connect("127.0.0.1", host.localPort()), "connect");
    waitFor([&] {
        host.poll();
        guest.poll();
        return host.state() == State::Connected && guest.state() == State::Connected;
    }, "pair did not connect");
    check(host.localPort() && guest.localPort() && host.localPort() != guest.localPort(), "ports");
}

void exchange() {
    Peer host, guest;
    Bytes frame;
    check(host.state() == State::Idle && !host.receive(frame) && !host.send(Bytes{1}), "idle");
    connectPair(host, guest, 0);
    const auto port = host.localPort();
    check(!guest.send({}) && !guest.send(Bytes(Peer::maxPayload + 1)), "bad outgoing length");
    check(host.send(Bytes{0, 1, 255}), "reverse send");
    // More than one receive buffer, including a split at a non-frame boundary.
    for (unsigned char k = 0; k < 5; ++k)
        check(guest.send(Bytes(Peer::maxPayload, k)), "burst send");
    unsigned char received = 0;
    bool reply = false;
    waitFor([&] {
        host.poll();
        guest.poll();
        while (host.receive(frame)) {
            check(frame == Bytes(Peer::maxPayload, received), "frame order or framing");
            ++received;
        }
        if (guest.receive(frame)) {
            check(!reply && frame == Bytes{0, 1, 255}, "binary reply");
            reply = true;
        }
        return received == 5 && reply;
    }, "burst timed out");
    host.close();
    waitFor([&] {
        guest.poll();
        return guest.state() == State::Disconnected;
    }, "guest never saw FIN");
    connectPair(host, guest, port);
    check(!host.receive(frame) && !guest.receive(frame), "stale frames after reconnect");
}

void errors() {
    Peer host, guest;
    check(host.listen(0), "listen");
    const auto port = host.localPort();
    check(!guest.listen(port) && guest.state() == State::Error && !guest.error().empty(), "port conflict");
    check(!guest.connect("localhost", port) && !guest.connect("127.0.0.1", 0) &&
          !guest.connect(std::string_view("127.0.0.1\0bad", 13), port), "invalid address");
    host.close();
    guest.connect("127.0.0.1", port);
    waitFor([&] {
        guest.poll();
        return guest.state() == State::Error;
    }, "connection refused");
    guest.close();
    check(guest.state() == State::Idle && guest.error().empty() && !guest.localPort(), "reset");
}

// Use a plain socket on one side to control the wire format and FIN.
struct Writer {
#ifdef _WIN32
    SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ~Writer() { ::closesocket(socket); }
#else
    int socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ~Writer() { ::close(socket); }
#endif
    explicit Writer(Peer& host) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(host.localPort());
        check(::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "raw connect");
        waitFor([&] {
            host.poll();
            return host.state() == State::Connected;
        }, "raw accept");
    }
    void write(const Bytes& data) {
        const int size = static_cast<int>(data.size());
        check(::send(socket, reinterpret_cast<const char*>(data.data()), size, 0) == size, "raw send");
    }
};

void framing() {
    Peer host;
    Bytes frame;
    check(host.listen(0), "frame listener");
    {
        Writer writer(host);
        writer.write({0});
        host.poll();
        check(!host.receive(frame), "partial header");
        writer.write({3, 9, 8});
        host.poll();
        check(!host.receive(frame), "partial body");
        writer.write({7, 0, 1, 6});
    }
    waitFor([&] {
        host.poll();
        return host.state() == State::Disconnected;
    }, "frame FIN");
    check(host.receive(frame) && frame == Bytes{9, 8, 7}, "split frame");
    check(host.receive(frame) && frame == Bytes{6} && !host.receive(frame), "coalesced frame");
    for (auto bad : {Bytes{0, 0}, Bytes{0xff, 0xff}, Bytes{0}, Bytes{0, 4, 1}}) {
        check(host.listen(0), "invalid frame listener");
        {
            Writer writer(host);
            writer.write(bad);
        }
        waitFor([&] {
            host.poll();
            check(!host.receive(frame), "invalid frame delivered");
            return host.state() == State::Error;
        }, "invalid frame accepted");
    }
}

using Session = engine::net::Lockstep<2>;
using Failure = Session::Failure;
constexpr std::uint32_t testVersion = 0x12345678, testContent = 0x9abcdef0;

void lockstep(bool diverge) {
    Session host(true, "", 0, testVersion, testContent);
    Session guest(false, "127.0.0.1", host.localPort(), testVersion, testContent);
    check(!host.ready() && !host.capacity(), "pre-handshake capacity");
    waitFor([&] {
        host.poll();
        guest.poll();
        return host.ready() && guest.ready();
    }, "lockstep handshake");

    // Host renders seven times as often as guest. Start with one full queue
    // and advance only when corresponding host and guest inputs are present.
    unsigned submitted[2]{}, hashes[2]{};
    const unsigned ticks = diverge ? Session::checkInterval : 3 * Session::checkInterval + 1;
    auto update = [&](Session& s, unsigned side, unsigned batch) {
        s.poll();
        if (!s.ready()) return;
        std::array<Session::Input, Session::maxLead> input{};
        const auto n = std::min({batch, s.capacity(), ticks - submitted[side]});
        for (unsigned i = 0; i < n; ++i)
            input[i] = {std::uint8_t(side), std::uint8_t(submitted[side]++)};
        if (n) check(s.submit({input.data(), n}), "submit lockstep batch");
        s.advance([&](auto a, auto b) {
            const auto tick = std::uint8_t(s.tickCount());
            check(a == Session::Input{0, tick} && b == Session::Input{1, tick}, "lockstep order");
            return true;
        }, [&] {
            check(s.tickCount() == ++hashes[side] * Session::checkInterval, "digest tick");
            return s.tickCount() + (diverge ? side : 0);
        });
    };
    update(host, 0, Session::maxLead);
    check(!host.capacity() && !host.tickCount() && !host.submit(std::array<Session::Input, 1>{}),
          "pending input limit");
    waitFor([&] {
        for (int i = 0; i < 7; ++i) update(host, 0, 1);
        update(guest, 1, 7);
        if (diverge) return host.failure() != Failure::None && guest.failure() != Failure::None;
        check(host.ready() && guest.ready(), "lockstep failed during playback");
        return host.tickCount() == ticks && guest.tickCount() == ticks;
    }, "lockstep timed out");
    check(hashes[0] == ticks / Session::checkInterval && hashes[0] == hashes[1], "digest count");
    if (diverge) {
        if (host.failure() != Failure::Diverged || guest.failure() != Failure::Diverged)
            std::cerr << "Divergence failures: " << int(host.failure()) << " / " << int(guest.failure()) << '\n';
        check(host.failure() == Failure::Diverged && guest.failure() == Failure::Diverged, "desync undetected");
    }
}

void rejectPacket(Bytes bad, int incompatibleField = -1) {
    Session host(true, "", 0, testVersion, testContent);
    Peer remote;
    check(remote.connect("127.0.0.1", host.localPort()), "test peer connect");
    Bytes hello;
    waitFor([&] {
        host.poll();
        remote.poll();
        return remote.receive(hello);
    }, "no lockstep hello");
    check(hello.size() == 14, "hello length");
    hello[3] = 1;
    if (incompatibleField >= 0) hello[incompatibleField] ^= 1;
    check(remote.send(hello), "test hello");
    if (!bad.empty()) check(remote.send(bad), "test payload");
    waitFor([&] {
        host.poll();
        return host.failure() != Failure::None;
    }, "bad packet accepted");
    check(host.failure() == (incompatibleField >= 0 ? Failure::Incompatible : Failure::Protocol),
          "wrong rejection reason");
    check(!host.ready() && !host.capacity() && !host.tickCount(), "session usable after rejection");
}
} // namespace

int main() {
    try {
        exchange();
        errors();
        framing();
        std::cout << "[PASS] TCP peer exchange, reconnect, errors and framing\n";
        lockstep(false);
        lockstep(true);
        for (int field : {3, 4, 8, 13}) rejectPacket({}, field); // role, game, content, input size
        rejectPacket({1, 0, 0, 0, 0, 1});    // incomplete input
        rejectPacket({1, 0, 0, 0, 1, 1, 1}); // skipped tick
        rejectPacket({2, 0, 0, 0, 0, 0, 0, 0, 0}); // wrong digest tick
        std::cout << "[PASS] Lockstep cadence, incompatibility, divergence and invalid packets\n";
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}

#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::net {

enum class State { Idle, Listening, Connecting, Connected, Disconnected, Error };
enum class ListenScope { Any, Loopback };

// One TCP opponent, driven by poll() on the game thread. No DNS or worker
// threads. Applications own protocol negotiation and idle timeouts.
class Peer {
public:
    static constexpr std::size_t maxPayload = 16 * 1024;

    Peer();
    ~Peer();
    Peer(const Peer&) = delete;
    Peer& operator=(const Peer&) = delete;

    // Either call resets the previous session. Listening on port 0 lets the
    // OS assign a port. A successful connect() may still be Connecting.
    bool listen(std::uint16_t port, ListenScope scope = ListenScope::Any);
    bool connect(std::string_view ipv4, std::uint16_t port);
    void poll();

    // Wire format: two-byte big-endian length, then 1..maxPayload bytes.
    // send() copies its input and tries to write immediately. poll() retries
    // partial writes. An overflowing send queue terminates the session.
    bool send(std::span<const std::uint8_t> payload);
    // Drain after polling. Complete frames remain readable after a clean FIN.
    bool receive(std::vector<std::uint8_t>& payload);
    void close();

    std::uint16_t localPort() const;
    State state() const;
    const std::string& error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace engine::net

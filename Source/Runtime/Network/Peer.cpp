#include "Peer.hpp"

#include <array>
#include <chrono>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace engine::net {
namespace {

using Clock = std::chrono::steady_clock;
#ifdef _WIN32
using Socket = SOCKET;
using AddressSize = int;
constexpr Socket invalid = INVALID_SOCKET;
int lastError() { return WSAGetLastError(); }
bool retry(int code) { return code == WSAEWOULDBLOCK || code == WSAEINTR; }
void release(Socket s) { ::closesocket(s); }
bool nonblocking(Socket s) {
    u_long mode = 1;
    return ::ioctlsocket(s, FIONBIO, &mode) == 0;
}
int connectReady(Socket s) {
    fd_set writable{}, failed{};
    FD_SET(s, &writable);
    FD_SET(s, &failed);
    timeval timeout{};
    return ::select(0, nullptr, &writable, &failed, &timeout);
}
#else
using Socket = int;
using AddressSize = socklen_t;
constexpr Socket invalid = -1;
int lastError() { return errno; }
bool retry(int code) { return code == EAGAIN || code == EWOULDBLOCK || code == EINTR; }
void release(Socket s) { ::close(s); }
bool nonblocking(Socket s) {
    const int flags = ::fcntl(s, F_GETFL);
    return flags >= 0 && ::fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
int connectReady(Socket s) {
    pollfd entry{s, POLLOUT, 0};
    return ::poll(&entry, 1, 0);
}
#endif

bool enable(Socket s, int level, int option) {
    const int on = 1;
    return ::setsockopt(s, level, option, reinterpret_cast<const char*>(&on), sizeof(on)) == 0;
}

// Bound both directions even if a game stops consuming messages. Move the
// remaining bytes only when more space is needed, never once per message.
struct Buffer {
    std::array<std::uint8_t, 64 * 1024> bytes;
    std::size_t first = 0, end = 0;
    std::size_t size() const { return end - first; }
    std::size_t space() const { return bytes.size() - end; }
    void consume(std::size_t n) {
        first += n;
        if (first == end) first = end = 0;
    }
    void compact() {
        if (!first) return;
        std::memmove(bytes.data(), bytes.data() + first, size());
        end -= first;
        first = 0;
    }
};

} // namespace

struct Peer::Impl {
    Socket socket = invalid;
    State state = State::Idle;
    std::uint16_t port = 0;
    std::string error;
    Clock::time_point deadline{};
    Buffer tx, rx;
#ifdef _WIN32
    bool started = false;
#endif

    ~Impl() {
        stop(State::Idle);
#ifdef _WIN32
        if (started) WSACleanup();
#endif
    }

    void stop(State next) {
        if (socket != invalid) release(socket);
        socket = invalid;
        state = next;
        port = 0;
        tx.consume(tx.size());
        if (next != State::Disconnected) rx.consume(rx.size());
    }

    bool fail(std::string message) {
        stop(State::Error);
        error = std::move(message);
        return false;
    }

    bool systemError(const char* operation, int code = lastError()) {
        return fail(std::string(operation) + " failed (" + std::to_string(code) + ")");
    }

    bool open() {
#ifdef _WIN32
        if (!started) {
            WSADATA data{};
            if (int code = WSAStartup(MAKEWORD(2, 2), &data))
                return systemError("WSAStartup", code);
            started = true;
        }
#endif
        socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socket == invalid) return systemError("socket");
        if (!nonblocking(socket)) return systemError("nonblocking");
        return true;
    }

    bool readPort() {
        sockaddr_in address{};
        AddressSize length = sizeof(address);
        if (::getsockname(socket, reinterpret_cast<sockaddr*>(&address), &length) != 0)
            return systemError("getsockname");
        port = ntohs(address.sin_port);
        return true;
    }

    bool connected() {
        if (!enable(socket, IPPROTO_TCP, TCP_NODELAY)) return systemError("TCP_NODELAY");
#ifdef SO_NOSIGPIPE
        if (!enable(socket, SOL_SOCKET, SO_NOSIGPIPE)) return systemError("SO_NOSIGPIPE");
#endif
        state = State::Connected;
        return readPort();
    }

    void acceptOne() {
        const Socket other = ::accept(socket, nullptr, nullptr);
        if (other == invalid) {
            const int code = lastError();
            if (!retry(code)) systemError("accept", code);
            return;
        }
        release(socket);
        socket = other;
        if (!nonblocking(socket)) systemError("nonblocking");
        else connected();
    }

    void finishConnect() {
        if (Clock::now() >= deadline) {
            fail("Connection timed out");
            return;
        }
        const int ready = connectReady(socket);
        if (ready < 0) {
            const int code = lastError();
            if (!retry(code)) systemError("connect poll", code);
        } else if (ready > 0) {
            int code = 0;
            AddressSize size = sizeof(code);
            if (::getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&code), &size) != 0)
                systemError("getsockopt");
            else if (code) systemError("connect", code);
            else connected();
        }
    }

    void flush() {
        if (!tx.size()) return;
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        const auto n = ::send(socket, reinterpret_cast<const char*>(tx.bytes.data() + tx.first),
                              static_cast<int>(tx.size()), flags);
        if (n > 0) tx.consume(n);
        else if (n == 0) stop(State::Disconnected);
        else {
            const int code = lastError();
            if (!retry(code)) systemError("send", code);
        }
    }

    void read() {
        if (!rx.space()) rx.compact();
        for (int i = 0; i < 16 && rx.space(); ++i) {
            const auto n = ::recv(socket, reinterpret_cast<char*>(rx.bytes.data() + rx.end),
                                  static_cast<int>(rx.space()), 0);
            if (n > 0) {
                rx.end += n;
                continue;
            }
            if (n == 0) stop(State::Disconnected);
            else {
                const int code = lastError();
                if (!retry(code)) systemError("recv", code);
            }
            break;
        }
    }
};

Peer::Peer() : impl(std::make_unique<Impl>()) {}
Peer::~Peer() = default;

bool Peer::listen(std::uint16_t port, ListenScope scope) {
    close();
    if (!impl->open()) return false;
#ifndef _WIN32
    if (!enable(impl->socket, SOL_SOCKET, SO_REUSEADDR)) return impl->systemError("SO_REUSEADDR");
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(scope == ListenScope::Loopback ? INADDR_LOOPBACK : INADDR_ANY);
    address.sin_port = htons(port);
    if (::bind(impl->socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
        return impl->systemError("bind");
    if (::listen(impl->socket, 1) != 0) return impl->systemError("listen");
    impl->state = State::Listening;
    return impl->readPort();
}

bool Peer::connect(std::string_view ipv4, std::uint16_t port) {
    close();
    if (!impl->open()) return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (!port || ipv4.size() >= INET_ADDRSTRLEN || ipv4.find('\0') != ipv4.npos ||
        ::inet_pton(AF_INET, std::string(ipv4).c_str(), &address.sin_addr) != 1 ||
        address.sin_addr.s_addr == htonl(INADDR_ANY))
        return impl->fail("Invalid IPv4 address or port");
    if (::connect(impl->socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0)
        return impl->connected();
    const int code = lastError();
#ifdef _WIN32
    if (code != WSAEWOULDBLOCK)
#else
    if (code != EINPROGRESS && code != EINTR)
#endif
        return impl->systemError("connect", code);
    impl->state = State::Connecting;
    impl->deadline = Clock::now() + std::chrono::seconds(10);
    return true;
}

void Peer::poll() {
    if (state() == State::Listening) impl->acceptOne();
    else if (state() == State::Connecting) impl->finishConnect();
    if (state() == State::Connected) impl->flush();
    if (state() == State::Connected) impl->read();
}

bool Peer::send(std::span<const std::uint8_t> payload) {
    if (state() != State::Connected || payload.empty() || payload.size() > maxPayload) return false;
    auto& tx = impl->tx;
    if (tx.space() < payload.size() + 2) tx.compact();
    if (tx.space() < payload.size() + 2) return impl->fail("Send queue full");
    const bool empty = tx.size() == 0;
    tx.bytes[tx.end++] = static_cast<std::uint8_t>(payload.size() >> 8);
    tx.bytes[tx.end++] = static_cast<std::uint8_t>(payload.size());
    std::memcpy(tx.bytes.data() + tx.end, payload.data(), payload.size());
    tx.end += payload.size();
    if (empty) impl->flush();
    return state() == State::Connected;
}

bool Peer::receive(std::vector<std::uint8_t>& payload) {
    auto& rx = impl->rx;
    if (rx.size() >= 2) {
        const auto* data = rx.bytes.data() + rx.first;
        const std::size_t n = (data[0] << 8) | data[1];
        if (!n || n > maxPayload) return impl->fail("Invalid frame size");
        if (rx.size() >= n + 2) {
            payload.assign(data + 2, data + 2 + n);
            rx.consume(n + 2);
            return true;
        }
    }
    if (rx.size() && state() == State::Disconnected) return impl->fail("Truncated frame");
    return false;
}

void Peer::close() {
    impl->stop(State::Idle);
    impl->error.clear();
}

std::uint16_t Peer::localPort() const { return impl->port; }
State Peer::state() const { return impl->state; }
const std::string& Peer::error() const { return impl->error; }

} // namespace engine::net

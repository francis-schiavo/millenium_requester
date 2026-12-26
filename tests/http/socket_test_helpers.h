#pragma once

/// @file
/// Raw IPv4 sockets for the listener and mock server tests: holding a port on the wildcard
/// address, plain binds, and a client that speaks HTTP/1.1 by hand. 127.0.0.1 and 0.0.0.0 only.

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace socket_test {

#ifdef _WIN32
/// A native socket handle.
using Native = SOCKET;
/// The invalid handle.
inline const Native kNone = INVALID_SOCKET;
/// Closes @p s.
inline void closeNative(Native s) { ::closesocket(s); }
/// The error of the last failed socket call.
inline int lastError() { return ::WSAGetLastError(); }
#else
/// A native socket handle.
using Native = int;
/// The invalid handle.
inline constexpr Native kNone = -1;
/// Closes @p s.
inline void closeNative(Native s) { ::close(s); }
/// The error of the last failed socket call.
inline int lastError() { return errno; }
#endif

/// Keeps Winsock started while it lives (nothing on POSIX).
class Network {
  public:
#ifdef _WIN32
    Network() {
        WSADATA data{};
        ::WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~Network() { ::WSACleanup(); }
#else
    Network() = default;
    ~Network() = default;
#endif
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;
};

/// An IPv4 TCP socket, closed on destruction.
class Socket {
  public:
    Socket() : s_(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) {}
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { close(); }

    /// The handle.
    [[nodiscard]] Native get() const { return s_; }

    /// Closes the socket now.
    void close() {
        if (s_ != kNone) {
            closeNative(s_);
            s_ = kNone;
        }
    }

    /// Binds @p address:@p port (0: any free port); 0 on success, else the socket error.
    int bindTo(const char* address, int port) const {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<std::uint16_t>(port));
        ::inet_pton(AF_INET, address, &addr.sin_addr);
        return ::bind(s_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0
                   ? 0
                   : lastError();
    }

    /// The bound local port, or -1.
    [[nodiscard]] int localPort() const {
        sockaddr_in addr{};
        socklen_t length = sizeof(addr);
        if (::getsockname(s_, reinterpret_cast<sockaddr*>(&addr), &length) != 0) {
            return -1;
        }
        return ntohs(addr.sin_port);
    }

    /// Connects to 127.0.0.1:@p port; true on success.
    [[nodiscard]] bool connectToLoopback(int port) const {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<std::uint16_t>(port));
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        return ::connect(s_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
    }

    /// Sends all of @p bytes; true on success.
    [[nodiscard]] bool sendAll(const std::string& bytes) const {
        std::size_t sent = 0;
        while (sent < bytes.size()) {
            const auto n =
                ::send(s_, bytes.data() + sent, static_cast<int>(bytes.size() - sent), 0);
            if (n <= 0) {
                return false;
            }
            sent += static_cast<std::size_t>(n);
        }
        return true;
    }

    /// Reads one HTTP response (head and a `Content-Length` body); empty when the connection
    /// ends first.
    [[nodiscard]] std::string readResponse() const {
        std::string in;
        char buffer[4096];
        for (;;) {
            const auto end = in.find("\r\n\r\n");
            if (end != std::string::npos) {
                std::size_t length = 0;
                const auto at = in.find("Content-Length: ");
                if (at != std::string::npos && at < end) {
                    length = std::stoul(in.substr(at + 16));
                }
                if (in.size() >= end + 4 + length) {
                    return in;
                }
            }
            const auto n = ::recv(s_, buffer, static_cast<int>(sizeof(buffer)), 0);
            if (n <= 0) {
                return {};
            }
            in.append(buffer, static_cast<std::size_t>(n));
        }
    }

  private:
    Native s_;
};

/// A socket listening on 0.0.0.0 on a free port, with no SO_REUSEADDR: another program that
/// holds the port on every address.
class WildcardHolder {
  public:
    WildcardHolder() {
        if (socket_.bindTo("0.0.0.0", 0) == 0 && ::listen(socket_.get(), 4) == 0) {
            port_ = socket_.localPort();
        }
    }

    /// The held port, or -1 when it could not be set up.
    [[nodiscard]] int port() const { return port_; }

  private:
    Socket socket_;
    int port_ = -1;
};

/// A port that was free a moment ago on 127.0.0.1, or -1.
inline int freeLoopbackPort() {
    const Socket probe;
    if (probe.bindTo("127.0.0.1", 0) != 0) {
        return -1;
    }
    return probe.localPort();
}

} // namespace socket_test

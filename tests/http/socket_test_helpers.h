#pragma once

/// @file
/// Raw IPv4 sockets for the listener and mock server tests: holding a port on the wildcard
/// address, plain binds, and a client that speaks HTTP/1.1 by hand. 127.0.0.1 and 0.0.0.0 only.

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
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
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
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
/// True when the last failed call saw the peer reset the connection.
inline bool lastWasReset() { return ::WSAGetLastError() == WSAECONNRESET; }
/// `::send` of up to @p size bytes; the count is clamped to what the call takes.
inline long long sendSome(Native s, const char* data, std::size_t size) {
    return ::send(s, data, static_cast<int>(std::min<std::size_t>(size, INT_MAX)), 0);
}
/// `::recv` of up to @p size bytes; the count is clamped to what the call takes.
inline long long receiveSome(Native s, char* buffer, std::size_t size) {
    return ::recv(s, buffer, static_cast<int>(std::min<std::size_t>(size, INT_MAX)), 0);
}
/// Whether @p s has something to read (data, end of stream or a reset) within @p wait.
inline bool readableWithin(Native s, std::chrono::milliseconds wait) {
    WSAPOLLFD fd{};
    fd.fd = s;
    fd.events = POLLRDNORM;
    return ::WSAPoll(&fd, 1, static_cast<INT>(wait.count())) > 0;
}
#else
/// A native socket handle.
using Native = int;
/// The invalid handle.
inline constexpr Native kNone = -1;
/// Closes @p s.
inline void closeNative(Native s) { ::close(s); }
/// The error of the last failed socket call.
inline int lastError() { return errno; }
/// True when the last failed call saw the peer reset the connection.
inline bool lastWasReset() { return errno == ECONNRESET; }
/// `::send` of up to @p size bytes (no SIGPIPE where the platform allows it).
inline long long sendSome(Native s, const char* data, std::size_t size) {
#ifdef MSG_NOSIGNAL
    return ::send(s, data, size, MSG_NOSIGNAL);
#else
    return ::send(s, data, size, 0);
#endif
}
/// `::recv` of up to @p size bytes.
inline long long receiveSome(Native s, char* buffer, std::size_t size) {
    return ::recv(s, buffer, size, 0);
}
/// Whether @p s has something to read (data, end of stream or a reset) within @p wait.
inline bool readableWithin(Native s, std::chrono::milliseconds wait) {
    pollfd fd{};
    fd.fd = s;
    fd.events = POLLIN;
    return ::poll(&fd, 1, static_cast<int>(wait.count())) > 0;
}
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

    /// Connects to @p address:@p port; true on success.
    [[nodiscard]] bool connectTo(const char* address, int port) const {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<std::uint16_t>(port));
        ::inet_pton(AF_INET, address, &addr.sin_addr);
        return ::connect(s_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
    }

    /// Connects to 127.0.0.1:@p port; true on success.
    [[nodiscard]] bool connectToLoopback(int port) const { return connectTo("127.0.0.1", port); }

    /// Sets the send and receive timeouts of blocking calls to @p timeout.
    void setTimeouts(std::chrono::milliseconds timeout) const {
#ifdef _WIN32
        const auto value = static_cast<DWORD>(timeout.count());
#else
        timeval value{};
        value.tv_sec = static_cast<decltype(value.tv_sec)>(timeout.count() / 1000);
        value.tv_usec = static_cast<decltype(value.tv_usec)>((timeout.count() % 1000) * 1000);
#endif
        ::setsockopt(s_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&value),
                     sizeof(value));
        ::setsockopt(s_, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&value),
                     sizeof(value));
    }

    /// Sends all of @p bytes; false when the peer closed or a send failed.
    [[nodiscard]] bool sendAll(std::string_view bytes) const {
        while (!bytes.empty()) {
            const long long n = sendSome(s_, bytes.data(), bytes.size());
            if (n <= 0) {
                return false;
            }
            bytes.remove_prefix(static_cast<std::size_t>(n));
        }
        return true;
    }

    /// Everything received until the peer closes (or resets), or a receive timeout.
    /// @p closed says whether the peer closed.
    [[nodiscard]] std::string readAll(bool& closed) const {
        std::string out;
        char buffer[4096];
        for (;;) {
            const long long n = receiveSome(s_, buffer, sizeof(buffer));
            if (n > 0) {
                out.append(buffer, static_cast<std::size_t>(n));
                continue;
            }
            closed = n == 0 || lastWasReset();
            return out;
        }
    }

    /// Whether the peer reset the connection (an abortive close) rather than closed it; reads
    /// one byte, blocking until something arrives.
    [[nodiscard]] bool wasReset() const {
        char byte = 0;
        return receiveSome(s_, &byte, 1) < 0;
    }

    /// Whether the peer ended the connection (end of stream or a reset) within @p wait. Reads at
    /// most one byte; false when nothing arrived in time or a byte of data did.
    [[nodiscard]] bool endedWithin(std::chrono::milliseconds wait) const {
        if (!readableWithin(s_, wait)) {
            return false;
        }
        char byte = 0;
        return receiveSome(s_, &byte, 1) <= 0;
    }

    /// Whether something (data, end of stream or a reset) is waiting to be read now.
    [[nodiscard]] bool readableNow() const {
        return readableWithin(s_, std::chrono::milliseconds{0});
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
            const long long n = receiveSome(s_, buffer, sizeof(buffer));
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

/// A TCP connection to 127.0.0.1:@p port with 3 s send and receive timeouts.
class Connection : public Socket {
  public:
    /// Connects at once; see `connected`.
    explicit Connection(int port) {
        setTimeouts(std::chrono::seconds{3});
        connected_ = connectToLoopback(port);
    }

    /// Whether the connection was made.
    [[nodiscard]] bool connected() const { return connected_; }

  private:
    bool connected_ = false;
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

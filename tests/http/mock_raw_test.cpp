// Mock server tests that need a raw socket: request framings libcurl does not send.

#include "mock_test_helpers.h"

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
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
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace {

using namespace std::chrono_literals;
using mock_test::Running;
using nlohmann::json;

#ifdef _WIN32
using RawSocket = SOCKET;
constexpr RawSocket kNoSocket = INVALID_SOCKET;
void closeRaw(RawSocket s) { ::closesocket(s); }
/// Keeps Winsock started for the test process.
struct WinsockInit {
    WinsockInit() {
        WSADATA data{};
        ::WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WinsockInit() { ::WSACleanup(); }
    WinsockInit(const WinsockInit&) = delete;
    WinsockInit& operator=(const WinsockInit&) = delete;
};
const WinsockInit winsockInit;
#else
using RawSocket = int;
constexpr RawSocket kNoSocket = -1;
void closeRaw(RawSocket s) { ::close(s); }
#endif

/// A TCP connection to the mock with 3 s send and receive timeouts, closed on destruction.
class Connection {
  public:
    explicit Connection(std::uint16_t port) : s_(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) {
#ifdef _WIN32
        const DWORD timeout = 3000;
#else
        const timeval timeout{.tv_sec = 3, .tv_usec = 0};
#endif
        ::setsockopt(s_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout),
                     sizeof(timeout));
        ::setsockopt(s_, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout),
                     sizeof(timeout));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        connected_ = ::connect(s_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
    }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    ~Connection() {
        if (s_ != kNoSocket) {
            closeRaw(s_);
        }
    }
    [[nodiscard]] bool connected() const { return connected_; }

    /// Sends all of @p data; false when the peer closed or a send failed.
    bool sendAll(std::string_view data) const {
        while (!data.empty()) {
            const auto n = ::send(s_, data.data(), static_cast<int>(data.size()), 0);
            if (n <= 0) {
                return false;
            }
            data.remove_prefix(static_cast<std::size_t>(n));
        }
        return true;
    }

    /// Everything received until the peer closes (or resets), or the 3 s timeout.
    /// @p closed says whether the peer closed.
    std::string readAll(bool& closed) const {
        std::string out;
        char buf[4096];
        for (;;) {
            const auto n = ::recv(s_, buf, static_cast<int>(sizeof(buf)), 0);
            if (n > 0) {
                out.append(buf, static_cast<std::size_t>(n));
                continue;
            }
#ifdef _WIN32
            closed = n == 0 || ::WSAGetLastError() == WSAECONNRESET;
#else
            closed = n == 0 || errno == ECONNRESET;
#endif
            return out;
        }
    }

  private:
    RawSocket s_;
    bool connected_ = false;
};

/// The JSON body of a raw HTTP response (after the blank line).
json bodyOf(const std::string& response) {
    const auto end = response.find("\r\n\r\n");
    return end == std::string::npos ? json()
                                    : json::parse(response.substr(end + 4), nullptr, false);
}

constexpr std::string_view kChunkedMessage =
    "Send a Content-Length; chunked bodies are not accepted";

} // namespace

TEST(MockServer, RefusesChunkedBodies) {
    Running mock;
    for (const std::string_view coding : {"chunked", "Chunked", "gzip, chunked", "gzip"}) {
        const Connection c(mock.server.port());
        ASSERT_TRUE(c.connected());
        const auto start = std::chrono::steady_clock::now();
        ASSERT_TRUE(c.sendAll("POST /anything HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: " +
                              std::string(coding) +
                              "\r\nContent-Type: text/plain\r\n\r\n5\r\nhello\r\n0\r\n"
                              "X-Mock-Content-Type: a/b\r\n\r\n"));
        bool closed = false;
        const auto response = c.readAll(closed);
        EXPECT_LT(std::chrono::steady_clock::now() - start, 2s) << coding;
        EXPECT_TRUE(response.starts_with("HTTP/1.1 411 ")) << coding << "\n" << response;
        EXPECT_NE(response.find("Connection: close\r\n"), std::string::npos) << response;
        EXPECT_EQ(bodyOf(response), json({{"error", kChunkedMessage}})) << response;
        EXPECT_TRUE(closed) << coding;
    }

    // A 2 MB chunked body is refused before it is read: the answer comes at once and the
    // connection is closed while the client is still sending.
    const Connection big(mock.server.port());
    ASSERT_TRUE(big.connected());
    ASSERT_TRUE(big.sendAll(
        "PUT /pets/1 HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: chunked\r\n\r\n"));
    std::thread writer([&big] {
        const std::string chunk = "10000\r\n" + std::string(0x10000, 'x') + "\r\n";
        for (int i = 0; i < 32; ++i) { // 32 x 64 KB = 2 MB
            if (!big.sendAll(chunk)) {
                return;
            }
        }
        (void)big.sendAll("0\r\n\r\n");
    });
    const auto start = std::chrono::steady_clock::now();
    bool closed = false;
    const auto response = big.readAll(closed);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
    writer.join();
    EXPECT_TRUE(response.starts_with("HTTP/1.1 411 ")) << response.substr(0, 200);
    EXPECT_TRUE(closed);

    // The server still serves other requests, and identity is no transfer coding at all.
    const Connection identity(mock.server.port());
    ASSERT_TRUE(identity.connected());
    ASSERT_TRUE(identity.sendAll("POST /anything HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: "
                                 "identity\r\nContent-Length: 2\r\nConnection: close\r\n\r\nhi"));
    const auto ok = identity.readAll(closed);
    EXPECT_TRUE(ok.starts_with("HTTP/1.1 200 ")) << ok;
    EXPECT_EQ(bodyOf(ok)["body"], "hi") << ok;
}

TEST(MockServer, BodyWithoutLengthIsEmpty) {
    Running mock;
    const Connection c(mock.server.port());
    ASSERT_TRUE(c.connected());
    const auto start = std::chrono::steady_clock::now();
    // No Content-Length: the bytes after the headers are not a body (RFC 9112 §6.3).
    ASSERT_TRUE(
        c.sendAll("POST /anything HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\nhello"));
    bool closed = false;
    const auto response = c.readAll(closed);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 400ms);
    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 ")) << response;
    EXPECT_EQ(bodyOf(response)["body"], "") << response;
    EXPECT_TRUE(closed);
}

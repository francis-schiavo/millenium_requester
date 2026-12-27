// Mock server tests that need a raw socket: request framings libcurl does not send.

#include "mock_test_helpers.h"
#include "socket_test_helpers.h"

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <thread>

namespace {

using namespace std::chrono_literals;
using mock_test::Running;
using nlohmann::json;

using socket_test::Connection;

/// Keeps Winsock started for the test process (nothing on POSIX).
[[maybe_unused]] const socket_test::Network network;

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

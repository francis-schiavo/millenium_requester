#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace mr::core {

/// A single HTTP header; disabled headers are kept but not sent.
struct Header {
    std::string name;
    std::string value;
    bool enabled = true;
    bool operator==(const Header&) const = default;
};

/// Kind of request body.
enum class BodyKind : std::uint8_t { None, Json, Raw };

/// Request body. An empty `contentType` means `application/json` for Json
/// and `text/plain` for Raw.
struct Body {
    BodyKind kind = BodyKind::None;
    std::string text;
    std::string contentType;
    bool operator==(const Body&) const = default;
};

/// An HTTP request as authored by the user (variables not yet resolved).
struct Request {
    std::string method = "GET";
    std::string url;
    std::vector<Header> headers;
    Body body;
    bool operator==(const Request&) const = default;
};

/// Phase timings of a completed request.
struct Timings {
    std::chrono::microseconds dns{};
    std::chrono::microseconds connect{};
    std::chrono::microseconds tls{};
    std::chrono::microseconds firstByte{};
    std::chrono::microseconds total{};
};

/// An HTTP response.
struct Response {
    int status = 0;
    std::string reason;
    /// Protocol version the server answered with: "HTTP/1.0", "HTTP/1.1", "HTTP/2" or "HTTP/3";
    /// empty when unknown.
    std::string httpVersion;
    std::vector<Header> headers;
    std::string body;
    Timings timings;
};

} // namespace mr::core

#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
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
enum class BodyKind : std::uint8_t { None, Json, Raw, Form, Multipart, File };

/// One field of a URL-encoded form or multipart body. `isFile` is only meaningful for
/// multipart bodies; then `value` is a file path.
struct FormField {
    std::string name;
    std::string value;
    bool enabled = true;
    bool isFile = false;
    std::string contentType;
    bool operator==(const FormField&) const = default;
};

/// Request body. An empty `contentType` means `application/json` for Json
/// and `text/plain` for Raw.
struct Body {
    BodyKind kind = BodyKind::None;
    std::string text;
    std::string contentType;
    /// Fields of a Form or Multipart body.
    std::vector<FormField> fields;
    /// File sent as the body for the File kind.
    std::string filePath;
    bool operator==(const Body&) const = default;
};

/// Kind of authentication.
enum class AuthKind : std::uint8_t { Inherit, None, Basic, Bearer, ApiKey };

/// Where an API key is sent.
enum class ApiKeyIn : std::uint8_t { Header, Query };

/// Authentication settings; only the fields of the chosen kind are used.
struct Auth {
    AuthKind kind = AuthKind::Inherit;
    std::string username;
    std::string password;
    std::string token;
    std::string keyName;
    std::string keyValue;
    ApiKeyIn in = ApiKeyIn::Header;
    bool operator==(const Auth&) const = default;
};

/// How a proxy is chosen.
enum class ProxyMode : std::uint8_t { System, None, Manual };

/// Per-request options; an unset field inherits from the folder or collection.
struct Options {
    std::optional<bool> followRedirects;
    std::optional<int> timeoutMs;
    std::optional<bool> verifyTls;
    std::optional<std::string> clientCert;
    std::optional<std::string> clientKey;
    std::optional<std::string> clientKeyPassphrase;
    std::optional<ProxyMode> proxy;
    std::optional<std::string> proxyUrl;
    bool operator==(const Options&) const = default;
};

/// An HTTP request as authored by the user (variables not yet resolved).
struct Request {
    std::string method = "GET";
    std::string url;
    std::vector<Header> headers;
    Body body;
    Auth auth;
    Options options;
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
    /// True when the body was cut at the client's size cap (`mr::http::kMaxResponseBytes`);
    /// `body` then holds the first bytes only.
    bool truncated = false;
};

} // namespace mr::core

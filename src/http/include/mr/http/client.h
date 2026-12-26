#pragma once

/// @file
/// Blocking HTTP client built on libcurl.

#include "mr/core/cookies.h"
#include "mr/core/model.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mr::http {

/// Which HTTP protocol version to ask for.
enum class HttpVersion : std::uint8_t {
    /// HTTP/2 over TLS (negotiated through ALPN), HTTP/1.1 for plain http.
    Auto,
    /// Always HTTP/1.1.
    Http1_1,
    /// HTTP/2, also over plain http (prior knowledge).
    Http2
};

/// Largest response body kept, in bytes (200 MB). Past it the transfer is aborted and the response
/// is returned with `Response::truncated` set.
inline constexpr std::size_t kMaxResponseBytes = std::size_t{200} * 1000 * 1000;

/// Per-request transport options.
struct SendOptions {
    /// Follow 3xx redirects.
    bool followRedirects = true;
    /// Most redirects to follow; `-1` means unlimited.
    int maxRedirects = 10;
    /// Overall timeout for the whole transfer; `0` means no timeout.
    std::chrono::milliseconds timeout{30000};
    /// Protocol version to request.
    HttpVersion httpVersion = HttpVersion::Auto;
    /// Verify the server's TLS certificate and host name.
    bool verifyTls = true;
    /// Client certificate file (PEM, or anything libcurl accepts); empty means none.
    std::string clientCert;
    /// Private key file of the client certificate; empty when the certificate file has it.
    std::string clientKey;
    /// Passphrase of the private key; empty means none.
    std::string clientKeyPassphrase;
    /// How a proxy is chosen.
    enum class Proxy : std::uint8_t {
        /// libcurl's environment-variable handling on every platform: `http_proxy`, `https_proxy`,
        /// `all_proxy` and `no_proxy` (upper-case variants too). The operating system's proxy
        /// settings are not consulted.
        System,
        /// Never use a proxy, whatever the environment says.
        None,
        /// Use `proxyUrl`.
        Manual
    };
    /// Proxy selection.
    Proxy proxy = Proxy::System;
    /// Proxy URL for `Proxy::Manual`, e.g. `http://127.0.0.1:8080`.
    std::string proxyUrl;
    /// Most body bytes kept; the default is `kMaxResponseBytes`. Lowered by tests only.
    std::size_t maxResponseBytes = kMaxResponseBytes;
    /// The cookie jar to start from. The transfer always runs with libcurl's cookie engine on:
    /// these cookies are sent where they match (redirects included) and `Set-Cookie` headers are
    /// added to them in memory. Nothing is read from or written to disk.
    std::vector<core::Cookie> cookies;
};

/// Message of a cancelled transfer (`ErrorKind::Cancelled`); the one wording for any cancel.
inline constexpr std::string_view kCancelledMessage = "Request cancelled";

/// Classification of a failed request.
enum class ErrorKind : std::uint8_t {
    None,
    Cancelled,
    Timeout,
    Resolve,
    Connect,
    Tls,
    InvalidUrl,
    Other
};

/// Outcome of `send`. `response` is set if and only if `error == ErrorKind::None`.
struct SendResult {
    /// The response, when the request succeeded.
    std::optional<core::Response> response;
    /// Failure classification, `None` on success.
    ErrorKind error = ErrorKind::None;
    /// Human-readable failure description; empty on success.
    std::string message;
    /// The whole jar after the transfer (the cookies passed in, changed by every response of the
    /// transfer, redirects included). Empty when the request failed.
    std::vector<core::Cookie> cookies;
};

/// Cooperative cancellation flag shared between a sender and a canceller thread.
class CancelToken {
  public:
    /// Requests cancellation; safe to call from any thread.
    void cancel() noexcept { cancelled_.store(true, std::memory_order_relaxed); }

    /// Whether cancellation has been requested.
    [[nodiscard]] bool isCancelled() const noexcept {
        return cancelled_.load(std::memory_order_relaxed);
    }

  private:
    std::atomic<bool> cancelled_{false};
};

/// Whether the linked libcurl was built with HTTP/2. Without it `HttpVersion::Auto` uses
/// HTTP/1.1 and `HttpVersion::Http2` fails with `ErrorKind::Other`.
bool http2Available();

/// Sends `request` and blocks until it completes, fails or is cancelled.
///
/// A URL without a scheme gets `http://` prepended. Disabled headers are not sent. Form,
/// multipart and file bodies are built here; a file that cannot be read fails the request with
/// `ErrorKind::Other` and "Cannot read file <path>: <reason>" before anything is sent; so does a
/// client certificate or key ("Cannot read client certificate <path>: <reason>", "Cannot read
/// client key <path>: <reason>"). On Windows both are read here and passed to libcurl as blobs.
/// A body longer than `SendOptions::maxResponseBytes` aborts the transfer cleanly: the response
/// keeps the first bytes, `truncated` is set and the error is `None`, unless `cancel` was set by
/// then (`ErrorKind::Cancelled`).
/// Thread-safe: every call uses its own libcurl handle.
/// @param request what to send
/// @param options transport options
/// @param cancel checked during the transfer; cancelling aborts it promptly
SendResult send(const core::Request& request, const SendOptions& options,
                const CancelToken& cancel);

} // namespace mr::http

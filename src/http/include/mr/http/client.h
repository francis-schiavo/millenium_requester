#pragma once

/// @file
/// Blocking HTTP client built on libcurl.

#include "mr/core/model.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace mr::http {

/// Per-request transport options.
struct SendOptions {
    /// Follow 3xx redirects.
    bool followRedirects = true;
    /// Overall timeout for the whole transfer.
    std::chrono::milliseconds timeout{30000};
    /// Verify the server's TLS certificate and host name.
    bool verifyTls = true;
};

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

/// Sends `request` and blocks until it completes, fails or is cancelled.
///
/// A URL without a scheme gets `http://` prepended. Disabled headers are not sent.
/// Thread-safe: every call uses its own libcurl handle.
/// @param request what to send
/// @param options transport options
/// @param cancel checked during the transfer; cancelling aborts it promptly
SendResult send(const core::Request& request, const SendOptions& options,
                const CancelToken& cancel);

} // namespace mr::http

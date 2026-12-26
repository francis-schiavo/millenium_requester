#pragma once

/// @file
/// The OAuth 2.0 callback listener on 127.0.0.1 and the callback-URL helpers.

#include "mr/http/client.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace mr::http {

/// What `listenForCallback` listens for.
struct CallbackOptions {
    /// Port to bind on 127.0.0.1; 0 lets the operating system choose a free one.
    int port = 0;
    /// The callback path the reply must use, e.g. `/callback`.
    std::string path = "/callback";
    /// The `state` value the reply must carry.
    std::string state;
    /// How long to wait for the reply in all (5 minutes).
    std::chrono::milliseconds timeout{std::chrono::minutes(5)};
    /// How long one connection may take to send its request head (5 seconds).
    std::chrono::milliseconds readTimeout{5000};
    /// Most bytes of request line and headers read per connection (8 KB).
    std::size_t maxHeadBytes = 8192;
};

/// Outcome of `listenForCallback`.
///
/// Success: only `code` is set. Provider error: `error` and `errorDescription` are set and
/// `message` is `Login failed: <error>: <error_description>`. Failure to listen, timeout or
/// cancel: only `message` is set.
struct CallbackResult {
    /// The authorization code, on success.
    std::string code;
    /// The provider's `error` parameter.
    std::string error;
    /// The provider's `error_description` parameter.
    std::string errorDescription;
    /// The failure message; empty on success.
    std::string message;
};

/// Message when the overall wait ends without a reply (fixed text, whatever the timeout).
inline constexpr std::string_view kLoginTimedOutMessage = "Login timed out after 5 minutes";

/// Page text answered to the browser after a good reply.
inline constexpr std::string_view kLoginCompleteText =
    "Login complete. You can close this tab and return to Millenium Requester.";

/// Listens on `127.0.0.1:<port>` for the browser's redirect after an Authorization Code login
/// and blocks until it arrives, fails, times out or is cancelled.
///
/// Binds 127.0.0.1 only (never any address), then calls @p onListening with the actual port
/// before waiting. Connections are served concurrently (one poll loop), so an idle connection
/// (a browser's preconnect) or a `/favicon.ico` request never delays the real reply. Each
/// connection may send at most `maxHeadBytes` of request head (else `431` and close) within
/// `readTimeout` (else it is closed); every response closes its connection.
///
/// `GET <path>?...` with the expected `state` and a `code` answers `200` with a built-in page
/// (`text/html; charset=utf-8`, no external resources, no script) and returns the code; with an
/// `error` it answers a page saying the login failed and returns the error. Another path gives
/// `404`, another method `405`, a wrong or missing `state` (or no `code`) `400`; these keep
/// waiting. A port in use (also on `0.0.0.0`) gives `Port <port> is in use; change the Callback
/// URL`, one this process may not bind `Port <port> needs administrator rights; change the
/// Callback URL`; the overall
/// `timeout` gives `kLoginTimedOutMessage`; @p cancel (checked at least every 100 ms) gives
/// `kCancelledMessage`. Connections it drops while the client keeps them open are closed
/// abortively (no TIME_WAIT on the port). Waiting that keeps failing after the bind gives
/// `Cannot listen for the login reply: <reason>`.
/// @param options port, path, state and limits
/// @param cancel cancels the wait from another thread
/// @param onListening called once with the bound port; may be empty
CallbackResult listenForCallback(const CallbackOptions& options, const CancelToken& cancel,
                                 const std::function<void(int port)>& onListening);

/// Where a callback URL points.
struct CallbackTarget {
    /// Whether the listener can serve it (`http` on `127.0.0.1` or `localhost`).
    bool local = true;
    /// The port; 80 when a local URL has none; 0 for an empty URL or an explicit `:0` (any free
    /// port).
    int port = 0;
    /// The path, `/` when the URL has none.
    std::string path = "/callback";
};

/// Parses a callback URL. Empty gives `{true, 0, "/callback"}`; `http://127.0.0.1:<port>/<path>`
/// or `http://localhost:<port>/<path>` (no port means 80) is local; anything else (`https`,
/// another host, user info, a bad port) is not local. The query and fragment are ignored.
/// @param callbackUrl the configured callback URL, variables already resolved
CallbackTarget parseCallbackUrl(std::string_view callbackUrl);

/// The authorization code in a redirect URL the user pasted.
///
/// Returns the `code` parameter when the URL's `state` equals @p state. Otherwise returns
/// nullopt and sets @p message to `Login failed: <error>: <error_description>` when the URL has an
/// `error` parameter, else to `The pasted URL has no code for this login`.
/// @param url the pasted URL (surrounding whitespace is ignored)
/// @param state the `state` sent in the authorization request
/// @param message set on failure; left unchanged on success
std::optional<std::string> codeFromRedirectUrl(std::string_view url, std::string_view state,
                                               std::string& message);

} // namespace mr::http

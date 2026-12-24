# mr_http

**Owns:** executing one HTTP request with libcurl (`client.h`): redirects, timeout, TLS
verification, client certificates, proxies (System = the `http_proxy`/`https_proxy`/`all_proxy`/`no_proxy` environment variables, never the OS settings; None; Manual URL), form, multipart and file bodies
(files are checked before anything is sent), phase timings, a 200 MB cap on the response body (`kMaxResponseBytes`: the transfer is aborted
and the response is returned with `truncated` set), cancellation, error classification, and a per-request cookie jar (`SendOptions::cookies` in,
`SendResult::cookies` out; libcurl's cookie engine in memory, nothing on disk).

**Must not:** include or link Qt, or know about the UI. It is the only module that may touch the
network: the user's own requests, the token requests of the OAuth2 auth they configured, and the
callback listener on 127.0.0.1.

**Public entry points** (`include/mr/http/client.h`, namespace `mr::http`): `send` (blocking,
thread-safe), `SendOptions`, `SendResult`, `ErrorKind`, `CancelToken`; the OAuth 2.0 protocol
(`include/mr/http/oauth2.h`): `pkceVerifier`, `pkceChallenge` (S256), `oauthState`, `authorizationUrl`,
`requestToken` (client credentials, authorization code exchange, refresh; 1 MB response cap,
no cookies) and `parseTokenResponse`; the OAuth 2.0 callback listener
(`include/mr/http/callback_listener.h`): `listenForCallback`, `parseCallbackUrl`,
`codeFromRedirectUrl`.

**Callback listener:** `listenForCallback` blocks (run it off the UI thread) while it waits for the
browser's redirect after an Authorization Code login. It uses plain sockets (Winsock, `ws2_32`, on
Windows) and binds `127.0.0.1` only, on the callback URL's port or a free one (0); a port that
cannot be bound gives `Port <port> is in use; change the Callback URL` (Windows binds with
`SO_EXCLUSIVEADDRUSE`, POSIX with `SO_REUSEADDR`, which only allows ports with `TIME_WAIT`
connections, never `SO_REUSEPORT`). One poll loop serves up to 16 connections at once, so an idle
preconnect or a `/favicon.ico` request never delays the real reply; a local process holding 16 idle
connections can still delay it by up to 5 seconds at a time. Connections the listener drops while
the client keeps them open (idle ones after the reply, all of them on cancel or timeout, a slow
one) are closed abortively (`SO_LINGER` 0), so a fixed port can be bound again at once. If waiting
itself keeps failing after the port was bound, it stops with `Cannot listen for the login reply:
<reason>`. Each connection may send at most 8 KB of request line and headers
(`431` and close) within 5 seconds (else it is closed); every response closes the connection.
`GET <path>` with the expected `state` and a `code` answers a built-in page (`Login complete. You
can close this tab and return to Millenium Requester.`; no external resources, no script,
`Content-Security-Policy: default-src 'none'`) and returns the code; with an `error` it answers a
failure page and returns `Login failed: <error>: <error_description>` (each cut to 200
characters). Another path gives `404`, another method `405`, a wrong or missing `state` or no
`code` `400`, and it keeps waiting. It stops on the cancel token (checked every 100 ms, message
`Request cancelled`, the same as a cancelled send) and after 5 minutes (`Login timed out after 5
minutes`). `parseCallbackUrl` says whether a callback URL can use the listener (`http` on
`127.0.0.1` or `localhost`); `codeFromRedirectUrl` reads the code from a pasted redirect URL
(`The pasted URL has no code for this login` otherwise).

**Test:** `build/dev/tests/mr_http_tests` (sources in `tests/http`). Tests talk to the in-process
server in `tests/support/test_server.h` on 127.0.0.1, never the internet.

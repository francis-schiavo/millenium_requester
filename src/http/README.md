# mr_http

**Owns:** executing one HTTP request with libcurl (`client.h`): redirects, timeout, TLS
verification, client certificates, proxies (System = the `http_proxy`/`https_proxy`/`all_proxy`/`no_proxy` environment variables, never the OS settings; None; Manual URL), form, multipart and file bodies
(files are checked before anything is sent), phase timings, a 200 MB cap on the response body (`kMaxResponseBytes`: the transfer is aborted
and the response is returned with `truncated` set), cancellation, error classification, and a per-request cookie jar (`SendOptions::cookies` in,
`SendResult::cookies` out; libcurl's cookie engine in memory, nothing on disk).

**Must not:** include or link Qt, or know about the UI. It is the only module that may touch the
network.

**Public entry points** (`include/mr/http/client.h`, namespace `mr::http`): `send` (blocking,
thread-safe), `SendOptions`, `SendResult`, `ErrorKind`, `CancelToken`; the OAuth 2.0 protocol
(`include/mr/http/oauth2.h`): `pkceVerifier`, `pkceChallenge` (S256), `oauthState`, `authorizationUrl`,
`requestToken` (client credentials, authorization code exchange, refresh; 1 MB response cap,
no cookies) and `parseTokenResponse`.

**Test:** `build/dev/tests/mr_http_tests` (sources in `tests/http`). Tests talk to the in-process
server in `tests/support/test_server.h` on 127.0.0.1, never the internet.

# mr_http

**Owns:** executing one HTTP request with libcurl (`client.h`): redirects, timeout, TLS
verification, client certificates, proxies (System = the `http_proxy`/`https_proxy`/`all_proxy`/`no_proxy` environment variables, never the OS settings; None; Manual URL), form, multipart and file bodies
(files are checked before anything is sent), phase timings, a 200 MB cap on the response body (`kMaxResponseBytes`: the transfer is aborted
and the response is returned with `truncated` set), cancellation, error classification, and a per-request cookie jar (`SendOptions::cookies` in,
`SendResult::cookies` out; libcurl's cookie engine in memory, nothing on disk).

**Must not:** include or link Qt, or know about the UI. It is the only module that may touch the
network: the user's own requests, the token requests of the OAuth2 auth they configured, the
callback listener on 127.0.0.1 and the mock server on 127.0.0.1.

**Public entry points** (`include/mr/http/client.h`, namespace `mr::http`): `send` (blocking,
thread-safe), `SendOptions`, `SendResult`, `ErrorKind`, `CancelToken`; the OAuth 2.0 protocol
(`include/mr/http/oauth2.h`): `pkceVerifier`, `pkceChallenge` (S256), `oauthState`, `authorizationUrl`,
`requestToken` (client credentials, authorization code exchange, refresh; 1 MB response cap,
no cookies) and `parseTokenResponse`; the OAuth 2.0 callback listener
(`include/mr/http/callback_listener.h`): `listenForCallback`, `parseCallbackUrl`,
`codeFromRedirectUrl`; the mock server (`include/mr/http/mock_server.h`): `MockServer`,
`MockStart`, `kMockDefaultPort` (8086).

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

**Mock server:** `MockServer` serves the sample requests on `127.0.0.1` only, built on
cpp-httplib (plain HTTP; no TLS, zlib or Brotli; linked privately, its headers stay in
`mock_server.cpp`). It starts only when asked, runs on its own threads, runs no scripts, reads and
writes no files and makes no outgoing connections. `start(port)` returns once it listens; a busy port
gives `Port <port> is in use; change it in Preferences` (POSIX binds with `SO_REUSEADDR`, never
httplib's default `SO_REUSEPORT`; Windows with `SO_EXCLUSIVEADDRUSE`), any other failure `Cannot
start the mock server: <reason>`. Port 0 picks a free port (tests only; the app never offers it).
`stop()` (also the destructor) wakes every `/delay` wait (answered `503`) and returns within about a
second (socket read and write timeouts are 0.5 s). Request bodies above 1 MB get `413`
(`{"error": "The request body is larger than 1 MB"}`); an error status without a body (for example
`/status/418`, or httplib's own `400`) gets `{"error": "<reason phrase>"}` (`Status <code>` for a
code without a known phrase); a `1xx` from `/status/{code}` is sent and the connection closed at
once, since it cannot be a final response. A request line over 8192 bytes gets `414`
(`{"error": "URI Too Long"}`). Routing never runs a regular expression over the path (a long path
cannot exhaust a thread's stack). A JSON body is parsed only through `detail::parseJsonLimited`:
nested deeper than 64 levels it gets `400` (`{"error": "JSON nested deeper than 64 levels"}`).
On macOS (BSD `SO_REUSEADDR`) and on Windows, binding `127.0.0.1:<port>` succeeds while another app
listens on `0.0.0.0:<port>`, so no "in use" message is shown and the mock takes that app's loopback
traffic on the port (same as the callback listener). Requests are served by httplib's worker pool
(at least 8 threads); eight `/delay/10` at once hold other requests back for up to 10 s.

The routes are the pure function `detail::route` (`src/mock_routes.h`), which the tests call
directly. Every route answers every method (GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS, TRACE;
CONNECT reaches the routes and gets `400 Invalid path`). Methods outside httplib's list, such as
`PROPFIND`, get `400` (`{"error": "Bad Request"}`) before routing:

| Route | Answer |
|---|---|
| `/anything`, `/anything/...` | JSON echo: `method`, `url`, `args` (query), `headers` (names lower case, repeats joined with `, `), `body`, `json` (parsed for a JSON content type, else `null`), `form` (URL-encoded or multipart text fields), `files` (multipart file parts). A name given once is a string, repeated an array. |
| `/status/{code}` | That status (100–599), no body. |
| `/delay/{s}` | The `/anything` echo after `s` seconds (0–10). |
| `/bytes/{n}` | `n` bytes (0–1048576), `application/octet-stream`, the same bytes on every call. |
| `/json`, `/xml`, `/html` | A fixed document of that type. |
| `/basic-auth/{user}/{pass}` | `200` with `authenticated` and `user` when Basic credentials match, else `401` with `WWW-Authenticate: Basic realm="mock"`. |
| `/bearer` | `200` with the token for any `Authorization: Bearer <token>`, else `401` with `WWW-Authenticate: Bearer`. |
| `/api-key` | `200` for `X-API-Key: mock-key`, `403` for another key, `401` without the header. |
| `/cookies` | The `Cookie` header as `{"cookies": {...}}`. |
| `/cookies/set?name=value` | `302` to `/cookies` with `Set-Cookie: name=value; Path=/` per pair. |
| `/cookies/delete?name` | `302` to `/cookies` with an expired `Set-Cookie` per name. |
| `/redirect/{n}` | `302` to `/redirect/{n-1}`; `/redirect/1` goes to `/anything` (1–10). |
| `/redirect-to?url=<path>` | `302` to the path; only a path on the mock (starts with one `/`, printable ASCII, no `\`). |

Bad input (a number out of range or not a plain number, a malformed `%`, an empty, `.` or `..` path
segment, a control character, a cookie name or value that is not allowed, a `redirect-to` URL that
leaves the mock) gives a `4xx` with `{"error": "..."}`. Any other path gives `404` with `error` and
`routes`, the list of routes.

**Test:** `build/dev/tests/mr_http_tests` (sources in `tests/http`). Tests talk to the in-process
server in `tests/support/test_server.h` on 127.0.0.1, never the internet.

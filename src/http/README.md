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
Windows) and binds `127.0.0.1` only, on the callback URL's port or a free one (0); a port in use
gives `Port <port> is in use; change the Callback URL` (Windows binds with
`SO_EXCLUSIVEADDRUSE`, POSIX with `SO_REUSEADDR`, which only allows ports with `TIME_WAIT`
connections, never `SO_REUSEPORT`), and a port the process may not bind (`EACCES`, below 1024 on
Linux) gives `Port <port> needs administrator rights; change the Callback URL`, and any other bind
error gives `Cannot listen for the login reply: <reason>`. Before the real
bind, `detail::probeWildcardPort` (`src/port_probe.h`, shared with the mock server) binds a probe
socket on `0.0.0.0:<port>` without `listen()` and closes it at once (`SO_REUSEADDR` on POSIX, no
option on Windows), so a program listening on the wildcard address counts as in use on every
platform. One poll loop serves up to 16 connections at once, so an idle
preconnect or a `/favicon.ico` request never delays the real reply; at the limit a new connection closes the
oldest idle one (still reading, nothing received), and is refused only when none is idle. Every
failed poll waits one poll slice (100 ms) before the next, so a failure cannot spin. Connections the listener drops while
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
writes no files and makes no outgoing connections. `start(port)` returns once it listens; a busy
port gives `Port <port> is in use; change it in Preferences` (also one held on `0.0.0.0`, found by
the same probe as the callback listener's), a port the process may not bind `Port <port> needs
administrator rights; change it in Preferences`, any other failure `Cannot start the mock server:
<reason>`. POSIX binds with `SO_REUSEADDR` (never httplib's default `SO_REUSEPORT`,
which would let a second server share the port). Windows binds with no option: its default refuses
a port another socket listens on and is not blocked by `TIME_WAIT`, whereas `SO_EXCLUSIVEADDRUSE`
would refuse the port while connections the old server accepted are still closing (a false "in
use" right after a stop) and `SO_REUSEADDR` would let a second listener share it. Port 0 picks a free port (tests only; the app never offers it).
`stop()` (also the destructor) wakes every `/delay` wait (answered `503`) and returns within about a
second (socket read and write timeouts are 0.5 s). Request bodies above 1 MB get `413`
(`{"error":"The request body is larger than 1 MB"}`). A request with a `Transfer-Encoding` other
than `identity` (such as `chunked`) gets `411`
(`{"error":"Send a Content-Length; chunked bodies are not accepted"}`) before any of its body is
read, and the connection is closed (httplib would read a chunked body without the 1 MB limit).
A connection left with unread request bytes (that `411`, a `413`) is closed gracefully: FIN first,
then what the client still sends is read and discarded until it closes, for at most 200 ms and
16 MB, so no reset (which on Windows drops the reply the client has not read) races the reply. A
POST, PUT or PATCH without `Content-Length` has no body (RFC 9112) and is routed with
`Content-Length: 0`, which the echo shows. An error status without a body (for example
`/status/418`, or httplib's own `400`) gets `{"error":"<reason phrase>"}` (`Status <code>` for a
code without a known phrase); a `1xx` from `/status/{code}` is sent and the connection closed at
once, since it cannot be a final response. A request line over 8192 bytes gets `414`
(`{"error":"URI Too Long"}`). Routing never runs a regular expression over the path (a long path
cannot exhaust a thread's stack). Every body reaches the routes as the raw bytes sent: the server hides each `Content-Type` from
httplib while it reads the body (httplib would parse a multipart body into its own fields and leave
the body empty, and refuse a URL-encoded body above 8 KB) and puts it back before routing; a
client header named `X-Mock-Content-Type`, the name used for this, is dropped. A JSON body is parsed only through `detail::parseJsonLimited`:
nested deeper than 64 levels it gets `400` (`{"error":"JSON nested deeper than 64 levels"}`).
Requests are served by httplib's worker pool
(at least 8 threads). At most 4 `/delay` requests wait at once (`detail::kMockMaxConcurrentDelays`),
so delays never hold every worker; a fifth gets `503` at once
(`{"error":"Too many delayed requests at once (at most 4); try again later"}`).

The routes are the pure function `detail::route` (`src/mock_routes.h`), which the tests call
directly. Every route answers every method (GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS, TRACE;
CONNECT reaches the routes and gets `400 Invalid path`). Methods outside httplib's list, such as
`PROPFIND`, get `400` (`{"error":"Bad Request"}`) before routing:

| Route | Answer |
|---|---|
| `/anything`, `/anything/...` | JSON echo: `method`, `url`, `args` (query), `headers` (names lower case, repeats joined with `, `), `body`, `json` (parsed for a JSON content type, else `null`), `form` (URL-encoded or multipart text fields), `files` (multipart file parts). A name given once is a string, repeated an array. |
| `/status/{code}` | That status (100–599), no body. |
| `/delay/{s}` | The `/anything` echo after `s` seconds (0–10). |
| `/bytes/{n}` | `n` bytes (0–1048576), `application/octet-stream`, the same bytes on every call. |
| `/json`, `/xml`, `/html` | A fixed document of that type. |
| `/basic-auth/{user}/{pass}` | `200` with `authenticated` and `user` when Basic credentials match, else `401` with `WWW-Authenticate: Basic realm="mock"`. |
| `/bearer` | `200` with the token for any `Authorization: Bearer <token>`, else `401` with `WWW-Authenticate: Bearer`. It does not check that the token was issued by `/oauth/token`. |
| `/api-key` | `200` for `X-API-Key: mock-key`, `403` for another key, `401` without the header. |
| `/cookies` | The `Cookie` header as `{"cookies": {...}}`. |
| `/cookies/set?name=value` | `302` to `/cookies` with `Set-Cookie: name=value; Path=/` per pair. |
| `/cookies/delete?name` | `302` to `/cookies` with an expired `Set-Cookie` per name. |
| `/redirect/{n}` | `302` to `/redirect/{n-1}`; `/redirect/1` goes to `/anything` (1–10). |
| `/redirect-to?url=<path>` | `302` to the path; only a path on the mock (starts with one `/`, printable ASCII, no `\`). |
| `/oauth/authorize` | `GET`; another method gets `405`. Approves at once (no login page): `302` to `redirect_uri` with `code` and `state` (added after `&` when `redirect_uri` has a query). Needs `client_id=mock-client` and a loopback `redirect_uri` (`http://127.0.0.1[:port]` or `http://localhost[:port]`, scheme and host in any case, then nothing, a path or a query; printable ASCII, no `\`, `#` or user info), each once; otherwise `400` (`invalid_request`), never a redirect (RFC 6749 §4.1.2.1). Once both are valid, other errors go back to `redirect_uri` with `error`, `error_description` and `state`: `unsupported_response_type` for a `response_type` other than `code`; `invalid_request` for a missing or repeated `response_type`, a repeated `scope` or `state` (`state` is then not sent back), or a missing or `plain` PKCE challenge (only `code_challenge_method=S256` with a 43-character `code_challenge`). `HEAD` checks the request the same way but issues no code: `200` without a body when it is valid. |
| `/oauth/token` | `POST`, `application/x-www-form-urlencoded`, every parameter at most once. Client `mock-client` / `mock-secret` by Basic (`base64(urlencode(id):urlencode(secret))`) or by `client_id` and `client_secret` in the body, not both. Grants `client_credentials`, `authorization_code` (with `code`, `redirect_uri`, `code_verifier`) and `refresh_token`. Success: `{"access_token":"...","token_type":"Bearer","expires_in":3600,"refresh_token":"...","scope":"..."}` (no `refresh_token` for client credentials; `scope` only when one was asked for), `Cache-Control: no-store`. |
| `/pets` | `GET` (or `HEAD`): every pet in id order, `[{"id":1,"name":"Rex","tag":"dog"}]`. `POST` a JSON object with `name` (string, 1–200 characters) and optional `tag` (string, at most 200 characters; other members are ignored): `201`, the pet and `Location: /pets/<id>`. Ids start at 1 and are never reused until the server restarts. |
| `/pets/{id}` | `GET` the pet, `PUT` (same body as `POST`) replaces it (a `tag` left out is removed), `DELETE` gives `204`. An unknown id gives `404` (`No pet with id <id>`). |

**OAuth 2.0:** tokens and codes are opaque random strings (`oauthState()` twice). Errors follow
RFC 6749: `{"error":"<code>","error_description":"..."}` with `Cache-Control: no-store`:
`invalid_client` (`401`, `WWW-Authenticate: Basic realm="mock"`; `The mock server's client is
mock-client with the secret mock-secret`; a public client without a secret is refused too),
`invalid_grant` (`400`; a code that is unknown, used, older than 10 minutes, or issued for another
`redirect_uri` or `code_challenge`; a refresh token that is unknown or was used),
`unsupported_grant_type` (`400`) and `invalid_request` (`400`; a missing or repeated parameter,
another content type, two client authentications; `405` with `Allow: POST` for another method).
A code is spent by its first exchange, even a failed one (a request refused before the code is
looked up, such as a wrong client or a missing or repeated parameter, leaves it unspent); refresh
tokens rotate (each refresh returns a new one and spends the old). At most 1,000 codes and 1,000
refresh tokens are kept (the oldest is dropped), so a loop cannot grow memory. Access tokens are
not stored.

**Pets:** at most 1,000 pets (`409`, `The mock server holds at most 1000 pets; delete some or
restart it`). A body that is not a JSON object gives `400` `The body must be a JSON object with a
name`; a bad `name` `name must be a string of 1 to 200 characters`; a bad `tag` `tag must be a
string of at most 200 characters`; an id that is not a whole number from 1 `The pet id must be a
positive whole number`. Other methods give `405` with `Allow`. Everything (pets, codes, refresh
tokens, the next id) is emptied on every start.

JSON bodies are compact (no indentation), so an echo is never much larger than the request.

Bad input (a number out of range or not a plain number, a malformed `%`, an empty, `.` or `..` path
segment, a control character, a cookie name or value that is not allowed, a `redirect-to` URL that
leaves the mock) gives a `4xx` with `{"error":"..."}`. Any other path gives `404` with `error` and
`routes`, the list of routes.

**Test:** `build/dev/tests/mr_http_tests` (sources in `tests/http`). Tests talk to the in-process
server in `tests/support/test_server.h` on 127.0.0.1, never the internet.

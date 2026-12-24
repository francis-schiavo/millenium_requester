# OAuth2 auth — design

Part of Plan 8 (item 5 in `2026-12-23-plan-8-learnability-design.md`). Maintainer decisions dated
2026-12-23.

## Intent

Today an API behind OAuth2 means fetching a token by hand (another request, a script, copy and
paste) and pasting it into a Bearer auth. Postman solves this with an OAuth 2.0 auth type: set it
once on the collection or a folder, press **Get New Access Token**, and every request below sends
the token, refreshing it when it expires. The maintainer wants the same: "a simpler way to add
OAuth2 authentication on the collections, same way Postman handles it".

## Goals

1. A new auth kind, **OAuth 2.0**, available wherever auth is set today (collection, folder,
   request) and inherited the same way.
2. Two grant types (maintainer): **Client Credentials** and **Authorization Code with PKCE**.
3. **Get New Access Token** fetches a token; Authorization Code opens the system browser and catches
   the reply on a short-lived listener on 127.0.0.1 (maintainer's pick of three approaches).
4. Send and Run folder use the saved token, refresh it with its refresh token, and for Client
   Credentials fetch a new one by themselves.
5. Tokens stay on this machine, in `*.local.yaml`, never in tracked files, history or exports.
6. OpenAPI import turns `oauth2` security schemes with these flows into OAuth 2.0 auth.

## Non-goals

- Other grant types: Password, Implicit, Device Code, JWT bearer, SAML (backlog if asked).
- Extra token or authorization parameters (`audience`, `resource`, `prompt`); a token prefix other
  than `Bearer`; sending the token in the query string or body.
- OpenID Connect discovery (`.well-known`), ID token validation, token revocation.
- Retrying a request after a 401 with a fresh token.
- An embedded browser.
- Scripts reading or setting the token.

## Anti-goals

- A token, refresh token, client secret, authorization code or PKCE verifier in a tracked file, the
  history, an export, a log, a tooltip, the completion popup or a script.
- The browser or the listener starting without the user pressing **Get New Access Token**.
- A listener reachable from another machine, or one that serves anything but the one reply page.
- Send blocking the UI while a token is fetched.

## Constraints

From AGENTS.md: no Qt below `mr_ui`; no network outside `mr_http`; tests only on 127.0.0.1; network
calls off the UI thread; files written atomically and only when their meaning changes; the app
never overwrites a file it did not write (an unparsable `*.local.yaml` is kept); secrets only in
`*.local.yaml`; history empties typed credentials; OpenAPI import never stores a credential value,
export never writes auth values; variable names are snake_case; every quoted limit or message
matches the code.

AGENTS.md changes this work makes:

- "No network access outside `mr_http`, and none except the user's own requests" becomes "...
  except the user's own requests and the token requests of the OAuth2 auth they configured".
- New rule: "The OAuth2 callback listener (`mr_http`) starts only when the user presses Get New
  Access Token for an Authorization Code auth, binds 127.0.0.1 only, serves only the reply page,
  and stops after the first reply that carries the expected `state`, on Cancel, or after 5 minutes.
  The app opens the browser only then, and only at the auth URL the user configured."

## Approaches considered

1. **System browser + loopback listener** (chosen). The standard for native apps (RFC 8252):
   works with Google, Microsoft, Okta, Auth0, Keycloak. Costs a small listener in `mr_http` and a
   new AGENTS.md rule. A "paste the redirect URL" box covers providers that allow only a fixed
   HTTPS redirect.
2. **Embedded browser (Qt WebEngine)**: no listener, but about 150 MB of Chromium, and Google
   refuses embedded user agents. Rejected.
3. **Paste only**: no listener at all, but every login means copying a URL back by hand.
   Kept only as the fallback inside 1.

## Design

### Model and file format

`core::AuthKind` gains `OAuth2`; `core::Auth` gains the OAuth2 fields (shape left to the builder,
for example a nested `OAuth2Settings`). In YAML, `kind: oauth2` with these keys (camelCase like the
rest of the format):

| Key | Meaning | Default (not written) |
|---|---|---|
| `grant` | `client_credentials` or `authorization_code` | `client_credentials` |
| `authUrl` | Authorization endpoint (Authorization Code only) | empty |
| `tokenUrl` | Token endpoint | empty |
| `clientId` | Client ID | empty |
| `clientSecret` | Client secret; empty means a public client | empty |
| `scope` | Space-separated scopes, sent as typed; empty sends no `scope` | empty |
| `callbackUrl` | Redirect URI (Authorization Code only); empty means `http://127.0.0.1:<random port>/callback` | empty |
| `clientAuth` | `basic` (HTTP Basic header) or `body` (`client_id`/`client_secret` form fields) | `basic` |

Every value may hold `{{variables}}`. Only the fields the current step needs must resolve
(builder-check call): matching a stored token needs `grant`, `tokenUrl`, `clientId`, `scope` (and
`authUrl` for Authorization Code); a fetch or refresh also needs `clientSecret` (and the
callback URL for a login). An unresolved one stops that step with the existing "Unresolved
variable" message (a secret with no value: the existing secret message), so a valid stored token
still sends when the client secret has no value on this machine. Like other kinds, keys of another kind are ignored and
dropped on rewrite. The docs repeat the existing advice: put the client secret in a secret variable.

`effectiveAuth` today returns only the auth; OAuth2 also needs its **owner** (the collection, a
folder path, or the request path), because the token belongs to the owner. The builder adds that
(a variant returning the owner too).

### Token store

Tokens live in **`tokens.local.yaml`** at the collection root, beside `collection.local.yaml`, so
the existing `*.local.yaml` `.gitignore` cover and its warning apply unchanged. One entry per
owner and environment:

```yaml
tokens:
  - owner: ''              # '' = collection; else the folder's or request's item path
    environment: dev       # '' = no environment active
    grant: client_credentials
    tokenUrl: https://auth.example.com/token   # resolved values the token was fetched with
    clientId: my-app
    scope: read write
    accessToken: eyJ...
    refreshToken: ...      # omitted when none
    expiresAt: 2026-12-23T18:04:00Z            # omitted when the server sent no expires_in
```

- A stored token is used only when its `grant`, `tokenUrl`, `clientId` and `scope` equal the
  currently resolved values (an `authUrl` change also clears it for Authorization Code); otherwise
  it is ignored and replaced at the next fetch. The client secret is not compared and never stored.
- Renaming or moving a folder or request changes its owner path: its token is not found and a new
  one is needed (acceptable; documented).
- Written atomically, only when an entry changes, never on load. An unparsable file is warned about
  once and never overwritten; tokens then live in memory for the session. The file is created only
  when the first token is saved. Entries for owners or environments that no longer exist are kept
  (like local-only values) until **Clear token** or a replacement.
- `storage::namesInUse` and the loader must ignore the file (not an environment, not a request).
- **Clear token** removes the entry for that owner and the active environment.
- Two windows or app instances may share the file (builder-check call): the store re-reads the
  file before every write and before every refresh, and merges by entry (the entry being written
  wins; other entries are kept as read). No file watching.
- **Requests outside a collection** (scratch tabs) can use OAuth 2.0 (builder-check call): their
  token lives in memory for the session only and is never written anywhere.

A token is **valid** when it has no `expiresAt`, or `expiresAt` is more than 30 seconds away.

### Getting a token

**Get New Access Token** (in the auth editor; see UI) resolves the owner's OAuth2 fields with the
active environment, then:

- **Client Credentials**: `POST tokenUrl`, `application/x-www-form-urlencoded`,
  `grant_type=client_credentials` (+ `scope` when set), client authentication per `clientAuth`.
- **Authorization Code with PKCE**:
  1. Start the listener (below); its port is the callback URL's port, or a random free one.
  2. Make a PKCE verifier (43–128 characters, RFC 7636 unreserved set, from a CSPRNG), its S256
     challenge, and a `state` of at least 128 random bits (base64url). `plain` is never offered.
  3. Open the system browser (`QDesktopServices::openUrl`) at `authUrl` with `response_type=code`,
     `client_id`, `redirect_uri`, `scope` (when set), `state`, `code_challenge`,
     `code_challenge_method=S256`, added to any query `authUrl` already has.
  4. Show the **waiting dialog**: "Log in in your browser. Waiting for the reply on
     http://127.0.0.1:&lt;port&gt;/callback", a Cancel button, and a **Paste redirect URL** field with a
     Use button (accepts the full redirect URL the browser ended on; its `state` must match).
  5. On a reply with the expected `state` and a `code`: stop the listener and `POST tokenUrl` with
     `grant_type=authorization_code`, `code`, `redirect_uri`, `code_verifier`, and the client per
     `clientAuth`. A reply with `error` stops with `Login failed: <error>: <error_description>`.
- **Client authentication**: `basic` sends `Authorization: Basic base64(urlencode(id):urlencode(secret))`
  (RFC 6749 §2.3.1); `body` sends `client_id` and `client_secret` fields. A public client (empty
  secret) always sends `client_id` in the body and no Basic header.
- **Refresh**: `grant_type=refresh_token`, `refresh_token`, `scope` when set, client per
  `clientAuth`. A new `refresh_token` in the response replaces the old one; none keeps the old one.
- **The token response**: JSON, at most 1 MB. `access_token` is required; `expires_in`,
  `refresh_token` and `scope` are read; `token_type` other than `Bearer` (any case) is accepted and
  the token is still sent as `Bearer` (documented). A non-2xx status or an `error` member gives
  `Token request failed: <error>: <error_description>` (description cut to 200 characters), else
  `Token request failed: HTTP <status>`; a body that is not JSON or lacks `access_token` gives
  `Token request failed: the response has no access_token`. The response body is never shown or
  logged otherwise.
- **Options**: the token request uses the owner's effective options (proxy, TLS verification,
  client certificate, timeout) — for a Send, the options of the request being sent. It sends no
  cookies and stores none.
- All token traffic goes through `mr_http`, off the UI thread, and can be cancelled.

### On Send and Run folder

After the pre-request scripts and before preparing the request (so a script that sets a variable
used in the auth is honoured):

0. If the request has an enabled `Authorization` header (any letter case), the OAuth2 step is
   skipped entirely: no lookup, fetch, refresh or stop (builder-check call; the typed header wins
   as it does today).
1. If the effective auth is OAuth2, look up the owner's token for the active environment.
2. Valid → use it. Otherwise, with a refresh token → refresh; if that fails, fall through.
3. Still none: **Client Credentials** fetches a new token; **Authorization Code** stops the send
   with `No access token: press Get New Access Token in the <collection|folder "Name"|request> auth`
   (the browser never opens by itself).
4. Add `Authorization: Bearer <token>` under the existing rule: an enabled `Authorization` header
   typed in the request wins.

Fetches for the same owner and environment are shared: a second send that needs the token waits for
the first fetch instead of starting another. A fetched or refreshed token is saved to the store on
the UI thread. The response view notes `Fetched a new access token` or `Refreshed the access token`
where it already shows send information (placement is the builder's call). A token fetch failure is
the send's error (no request is sent). Run folder behaves the same per request; a failed fetch fails
that request and the run goes on.

**Copy as curl** uses a valid stored token and never fetches or refreshes; without one it copies
the command without the header and the status bar says
`No valid access token; copied without Authorization`.

**Scripts** never see the token, never run for a token request, and cannot set the token.

**History** stores OAuth2 auth with `clientSecret` emptied (a typed credential); the token is never
in history (the `Authorization` header value is already emptied).

### The listener (`mr_http`)

- Binds `127.0.0.1` only (also when the callback URL says `localhost`); never `0.0.0.0` or IPv6
  any. A callback URL whose host is not `127.0.0.1` or `localhost`, or whose scheme is not `http`,
  cannot use the listener: the waiting dialog offers only Paste redirect URL and says
  `This callback URL is not on this machine; paste the redirect URL after logging in`.
- A fixed port that is in use fails with `Port <port> is in use; change the Callback URL`.
- Reads at most 8 KB of request line and headers per connection, with a 5-second read timeout per
  connection. Connections are served concurrently (or polled), so a browser's idle preconnect or a
  `/favicon.ico` request never delays the real callback.
- `GET` to the callback path with the expected `state`: answers a small built-in HTML page
  ("Login complete. You can close this tab and return to Millenium Requester.", no external
  resources, no script), then stops. With an `error` parameter: answers a page saying the login
  failed, then stops. Any other path, method or `state`: `404`/`400`, and keeps waiting.
- Stops on Cancel, when the waiting dialog closes, when the app quits, and after 5 minutes
  (`Login timed out after 5 minutes`).
- Implementation (plain sockets, or cpp-httplib's server, which the tests already fetch) is the
  builder's call, as long as `mr_http` stays Qt-free and the limits above hold.

### UI

The auth editor (`AuthEditor`, used by the request Auth tab and the Properties dialogs) gets
**OAuth 2.0** in its kind list:

```
Type: [OAuth 2.0            v]
Grant type:      [Client Credentials | Authorization Code (PKCE)]
Auth URL:        [______________________]   (Authorization Code only)
Token URL:       [______________________]
Client ID:       [______________________]
Client Secret:   [••••••••••••] [Show]
Scope:           [______________________]
Callback URL:    [http://127.0.0.1:<random port>/callback]   (Authorization Code only; placeholder)
Client auth:     [Send as Basic Auth header | Send in body]
Token: expires in 52 min            [Get New Access Token] [Clear Token]
```

- Every text field has variable colouring, tooltips and the `{{` popup (Plan 8a); Client Secret is
  masked like the password field.
- The token line reflects the active environment and updates when it changes: `No token`,
  `Expires in <n> min` (or `in <n> s` under a minute), `Expired; Send will refresh it` /
  `Expired; Send will fetch a new one` / `Expired; get a new one`, `No expiry`. The token value is
  never shown.
- A request whose auth is Inherit and resolves to OAuth2 shows, in the existing "inherited from"
  line, the same token line and buttons, acting on the owner's token.
- Get New Access Token on a request with unsaved auth edits uses the edits; on a Properties dialog,
  the dialog's current values. While a fetch runs, the button reads Cancel.
- Errors show in the token line's place (red) until the next action.

### OpenAPI

- **Import**: a scheme `type: oauth2` with an `authorizationCode` flow (preferred) or a
  `clientCredentials` flow becomes OAuth 2.0 auth, `authUrl` and `tokenUrl` from the flow
  (relative URLs resolved against the first server URL), `clientId` = `{{client_id}}`.
  Client Credentials gets `clientSecret` = `{{client_secret}}` with `client_secret` a secret
  variable; Authorization Code leaves `clientSecret` empty (native apps are usually public
  clients; builder-check call). Snake_case names; clashes get `_2` as today.
- **Placement and scopes** (builder-check call), so one login covers the API: an OAuth2 scheme is
  set once, at the level where today's rules first place it (normally the collection, from the
  top-level `security`), with `scope` = every scope any requirement anywhere in the spec lists
  for that scheme, deduplicated, in first-seen order, space-joined. Operations that use the same
  scheme with other scopes inherit it and get no auth of their own; operations that use a
  different scheme keep today's per-operation rule. Only `implicit` or `password` flows keep today's
  "not supported" warning. No value is stored.
- **Export**: OAuth 2.0 auth becomes a `type: oauth2` scheme with the matching flow, `tokenUrl`,
  `authorizationUrl` and `scopes` (each scope of `scope`, empty description). URLs with
  `{{variables}}` are exported as they are handled for servers today. OpenAPI has no place for
  the client ID or secret: neither is written, nor any token.

### Tests the builder must include

- Token requests against `tests/support/test_server.h` (client credentials with `basic` and
  `body`, refresh, error JSON, non-JSON, over-1 MB, timeout, cancel).
- The listener: binds only 127.0.0.1; wrong `state`, path or method keeps waiting; good reply stops
  it; 5-minute timeout (injectable clock or duration); busy fixed port; 8 KB cap.
- The whole Authorization Code flow in a UI test with the browser-opening function replaced by one
  that GETs the redirect URL from the test (no real browser).
- Send fetches for Client Credentials, refreshes, stops for Authorization Code without a token;
  concurrent sends share one fetch; Copy as curl never fetches.
- Sending and fetching tokens leaves every tracked file byte-identical; `tokens.local.yaml` only
  changes when a token changes; an unparsable one is never overwritten.
- History, export and the completion popup never contain the token or client secret.

### Docs

`docs/file-format.md` (auth table, `tokens.local.yaml`), a new `docs/oauth2.md` (how to set it up,
providers' redirect URI registration, the listener's limits and messages), `docs/history.md`,
`docs/openapi.md`, `AGENTS.md` (the two rules above, module map line for `mr_http`), README feature
list. The 8b manual later teaches it; the 8c mock server serves a fake token and authorization
endpoint.

## Left to the builder

Struct shapes; where the coalescing of fetches lives; the listener implementation; the response
view placement of the "fetched/refreshed" note; the waiting dialog's layout; how the auth editor
shows and hides fields per grant.

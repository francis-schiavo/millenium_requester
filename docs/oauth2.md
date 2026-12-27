# OAuth 2.0

The **OAuth 2.0** auth gets an access token from your provider and sends it with every request
below it as `Authorization: Bearer <token>`, refreshing it when it expires. Set it once on the
collection or a folder; requests whose auth is Inherit use it. Two grants are supported:

- **Client Credentials**: a machine-to-machine login with a client ID and secret. Send fetches the
  token by itself.
- **Authorization Code (PKCE)**: you log in in your own browser. Press **Get New Access Token**
  once; Send then uses the token and refreshes it while the provider allows.

The YAML keys are in [file-format.md](file-format.md#oauth-20).

## Setting it up

Open the auth of the collection or a folder (right-click › Properties…, Auth) or the Auth tab of a
request, and choose **OAuth 2.0**:

| Field | Meaning |
|---|---|
| Grant type | Client Credentials or Authorization Code (PKCE) |
| Auth URL | The authorization endpoint (Authorization Code only) |
| Token URL | The token endpoint |
| Client ID | The client ID the provider gave you |
| Client Secret | The client secret; leave it empty for a public client (masked; Show reveals it) |
| Scope | Space-separated scopes, sent as typed; empty sends no `scope` |
| Callback URL | The redirect URI (Authorization Code only); empty means `http://127.0.0.1:<random port>/callback` |
| Client auth | Send as Basic Auth header, or Send in body (`client_id` and `client_secret` form fields) |

Every field may hold `{{variables}}`, with the same colouring, tooltips and `{{` completion as the
other fields. Put the client secret in a **secret variable** (`{{client_secret}}`) so its value
stays on this machine and out of the collection. A stored token still sends when the client secret
has no value on this machine: the secret is needed only to fetch or refresh a token.

The fields never evaluate functions (`{{Uuidv4}}`, `{{Timestamp("iso")}}`, ...): a token must match
the same settings on every send. A function placeholder in a field the action uses (the Token URL,
Client ID, Client Secret and Scope, the Auth URL for Authorization Code, and for Get New Access
Token also the Callback URL) stops Send and Get New Access Token before anything is fetched, with
`OAuth 2.0 fields cannot use functions: {{<text>}}` (the first one; `<text>` with control
characters as spaces, cut at 60 characters with `…`). In every OAuth 2.0 field the editor marks a
function red and underlined, with that refusal as its tooltip.

With **Send as Basic Auth header**, the client ID and secret are form-encoded, then sent as
`Authorization: Basic base64(id:secret)` (RFC 6749 section 2.3.1). A public client (empty secret)
always sends `client_id` in the body and no Basic header. PKCE always uses `S256`.

### The token line

Below the fields, the token line shows the token of this auth for the active environment and
follows environment switches. The token value is never shown.

- `No token`
- `Expires in <n> min`, or `Expires in <n> s` under a minute
- `Expired; Send will refresh it` (there is a refresh token), `Expired; Send will fetch a new one`
  (Client Credentials), `Expired; get a new one` (Authorization Code without refresh token)
- `No expiry` (the provider sent no `expires_in`)

A token counts as expired 30 seconds before its expiry time.

**Get New Access Token** fetches a token now with the values in the form, including edits not yet
saved; while it runs the button reads **Cancel**. **Clear Token** removes the token of this auth
for the active environment. Before anything starts, an empty Token URL gives
`Set the Token URL first`, and an empty Auth URL (Authorization Code) gives
`Set the Auth URL first`. An Auth URL that, with its variables resolved, does not start with
`http://` or `https://` (any letter case) gives `The Auth URL must start with http:// or https://`
and opens nothing. Errors show in red in the token line's place until the next action.

A request whose auth is Inherit and resolves to OAuth 2.0 shows the same token line and buttons
under "inherited from"; they act on the token of the collection or folder that owns the auth.

In a Properties dialog, a token fetched with Get New Access Token is kept even when you then press
Cancel, and it replaces the owner's earlier token for the same settings.

## Logging in (Authorization Code)

Get New Access Token starts a small listener on `127.0.0.1`, opens your system browser at the Auth
URL (with `response_type=code`, `client_id`, `redirect_uri`, `scope`, `state`, `code_challenge` and
`code_challenge_method=S256` added to any query the Auth URL already has) and shows a waiting
dialog: `Starting the login…`, then
`Log in in your browser. Waiting for the reply on http://127.0.0.1:<port>/callback` (with the
callback URL's path). When the browser comes back with the code, the browser tab shows
`Login complete. You can close this tab and return to Millenium Requester.`, the dialog shows
`Getting the access token…` and closes when the token is saved.

If the browser does not open, the dialog shows `Could not open the browser`: copy the login link
from your provider yourself, or use **Paste redirect URL** below.

**Paste redirect URL** takes the full URL the browser ended on after the login (it must carry this
login's `state`). A URL without a code for this login gives
`The pasted URL has no code for this login`. Use it when the provider only allows a fixed HTTPS
redirect: a Callback URL whose scheme is not `http`, or whose host is not `127.0.0.1` or
`localhost`, starts no listener, and the dialog says
`This callback URL is not on this machine; paste the redirect URL after logging in`.

The login opens the browser only when you press Get New Access Token, and only at the Auth URL you
configured. Send never opens it. Only an `http` or `https` Auth URL is ever opened: a `file:` URL,
a network share or another protocol handler (`search-ms:`, `ms-msdt:`, ...) could start a program,
so it is refused (see above), and OpenAPI import leaves such a URL empty.

### Registering the redirect URI with your provider

Register a loopback redirect URI (RFC 8252):

- Most providers (Google, Microsoft, Okta, Auth0, Keycloak) accept `http://127.0.0.1` with any
  port for native apps. Leave Callback URL empty: the app picks a free port and sends
  `http://127.0.0.1:<port>/callback`.
- A provider that requires an exact match needs a fixed port: register for example
  `http://127.0.0.1:8765/callback` and type the same URL into Callback URL. `localhost` works too;
  the listener still binds `127.0.0.1` only. Port `0` (`http://127.0.0.1:0/callback`) means any
  free port, as with an empty Callback URL: the redirect URI names the port the listener got.
- A Callback URL without a port means port 80. On Linux a port below 1024 needs privileges, so
  the listener cannot bind it and reports `Port 80 needs administrator rights; change the Callback
  URL`: give the URL a port above 1024.

### The listener

- It binds `127.0.0.1` only, never another address, so no other machine can reach it.
- The browser it waits for is opened only at an `http` or `https` Auth URL, never at another
  scheme.
- It starts only when you press Get New Access Token for an Authorization Code auth, and stops
  after the first reply that carries the expected `state`, on Cancel, when the waiting dialog
  closes, when the app quits, or after 5 minutes (`Login timed out after 5 minutes`).
- It serves only the reply page: a `GET` to the callback path with the expected `state`. Another
  path gives `404`, another method `405`, a wrong or missing `state` (or no `code`) `400`; it keeps
  waiting after those. A reply with an `error` answers a page saying the login failed and stops
  with `Login failed: <error>: <error_description>`.
- Each connection may send at most 8 KB of request line and headers (else `431`) within 5 seconds
  (else it is closed). Connections are served at the same time, so a browser's idle preconnect or
  a `/favicon.ico` request does not delay the reply. At most 16 connections are open at once: a
  new one past that closes the oldest idle one (one that has sent nothing yet), so a local program
  that holds 16 idle connections does not delay the reply. Only when none of the 16 is idle is the
  new connection closed.
- A fixed port that is taken gives `Port <port> is in use; change the Callback URL`, also when the
  program holding it listens on `0.0.0.0` (all addresses) rather than `127.0.0.1`: before it
  binds, the listener checks the port with a socket bound to `0.0.0.0` that never listens and is
  closed at once. A port below 1024 that the app may not bind gives `Port <port> needs
  administrator rights; change the Callback URL`. Any other bind error, and a failure
  while waiting, gives `Cannot listen for the login reply: <reason>`. Cancel stops the login
  without a message.

## Sending

On Send and Run Folder, after the pre-request scripts (so a variable a script sets is used in the
auth):

1. A request with an enabled `Authorization` header (any letter case) sends that header; the
   OAuth 2.0 step is skipped.
2. A valid token for the owner and the active environment is used.
3. Else, with a refresh token, the token is refreshed: `Refreshed the access token`.
4. Else Client Credentials fetches a new token: `Fetched a new access token`. Authorization Code
   stops the send with
   `No access token: press Get New Access Token in the <collection|folder "Name"|request> auth`.

The note shows in the response pane's status line. Sends that need the same token wait for one
fetch instead of starting several. A failed fetch is the send's error and no request is sent; in a
run, that request fails and the run goes on. Token requests run off the UI thread and can be
cancelled (a Send cancelled while it waits for a token shows `Cancelled`). They use the effective
options of the request (proxy, TLS verification, client certificate, timeout), and send and store
no cookies. Scripts never run for a token request.

The token is always sent as `Bearer`, whatever `token_type` the provider returns.

### Token request errors

- `Token request failed: <error>: <error_description>`: the provider answered with an `error`.
  `error` and `error_description` are each cut to 200 characters.
- `Token request failed: HTTP <status>`: a status outside 2xx without an `error`.
- `Token request failed: the response has no access_token`: the body is not JSON or lacks
  `access_token`.

A token response larger than 1 MB is refused. The response body is never shown or logged.

## Copy as curl

Copy as curl uses a valid stored token and never fetches or refreshes one. Without a valid token it
copies the command without the `Authorization` header and the status bar says
`No valid access token; copied without Authorization`. A header with a line break is left out as
usual (`Header "<name>" contains a line break; left out`).

## Where tokens live

- Tokens are saved in `tokens.local.yaml` at the collection root, one per owner (the collection, a
  folder or a request) and environment, with the values they were fetched with
  ([file-format.md](file-format.md#token-store)). The client secret is never saved there. A token
  is used only while the grant, Token URL, Client ID and Scope (and Auth URL for Authorization
  Code) resolve to the same values; change one and the next Send gets a new token.
- Tokens are never written to a tracked file, the history, an export, a log, a tooltip or the
  `{{` completion, and scripts cannot read or set them: in tests the header reads
  `Bearer ••••••` ([scripting-api.md](scripting-api.md)).
- Renaming or moving a folder or request changes its owner, so its token is not found and a new one
  is needed.
- Two windows or app instances on the same collection share the file: every save re-reads it and
  changes only its own entry.
- Requests in scratch tabs (outside a collection) keep their tokens in memory until the app quits.

## OpenAPI

Import turns `oauth2` schemes with an `authorizationCode` or `clientCredentials` flow into OAuth 2.0
auth, and export writes the auth back as an `oauth2` scheme without the client ID or secret
([openapi.md](openapi.md)).

## Not supported

The Password, Implicit and Device Code grants; extra parameters such as `audience`, `resource` or
`prompt` (an `audience` can be added to the Auth URL's query); OpenID Connect discovery, ID token
checks and token revocation; retrying a request after a `401`; sending the token in the query or
body. See [backlog.md](backlog.md).

# Request history

View › History opens a dock listing the requests you sent, newest first. Double-click an entry to
open it in a new tab (titled `<METHOD> <request name or URL> (history)`) with the stored request
and response; nothing is sent again. `Clear History` empties it.

## What is stored

The history is `history/history.jsonl` in the app's data directory (never inside a collection): the
last 500 sent requests, response bodies cut to 1 MB, the whole file capped at 50 MB. When a limit is
passed, the oldest entries go until the file is at 90% of it. The file is read and written off the
UI thread. Two running instances share it best-effort (a trim can lose the other's newest entry).

Requests are stored as typed: `{{variables}}` stay unresolved, so current and secret values are not
written. Body kind, auth kind and proxy mode are stored by the names the YAML request format uses
(`json`, `bearer`, `manual`, ...); older files that hold numbers are still read. The OAuth 2.0
settings are stored only for a request whose auth is OAuth 2.0; a line without them reads as the
default settings. Bodies are text:
a binary response body is stored lossily, with every invalid UTF-8 sequence replaced by U+FFFD.

## What is kept out

- Typed credentials are not stored: the auth password, bearer token, API key value, OAuth 2.0
  client secret, the client key passphrase, and the value of an `Authorization`,
  `Proxy-Authorization` or `Cookie` header are stored empty. A value made only of
  `{{placeholders}}` (such as `Bearer {{token}}`) is kept as typed. A reopened entry shows these
  fields empty.
- `Set-Cookie` and `Set-Cookie2` response headers are not stored.

## What is not covered

Response bodies are stored as received. A server that echoes credentials or tokens in its body
puts them in the history. Credentials typed into other places (the URL, the query, other headers,
the body) are stored as typed; use variables for them. Failed and cancelled sends are listed with
`—` and the error; a send refused before it starts (an unresolved variable) is not.

# History and cookies

The app remembers two things for you between runs: the requests you sent (the history) and the
cookies servers gave you. Both live in the app's own data folder on this computer, never inside a
collection, so they do not end up in git. This chapter shows how to use them.

## The history

Choose **View › History** to show the history next to the request tabs. It lists the requests you
sent, newest first: the time, the method, the status and the URL. A request that failed shows `—`
and the error instead of a status.

- Type in **Filter** to show only the matching entries.
- Double-click an entry to open it in a new tab with the request and the response as they were.
  The tab is titled like `GET Find pets (history)`. Nothing is sent again until you press Send.
- **Clear History** empties it.

Only requests you send with Send are recorded. Runs
([Run Folder and Run Collection](07-run-folder.md)) are not, and neither is a request that was
never sent (for example one stopped by `Unresolved variable: base_url`).

## What the history keeps

The history keeps the last 500 requests. A response body is cut at 1 MB, and the whole file at
50 MB; when a limit is passed the oldest entries go.

Requests are stored as you typed them: `{{variables}}` stay as placeholders, so their current and
secret values are not written. The password, token, API key and client secret you typed in an Auth
tab, and the values of the `Authorization`, `Proxy-Authorization` and `Cookie` headers, are stored
empty (unless the value is only `{{variables}}`, such as `Bearer {{token}}`, which is kept as
typed), so a reopened entry shows those fields empty.

What is still stored as sent: response bodies (a server that echoes a token puts it in the
history), and credentials typed into the URL, other headers or the body. Use variables for those.
Every rule is in the [History reference](../history.md).

## Cookies

When a server sets a cookie, the app keeps it and sends it back with the next requests to that
server, like a browser. Cookies are kept per collection and environment: the `dev` and `prod`
environments of a collection have separate cookies, and scratch tabs (such as `Untitled`) share one
jar of their own. A run uses the cookies of its collection and environment too.

Choose **Tools › Cookies…** to see the cookies of the current tab's collection and environment
(the title says which, for example `Cookies - Pets API / dev`): their **Domain**, **Path**,
**Name**, **Value**, **Expires** and **Secure**.

- **Delete** removes the selected cookies.
- **Clear All** removes every cookie of this jar.

Cookies with an expiry date are kept between runs of the app. Session cookies (shown as
`Session` in **Expires**) are kept only until you quit. Renaming an environment keeps its cookies;
duplicating one copies none.

Token requests of an OAuth 2.0 auth neither send nor store cookies.

## Where the files are

The history is `history/history.jsonl` and the cookie jars are in `cookies/`, both in the app's
data folder:

| OS | Data folder |
|---|---|
| Linux | `~/.local/share/MilleniumRequester/Millenium Requester/` |
| Windows | `%APPDATA%\MilleniumRequester\Millenium Requester\` |
| macOS | `~/Library/Application Support/MilleniumRequester/Millenium Requester/` |

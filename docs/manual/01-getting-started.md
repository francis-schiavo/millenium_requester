# Getting started

Millenium Requester sends HTTP requests and shows you the answers. You type an address (a URL),
press Send, and see what the server replied: its status, headers and body. You can keep requests
in collections, fill in values from variables, log in with OAuth 2.0 and check responses with small
scripts. Everything stays on your computer: there is no account and no cloud, and the app makes no
network calls except the requests you send (and the token requests of an OAuth 2.0 auth you set
up).

## The main window

![The main window with the sample collection open: the Collections tree on the left, a request tab with its response on the right](images/main-window.png)

- **Collections** (left): a tree of your open collections, their folders and requests.
- **Request tabs** (right): one tab per open request. Each tab has the request at the top and the
  response below it.
- **Toolbar**: **Send**, **Import OpenAPI…**, **Export…** and the **Environment:** list.
- **Status bar**: messages such as `Ready` or `Sending…`, the active environment (`Env: none`
  when there is none), the file of the current request, and `Offline`.

When the app starts with nothing open, it shows one empty tab called `Untitled`.

## Send your first request

1. In the `Untitled` tab, leave the method on `GET` and type a URL into the address field, for
   example `https://example.com`.
2. Press **Send** (or `Ctrl+Return`, or Enter in the address field).
3. The response appears under the request: the status (for example `200 OK`), the time, the size
   and the body. The **Headers** tab of the response lists what the server sent back.

While a request runs, the Send button reads **Cancel**; press it to stop the request.

No server to try? Choose **Tools › Mock Server** to start the small server built into the app (on
your computer only), then **File › Open Sample Collection...** to copy 25 ready-made requests into
an empty folder and open them. [Samples and the mock server](13-samples-and-mock-server.md) shows
what each one does.

The `Untitled` tab is a *scratch* tab: it belongs to no collection and is not saved. To keep a
request, put it in a collection.

## Keep your requests in a collection

1. Choose **File › New Collection...** and pick an empty folder (or create one).
2. Type a **Collection name:** and press OK. The collection appears in the tree.
3. Right-click the collection and choose **New Request...**, give it a name, and fill it in.

Your edits are saved by themselves: there is no Save command and no "save?" question. A
collection is a plain folder of readable files, so you can put it in git and share it.
[Collections and files](03-collections-and-files.md) explains how.

## Where to go next

- [Requests and responses](02-requests-and-responses.md): methods, params, headers, bodies and
  the response view.
- [Variables and environments](04-variables-and-environments.md): write `{{base_url}}` once and
  switch between servers.
- [Auth](05-auth.md): passwords, tokens, API keys and OAuth 2.0.
- [Scripting tutorial](06-scripting-tutorial.md): check responses and pass values from one request
  to the next.
- [Samples and the mock server](13-samples-and-mock-server.md): ready-made requests to send to a
  server on your own computer.

Press `F1` to open this manual at the chapter about where you are: the scripting tutorial from a
script editor, the auth chapter from an Auth tab, and the matching chapter from the environment
editor, the OpenAPI import and export, the runner, the history list, the cookies dialog and
Preferences. Elsewhere it opens the start page, like **Help › User Manual**.
**Help › Scripting Reference** opens the scripting reference. A web link in the manual opens in
your browser when you click it; if no browser can be started, the manual says
`Could not open the browser`.

The manual stays usable while a dialog is open. When a dialog opens while the manual is shown,
the manual moves beside it so the dialog stays fully visible: to the side with more room, made
narrower (down to 360 pixels) if needed, or above or below the dialog. If there is no room for it
anywhere on the screen, the manual stays behind and cannot be used until the dialog is closed (or
you press `F1` in the dialog). When the dialog closes, the manual goes back to where it was. On
Linux with native Wayland (not the default X11; see
[X11 or Wayland](12-limits-and-troubleshooting.md#on-linux-x11-or-wayland)) the app cannot place
its windows, so there the manual may cover the dialog: move the manual aside by hand.

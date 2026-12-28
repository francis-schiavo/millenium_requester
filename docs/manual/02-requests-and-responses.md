# Requests and responses

A request is what you send: a method, a URL, headers and maybe a body. The response is what the
server sends back. This chapter walks through each part of a request tab.

## Method and URL

The method list at the left of the address field has `GET`, `POST`, `PUT`, `PATCH`, `DELETE`,
`HEAD` and `OPTIONS`; you can also type another method. `GET` reads something, `POST` creates
something, `PUT` and `PATCH` change it and `DELETE` removes it, but what each one does is up to the
server. The method word is coloured in the collection tree, the request tabs and the History list,
with colours set by the skin (see [Skins](../skins.md)).

Type the full URL, including `http://` or `https://`. The URL may contain variables such as
`{{base_url}}/pets`; see [Variables and environments](04-variables-and-environments.md).

## The request tabs

Below the address field, a request has these tabs:

| Tab | What it holds |
|---|---|
| **Params** | The query parameters of the URL (`?name=value&...`) as a table. Editing the table changes the URL and editing the URL changes the table. |
| **Headers** | Extra headers, one per row, each with a check box to turn it off without deleting it. The tab title counts them, for example `Headers (2)`. |
| **Body** | What the request carries: `None`, `JSON`, `Form`, `Multipart`, `Raw` (any text with a **Content type:**) or `File` (a file sent as it is). |
| **Auth** | How the request proves who you are; see [Auth](05-auth.md). |
| **Options** | **Follow redirects**, **Timeout:**, **Verify TLS certificates**, a **Client certificate:** and **Client key:**, and a **Proxy:**. Each one can say **Use default**, which takes the value of the folder or collection. |
| **Pre-request Script** | JavaScript that runs before the request is sent. |
| **Tests** | JavaScript that runs after the response arrived. |

The two script tabs are explained in the [Scripting tutorial](06-scripting-tutorial.md).

The **Proxy:** option **System (environment variables)** means the `http_proxy` family of
environment variables (as curl reads them), not your operating system's proxy settings.

## Closing tabs

Each open request has its own tab at the top. Close one with its **x** button or a middle-click on
it. Right-click a tab for **Close**, **Close Others**, **Close to the Left**, **Close to the
Right** and **Close All**; an entry that would close nothing is greyed out. A request that is
still sending when its tab closes is cancelled. Closing every tab leaves one empty `Untitled` tab.

Only a bulk close (everything but **Close**) can ask a question: when it would drop `Untitled` tabs
you typed in (they are not saved anywhere), it asks `Close 1 Untitled tab you typed in? It is not
saved.` (or `Close <n> Untitled tabs you typed in? They are not saved.`). **Close anyway** goes
on; **Cancel** closes nothing. Tabs of saved requests and tabs you have not typed in close without
asking. A tab opened from the History list is an unsaved tab too: it closes without asking until
you type in it, and then it is counted in the question like an `Untitled` tab.

An italic tab title means its request is not saved: an `Untitled` or History tab you typed in, a
request whose file was removed, or edits the app could not save. Point at the tab to see why, for
example `Not saved: the file was removed`. While the app only waits to save your typing (half a
second), the title stays as it is.

## Sending

Press **Send**, `Ctrl+Return`, or Enter in the address field. While the request runs the button
reads **Cancel**. If a `{{variable}}` has no value, nothing is sent and the response pane says,
for example, `Unresolved variable: base_url`. Errors such as a server that cannot be reached show
there too.

## The response

![A GET request tab with its JSON response below it, and the status 200 OK, the time and the size above the response](images/request-and-response.png)

The line above the response shows the status (coloured: green for success, navy for redirects,
red for errors), the time, the size and the HTTP version, for example `200 OK 0.4 ms 316 B
HTTP/1.1`. Hold the mouse over the time to see its phases (DNS, Connect, TLS, First byte, Total).

The response has four tabs:

- **Response**: the body. JSON is shown pretty-printed and highlighted; the list next to it
  switches between `Pretty`, `Raw`, `Hex` and, for images, `Image`.
- **Headers**: the response headers, counted in the title (`Headers (5)`).
- **Test Results**: the results of your test scripts.
- **Console**: what your scripts wrote with `console.log`.

Large bodies stay fast: a body above the highlight limit (2 MB by default; 1 to 8 MB in
**Tools › Preferences…**, **Highlight bodies up to:**) is shown without highlighting or pretty
printing until you press **Highlight anyway**. Highlighting a large body takes a while, so the
button first asks `Highlighting <size> may pause the app for a few seconds. Highlight anyway?`.
A large body is highlighted a little at a time, so the app stays responsive while the colours
fill in. When the text shown (the body, or its pretty form) is above 256 KB, its lines longer than
16,384 characters are broken for display only, with the note
`Long lines are wrapped for display`; copying a selection gives the original text. When a body is
not valid UTF-8, the bad bytes show as � and the note says `Invalid UTF-8 shown as �`. A body above
200 MB is cut, and the response says `Response truncated at 200 MB`.

## Copy as curl

**Request › Copy as curl** (`Ctrl+Shift+C`) copies the current request as a `curl` command, with
its variables filled in as Send would, ready to paste into a terminal (bash or zsh). Scripts do not
run for Copy as curl. The command holds your secret values and OAuth 2.0 token in plain text, so
think twice before pasting it into a chat or a ticket. A HEAD request sends no body, so its body
is left out of the command and the status bar adds `— HEAD sends no body; body left out`.

## History

Every request you send is also recorded in **View › History**; see
[History and cookies](09-history-and-cookies.md).

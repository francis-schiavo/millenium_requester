# Limits and troubleshooting

The app has limits so that a huge response, a runaway script or a hostile file cannot freeze it.
This chapter lists them, then the messages you are most likely to meet and what to do about each.

## Limits

### Responses

| What | Limit |
|---|---|
| Body highlighted and pretty-printed | up to the highlight limit: 2 MB by default, 1 to 8 MB in **Tools › Preferences…** (**Highlight bodies up to:**); press **Highlight anyway** for a larger one |
| Body shown | the first 8 MiB (`Showing the first 8 MiB of <size>`), cut between two characters |
| Long lines | in a text shown above 256 KB (the body, or its pretty form), broken for display every 16,384 characters (`Long lines are wrapped for display`) |
| Hex view | the first 64 KiB (`Showing the first 64 KiB of <size>`) |
| Body received | 200 MB; past it the transfer stops and the response says `Response truncated at 200 MB` |
| Timeout | 30 s by default; change **Timeout:** in the **Options** tab |

### Scripts

| What | Limit |
|---|---|
| Time per script | 5 s by default, 1 to 300 s in **Tools › Preferences…** |
| Memory per script | 64 MB by default, 8 to 1024 MB in **Tools › Preferences…** |
| Tests per script | 10,000 |
| Console | 1,000 lines per script, each cut at 10,000 bytes |

Every script limit and message is in [Limits](../scripting-api.md#limits).

### OAuth 2.0

| What | Limit |
|---|---|
| Token response | 1 MB; a larger one is refused |
| Waiting for the login reply | 5 minutes (`Login timed out after 5 minutes`) |
| Login listener | at most 16 connections at once, each sending at most 8 KB of headers within 5 seconds |

See [The listener](../oauth2.md#the-listener).

### Mock server

| What | Limit |
|---|---|
| Request body | 1 MB (`413`, `The request body is larger than 1 MB`); a chunked body gets `411` |
| JSON in a request body | nested at most 64 levels (`400`, `JSON nested deeper than 64 levels`) |
| `/delay/{s}` | 10 seconds; at most 4 waiting at once (`503`, `Too many delayed requests at once (at most 4); try again later`) |
| `/bytes/{n}` | 1048576 bytes (1 MB) |
| `/redirect/{n}` | 10 redirects |
| Pets | 1000 (`409`); emptied on every start of the server |

Every route and its limits are in [Routes](13-samples-and-mock-server.md#routes).

### History, collections, skins and OpenAPI

| What | Limit |
|---|---|
| History | the last 500 requests; response bodies cut at 1 MB; the file capped at 50 MB ([History](../history.md#what-is-stored)) |
| **File › Recent Collections** | the last 10 |
| A skin | `skin.json` up to 64 KB, its stylesheet up to 1 MB, at most 64 user skins ([Limits and warnings](../skins.md#limits-and-warnings)) |
| An OpenAPI file | 64 MB, 256 MB with the files it references ([Limits](../openapi.md#limits)) |

## When a request is not sent

| Message | What to do |
|---|---|
| `Unresolved variable: base_url` | No scope has a value for the variable. Pick the right environment in the **Environment:** list, or give the variable a value; see [Which value wins](04-variables-and-environments.md#which-value-wins). |
| `Secret variable "api_token" has no value on this machine; set its current value in Environment › Manage Environments` | Secrets are not shared through git: everyone types their own. Open **Environment › Manage Environments…** (`Ctrl+E`) and set its current value. |
| `Function {{ParentDir(5)}}: ParentDir(5) is above the collection` | A function placeholder cannot give a value (an unknown function, wrong arguments, or `ParentDir` above the collection or in a tab outside a collection). Fix the call; ` (and 2 more)` means more calls failed. |
| `OAuth 2.0 fields cannot use functions: {{Uuidv4}}` | OAuth 2.0 fields take variables only. Replace the function with a value or a variable. |
| `Header "X-Trace" contains a line break; not sent` | Remove the line break from the header value, or from the variable it uses. |
| `Manual proxy needs a proxy URL` | In the **Options** tab, fill in **Proxy URL:** or choose another **Proxy:**. |
| `Pre-request script error (<script>, line N): <message>` | A pre-request script threw an error. Open the script named in the message and fix that line; the [Scripting tutorial](06-scripting-tutorial.md#find-out-what-is-going-on) shows how to look. |
| `No access token: press Get New Access Token in the collection auth` | The OAuth 2.0 auth (Authorization Code) has no token yet. Open that Auth tab and press **Get New Access Token**. |

## When the server cannot be reached

| Message | What to do |
|---|---|
| `Could not resolve host <host>: …` | The name does not exist or there is no network. Check the spelling of the URL and your connection. |
| `Could not connect to <host>: …` | Nothing answers there. Check that the server runs and the port is right, and the **Proxy:** in **Options**. |
| `Request to <host> timed out: …` | The server took longer than **Timeout:** (30 s by default). Raise it in the **Options** tab. |
| `TLS error talking to <host>: …` | The certificate was not accepted. For your own test server with a self-signed certificate, untick **Verify TLS certificates** in **Options**; never for a server you do not control. |
| `Only http:// and https:// URLs are supported` | Start the URL with `http://` or `https://`. |
| `Too many redirects: …` | The server keeps redirecting. Untick **Follow redirects** in **Options** to see the first answer. |

## Scripts

| Message | What to do |
|---|---|
| `Script stopped after 5 s (limit in Tools › Preferences)` | The script ran too long, often a loop that never ends. Fix it, or raise the time limit. |
| `Script ran out of memory (64 MB limit)` | The script kept too much data. Fix it, or raise the memory limit. |
| A failed `Script error` result in **Test Results** | A test script threw outside a `test()`. The message names the error; the other test scripts still ran. |

## Logging in with OAuth 2.0

| Message | What to do |
|---|---|
| `The Auth URL must start with http:// or https://` | Fix the **Auth URL:**. |
| `Could not open the browser` | No browser could be started. In the login dialog, use **Paste redirect URL**; in the manual, copy the link and open it yourself. |
| `Login timed out after 5 minutes` | Press **Get New Access Token** again and finish the login in the browser sooner. |
| `Port 8765 is in use; change the Callback URL` | Another program uses the port of your **Callback URL:**. Pick another port, and register the new URL with your provider. |
| `Port 80 needs administrator rights; change the Callback URL` | Ports below 1024 need administrator rights (a **Callback URL:** without a port means port 80). Give the URL a port of 1024 or above, and register the new URL with your provider. |
| `Cannot listen for the login reply: <reason>` | The app could not listen on the port of your **Callback URL:** for the reason given (no such address, out of buffers, ...). Try another port, and register the new URL with your provider. |
| `Token request failed: HTTP 401` | The provider refused the token request: check the **Client ID:**, **Client Secret:** and **Token URL:**. |

Every message is in [Token request errors](../oauth2.md#token-request-errors) and
[The listener](../oauth2.md#the-listener).

## The mock server and the samples

| Message | What to do |
|---|---|
| `Port 8086 is in use; change it in Preferences` | Shown in a box and on the status bar; **Tools › Mock Server** stays unticked. Another program, or another copy of the app, uses the port. Change **Mock server port:** in **Tools › Preferences…** and `base_url` in the `Mock server` environment to match. |
| `Cannot start the mock server: <reason>` | The server could not start for the reason given. |
| `Choose an empty folder for the samples` | **File › Open Sample Collection...** copies only into a folder with nothing in it (hidden files count). Pick or create an empty one. |
| `Choose an empty folder for the samples (it holds .samples-<random> from an earlier attempt; delete it first)` | An interrupted copy left its working folder (`.samples-<random>`, named in the message) in the folder. Delete it, or pick another empty folder. |
| `Could not copy the samples: <reason>` | The copy failed, for example in a folder you cannot write to; the files it copied were removed again. Pick another folder. |
| `Could not connect to 127.0.0.1: …` on a sample | The mock server is stopped, or listens on another port than `base_url`. Start it with **Tools › Mock Server**. |

See [When something goes wrong](13-samples-and-mock-server.md#when-something-goes-wrong).

## Files and collections

| Message | What to do |
|---|---|
| `.gitignore does not exclude *.local.yaml; current and secret values may be committed` | Add the line `*.local.yaml` to the collection's `.gitignore`; see [Share it with git](03-collections-and-files.md#share-it-with-git). |
| `Variable names must be snake_case (lowercase letters, digits and _, starting with a letter; one namespace before a colon is allowed): …` | A file names a variable like `baseUrl`. Rename it to `base_url` in the file (and where it is used). |
| `<request> could not be read on disk; your edits were kept` | Another program (an editor, `git pull`) wrote a request file the app cannot read while you had unsaved edits in it. The app keeps your edits and does not overwrite that file; fix it (`git diff` shows what changed). Once it can be read again, your edits win: the next save writes them over the fixed file. |
| `Not saved: <file> could not be read on disk` | Every save says this until the file can be read again; the rest of the collection is saved. Fix the file, or restore it with git. |
| `Skin "<id>": <message>` | A user skin is broken and was skipped; see [Limits and warnings](../skins.md#limits-and-warnings). |

A file the app cannot read is never deleted or overwritten: fix it, and the app picks it up. How
the app treats your files is in [File format](../file-format.md#how-the-app-treats-your-files).

## On Linux: X11 or Wayland

The AppImage and the tar.gz use X11 by default. On a Wayland desktop that means XWayland, which
every common desktop starts for you. If X11 cannot start (no `DISPLAY`, or a Wayland session
without XWayland), the app opens as a native Wayland window instead.

To choose Wayland on a desktop that has XWayland, for sharper text with fractional scaling, start
the app with `QT_QPA_PLATFORM=wayland`:

```sh
QT_QPA_PLATFORM=wayland ./Millenium_Requester-X.Y.Z-x86_64.AppImage
```

(for the tar.gz, `QT_QPA_PLATFORM=wayland ./AppRun`). `QT_QPA_PLATFORM=xcb` forces X11. On
Wayland the app cannot place its windows itself, so the manual may cover a dialog: move it aside
by hand ([Getting started](01-getting-started.md)).

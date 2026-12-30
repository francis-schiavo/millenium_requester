# Architecture

## Modules

Each module is a CMake library with its own tests; lower layers know nothing of higher ones.

| Module | Responsibility | Depends on |
|---|---|---|
| `core` | Data model (Request, Response, Header, Body, Auth, Options, Timings, Variable, Environment, Cookie, HistoryEntry), variable scopes and resolution, auth/option inheritance, URL query helpers, curl export, JSON pretty printing | std, nlohmann/json |
| `storage` | Collections as YAML + JS files on disk: format, environments and local files, atomic writes, directory load/save; app-level globals, cookie jars and history | core, yaml-cpp |
| `http` | Execute requests with libcurl; timings, timeouts, cancel, cookies | core, libcurl |
| `scripting` | QuickJS-ng sandbox, the `req`/`res`/`env`/`test`/`expect` API and the time and memory limits ([scripting-api.md](scripting-api.md)) | core, QuickJS-ng |
| `openapi` | OpenAPI 3.0/3.1 load, `$ref`, example generation, import to and export from a collection ([openapi.md](openapi.md)) | core, yaml-cpp, nlohmann/json |
| `ui` | Qt Widgets: main window, import wizard and export dialog, collection tree, tabs, editors, sessions, skin, request controller, send pipeline, runner | core, storage, http, scripting, openapi, Qt 6, KSyntaxHighlighting |
| `mcp` | `--mcp <dir>`: the MCP server for AI agents over stdio ([mcp.md](mcp.md)); `mr_mcp_protocol` (JSON-RPC framing and the tool registry) is Qt-free | ui, storage, openapi, scripting, http, core, Qt 6 Core |
| `app` | `mr_app_cli` (`--version`, `--smoke-test`, `--mcp`, usage) and `main()` | ui, mcp |

## Dependency direction

```
app -> ui -> http -> core
        |  \-> storage -> core
        |  \-> scripting -> core
        |  \-> openapi -> core
        \---------> core
```

Only `ui` and `app` may use Qt. `core`, `storage`, `http`, `scripting` and `openapi` stay Qt-free so
they can be tested alone and reused (for example by a future CLI runner).

## Request flow

1. The user clicks Send in `MainWindow`, which asks the current tab's `RequestEditor` to build a
   `core::Request` from its widgets.
2. The editor asks its send-context provider (`CollectionWiring`) for the effective auth and
   options: `core::effectiveAuth` / `effectiveOptions` over the current folder tree, with the
   editor's own unsaved settings standing in for the stored request's, plus the collection folder.
3. `RequestController::send` calls `detail::prepareRequest` (`send_prepare.h`): it resolves the
   request with `core::resolveRequest`, then the auth and the text options (proxy URL, certificate
   paths) with the same variable scopes, applies the auth (`core::applyAuth`) and makes relative
   file paths absolute. If any `{{variable}}` stays unresolved it emits
   `failed("Unresolved variable: ...")` and sends nothing. Send passes one `core::FunctionContext`
   (the request's folder names, one instant) so `{{Uuidv4}}`-style functions are evaluated, the
   same one the scripts of that send get; a failing one is refused
   (`Function {{<text>}}: <reason>`). **Copy as curl** calls the same
   `prepareRequest`, so the command is what Send would send; it differs only in tolerating
   unresolved variables (they stay as `{{name}}` and are named in the status message) and in
   passing no function context (function placeholders stay as typed). It applies
   the app's defaults (redirects followed, TLS verified) and exports Manual and None proxies
   (`--proxy`, `--noproxy '*'`) and the client certificate and key (`--cert`, `--key`); the key's
   passphrase is not exported. Only the fields in use are resolved: the auth fields of the chosen
   kind and the proxy URL in Manual mode. A scratch tab (no collection) sends with its own auth and
   options.
   A header whose name or value has a line break is refused on Send (`Header "<name>" contains a
   line break; not sent`, followed by ` (check the variables it uses)` when the typed header, or
   the auth that makes it, uses a variable: a value that ends in a newline, for example) and left
   out of Copy as curl (the status line says so), since it would add another header. A line break
   in the name is shown as `⏎`.
4. It emits `started()` and runs the send pipeline (`detail::runPipeline`, `send_pipeline.h`) on a
   worker thread of its own pool (8 MiB stacks, at most `QThread::idealThreadCount()` threads),
   passing a shared `http::CancelToken`: the pre-request scripts (collection, folders outermost
   first, request) edit the request and the variables, then the request is prepared with the
   scopes after the scripts (a refusal, a script error or a cancel stops here, nothing is sent),
   then `http::send` (the System proxy mode is libcurl's environment-variable handling), then the
   test scripts, in the same order, with the response. Without pre-request scripts the refusal
   check runs before `started()`, as before. Copy as curl never runs scripts.
   The body is kept up to `http::kMaxResponseBytes` (200 MB); past that the transfer is aborted and
   the response comes back with `truncated` set.
5. `http::send` returns a `SendResult` (a `core::Response` or an `ErrorKind` plus message).
6. A `QFutureWatcher` delivers the result back on the UI thread: first the scripts' variable
   edits go to `SendContext::applyEdits` (bound at press time to that collection and environment;
   environment and collection values to the local files through
   `CollectionSession::applyVariableEdits`, globals to `globals.yaml`), then `testsFinished`,
   `consoleOutput`, and `finished(Response)` or `failed(QString)`; the tab's `RequestEditor` hands
   it to its `ResponseView`. Clicking Send again while busy cancels (the button reads "Cancel").

## OAuth 2.0

See [oauth2.md](oauth2.md) for the user-facing rules.

- **In the send pipeline.** `detail::runPipeline` runs the OAuth 2.0 step (`oauth2Step`,
  `send_pipeline.cpp`) after the pre-request scripts and `prepareRequest`, just before
  `http::send`. `prepareRequest` leaves OAuth 2.0 alone, so Copy as curl shares it unchanged and
  only looks up a stored token (`request_editor.cpp`; it never fetches or waits). The step is
  skipped when the request has an enabled `Authorization` header. It resolves the settings with
  the scopes after the scripts and asks the broker for a token. Only a separate `wire` copy of the
  request carries `Authorization: Bearer <token>`; `result.sent` and the test scripts' `req` see
  `Bearer ••••••`. Scripts have no auth API.
- **The token broker** (`detail::TokenBroker`, `token_broker.h`) holds one collection's tokens
  by owner (`core::ownerKey`: the collection, a folder or a request) and environment. Each
  `CollectionSession` owns one, and the scratch tabs share one memory-only broker. `obtain` is
  thread-safe and runs on the send's pool thread. A valid token is used; otherwise one fetch per
  (owner, environment) runs (refresh, else Client Credentials) and concurrent sends with the same
  settings wait for it. The file is re-read before a refresh. Every write of
  `tokens.local.yaml` (`storage::saveToken`) runs on the broker's own (UI) thread through a
  queued signal.
- **Login worker threads.** Get New Access Token (`AuthEditor::onGetToken`, `auth_tab.cpp`)
  checks the settings first: Token URL and Auth URL set, and an Auth URL that starts with
  `http://` or `https://`. It then starts `detail::OAuth2Login` (`oauth2_login.h`) on the UI
  thread. The token request (`http::requestToken`) and the callback listener each run on a
  detached thread that co-owns the login's `Workers` state (cancel tokens and results). Results
  come back to the UI thread as queued signals. Destroying the login (Cancel, closing the
  dialog, quitting) cancels both and waits at most 1 s, so quitting never blocks on a worker.
- **The 127.0.0.1 listener** (`http::listenForCallback`, `callback_listener.h`) is the only
  server socket in the app. It is a raw socket in `mr_http`, bound to `INADDR_LOOPBACK` only,
  on the Callback URL's port or a free one (empty URL or port `0`). The redirect URI then names
  the port it got. It serves only the reply page for the expected `state` and stops on the first
  such reply, on cancel (checked every 100 ms) or after 5 minutes. The browser is opened (through
  `openUrl`) only at an `http` or `https` Auth URL: once the listener is ready, or at once for a
  Callback URL that is not on this machine (no listener; the user pastes the redirect URL).

## Response view

`ResponseView` shows the status (coloured by class), time (phases in the tooltip), size, HTTP
version, the headers, and the body in one of four modes: Pretty (JSON), Raw, Hex (the first 64 KiB)
and Image. The default is chosen from the content: images by `Content-Type: image/*`, binary
(NUL or invalid UTF-8 in the first 64 KiB) as Hex, JSON as Pretty. Work that can be heavy never
runs on the UI thread by default: image decoding and the pretty-printing of a body above 256 KB
(`detail::kPrettyOnUiThreadBytes`) run on a worker thread, which also builds the text document
(`PreparedDocument`), so only attaching it runs on the UI thread; the hex view only formats 64 KiB;
at most 8 MiB of text enter the editor, cut at a character boundary. Above 256 KB
(`detail::kWrapLongLinesBytes`) lines longer than 16,384 characters are broken for display, in Raw
and Pretty. Above the highlight limit (2 MB by default) a body is shown raw and unhighlighted until
the user presses **Highlight anyway**, which asks first. Highlighting works on the editor's
document, so it runs on the UI thread: `CodeEditor` highlights a read-only text above 256 KB in
slices of 10 to 100 ms queued as posted events (each as long as the rest of the event loop took
since the last one; `KSyntaxHighlighting::AbstractHighlighter` line by line,
formats set per block), instead of `QSyntaxHighlighter`'s single pass; new content stops a
running pass. The display-only breaks do not count toward the highlight limit.

## Collections

A collection is a folder of readable files (see [file-format.md](file-format.md)).

- **Session.** `CollectionSession` (one per open collection) loads the folder through
  `storage::loadCollection`, owns the in-memory `core::Collection` and applies every change
  (edit, add, rename, move, delete) to it first.
- **Autosave.** Changes are saved 500 ms after the last one; closing a tab or a collection and
  quitting flush at once. There are no "save?" prompts.
- **File watching.** The session watches its folder. Its own saves are recognised and ignored;
  changes by other programs reload the affected request into unmodified tabs, and a removed or
  renamed collection folder is reported on the status bar while open tabs keep their content.
- **Tree and tabs.** `CollectionTree` shows every open session. Activating a request makes
  `CollectionWiring` (internal to `ui`) open or focus a `RequestEditor` tab in `RequestTabs`; edits
  flow tab -> session -> autosave, and renames, moves and removals flow back to retarget or close
  tabs.
- **Recent collections.** File › Recent Collections lists the last 10 opened folders (`AppState`,
  newest first, shown as the user opened them, deduplicated by canonical path). A folder that is
  gone is shown disabled with "(not found)"; so are collections remembered as open that could not be
  reopened at start, and **Forget Missing Collections** drops both kinds.
- **Restart.** `AppState` keeps the open collections and tabs in `QSettings`; `MainWindow` saves
  them on close (collections also whenever one is opened or closed) and restores them on start.
- **Never lose data.** The app never deletes or overwrites a file it did not write. Files are
  written atomically (temp file, then rename) and only when their meaning changes. A file that
  cannot be parsed is skipped, named in a warning, and never overwritten or deleted, not even by
  an explicit Delete of its folder. New slugs avoid every name in use on disk (stray scripts,
  plain directories, notes), so the app never adopts a file or directory it did not create; a
  folder is renamed by renaming its directory, so everything in it moves along. A collection
  with a newer `version` is refused and left untouched. If the collection folder disappears
  (for example `git checkout`), edits stay in memory and are saved when it comes back; closing
  or quitting with edits that still cannot be saved lists them in a warning first.

## Variables, environments and local files

- **Scopes.** `core::buildScopes` turns the collection, the folders above the request, the active
  environment, the globals and their current values into `VariableScopes`, searched script-local,
  folder (nearest first), environment, collection, then global; a current value (even `""`) beats the stored one. Current values of names that no scope
  declares (*local-only* values, e.g. set by a script) resolve too, and the environment editor shows
  them as italic rows with **Declare**. `detail::prepareRequest` is the only place that resolves
  them for Send and Copy as curl; the editors' highlighting asks the same scopes.
  A request in flight keeps the scopes captured when it was sent.
- **Names are snake_case.** `core::isValidVariableName` (`^[a-z][a-z0-9_]*(:[a-z][a-z0-9_]*)?$`) is the one rule:
  a collection with another name in any of its files is not opened and globals with one are not
  loaded (nothing is written; `docs/file-format.md`), the variable editors refuse it on Apply,
  scripts' `set`/`unset` throw, and OpenAPI import converts names.
- **Completion.** `core::listVariables` lists every name in scope once with its winning scope
  (secret values blanked at the source). Typing `{{` or Ctrl+Space in any field that resolves
  variables opens a popup of them (`variable_completer.h`); it never writes a file.
- **Stored vs current vs secret.** Stored values live in tracked YAML (`collection.yaml`,
  `environments/<slug>.yaml`). Current values and the values of secret variables live only in
  `collection.local.yaml` and `environments/<slug>.local.yaml`. `saveLocal` creates a missing
  `.gitignore` (`*.local.yaml`) before it creates the first local file; an existing one is never
  edited, and the session warns once if it does not exclude them (a later `!` line that undoes the
  pattern counts as not excluding). A secret has no stored value at all, and one without a current
  value falls back to a lower scope's non-secret value. `CollectionSession` saves them on their own
  and never through `saveCollection`, so sending and switching environments never touch a tracked
  file.
- **Active environment.** Each open collection remembers its own, in `QSettings` through
  `AppState` (not in the collection). If it disappears on disk the combo falls back to "No
  environment" with a status message.
- **App-level data directories.** `ui::AppPaths` gives the platform config directory
  (`globals.yaml`) and data directory (`history/history.jsonl`, `cookies/<key>.json`); the
  recent-collections list lives in `QSettings`. Nothing app-level is ever written inside a
  collection.
- **Cookie jars.** `CookieJars` keeps one jar per collection folder and environment (scratch tabs
  share one), named by `storage::cookieJarKey`. `http::send` is given the jar's cookies and returns
  the updated ones through libcurl's in-memory cookie engine.
  Session cookies are never written. Renaming an environment moves its jar to the new key
  (`CookieJars::rename`) unless a jar of the new name exists; duplicating copies no cookies.
- **History.** `HistoryStore` records each sent request as typed (placeholders unresolved, typed
  credentials emptied) with its response on one background thread; see [history.md](history.md).

## Scripting

`mr_scripting` embeds QuickJS-ng v0.18.0 (library only: no `quickjs-libc`, so no file system,
process or timer API). `cmake/patch_quickjs.cmake` patches it at configure time so the interrupt
handler runs every 100 operations instead of 10,000 (a steady-clock read and an atomic cancel
load); the wall-time limit and Cancel then hold to within a few dozen long built-in calls (with a
1 s limit a loop of `indexOf` over a 3 MB string stops after 1.1 s, over 30 MB after 2.7 s, over
60 MB after 6 s, RelWithDebInfo build; it took 19 s for 3 MB with the old check every 1,000).
The allocator also checks time and Cancel at every 64th allocation and refuses that one allocation
when either has run out, but only while the compiled script runs: never while the engine starts,
the API is set up or QuickJS compiles (the script itself, `eval`, the Function constructors). The
patch adds `JS_IsCompiling` for that. Unpatched, QuickJS-ng's compiler does not survive a refused
allocation (it reads and patches byte code it could not write); the patch also makes a compile
that runs out of memory (the memory limit can still be hit while compiling) fail cleanly with the
usual out-of-memory error.
Every script run gets a fresh runtime and context with a memory limit enforced by the allocator
(QuickJS's own limit is off); what the API makes the host keep (variables, coalesced edits, the
request, test results) is charged against the same limit, and host functions turn C++
exceptions into JavaScript errors. `scripting::runPreRequest` and `runTests` install `req`,
`res`, `env`, `collection`, `globals` and `vars` as host functions plus a small JavaScript glue
and prelude (`test`, `expect`), and work on copies: a `core::ScopeValues` snapshot goes in, the
changed request and a list of `core::VariableEdit`s come out. The module never sees Qt or a file.

In `ui`, `detail::runPipeline` runs pre-request scripts, `prepareRequest`, `http::send` and tests on
a pool thread (8 MiB stacks; scripts need at least 4 MiB). The runner (`RunnerWindow`, order from
`detail::runOrder`) calls the same `RequestController::send` once per request, the next one when
the previous finished; it fixes the active environment when Run is pressed. Scripts run only from
Send and the runner: opening, importing, editing and Copy as curl never run them. Variable edits
come back to the UI thread and are saved as current values only (`*.local.yaml`, `globals.yaml`).
The API and its limits are in [scripting-api.md](scripting-api.md).

## Skins and appearance

`ui::loadSkins` reads the four built-in skins from Qt resources (`src/ui/skins/`) and the user's
skin folders from `<configDir>/skins` once, at start; a broken user skin is skipped with a warning
shown in the status bar. `ui::applyAppearance` applies the saved skin (`win2000` if it is gone),
then the font override, and publishes the highlight limit. `applySkin` sets the Qt style, palette,
font and stylesheet and stores the editor theme name in the application property
`mr.editorTheme`; each `CodeEditor` re-reads it on the palette change Qt sends to every widget, so
View › Skin needs no restart. See [skins.md](skins.md).

## Manual

The user manual (`docs/manual/`) and the reference pages it links (`docs/*.md`) are bundled as Qt
resources (`qt_add_resources(mr_ui manual …)` in `src/ui/CMakeLists.txt`, every file listed) at
`:/manual/<chapter>.md` and `:/manual/reference/<name>.md`. `detail::ManualLibrary` loads them once:
the pages and their `##` headings with GitHub-style anchors, link resolution (`resolve`: a bundled
page, an `http`/`https` link, a missing page or a refused link) and a plain-text search (page order,
at most 5 hits per page and 150 in all; a phrase may run across two adjacent text blocks of one
section, never into a heading). `ManualWindow` is the one non-modal manual window
(`ManualWindow::show`): contents, search (250 ms after typing stops), Back and Forward, the page
and a message line. It is owned by the root window above the widget that asked, never by a popup
menu, a modal dialog or a window deleted on close such as the runner; when a modal dialog opens
while it is shown (an application event filter on the dialog's show event) it moves under it once
so it is not blocked, and back to its owner and geometry when the dialog goes. Owned windows stay
above their owner, so the manual first steps aside (`detail::placeAside`: beside the dialog, at
least 360 px wide, else above or below it, at least 240 px high) so it does not cover the dialog;
with no room it does not follow and stays blocked behind it (F1 in the dialog, an explicit ask,
still moves it under the dialog). After a nested dialog closes it follows the outer one only when
there is room beside it, else it goes home. Wayland ignores client window positions, so there the
step aside has no effect and the dialog may be covered. `installHelpKey`
(called by `MainWindow`) installs an app-wide event filter for F1: from the focused widget up its
parents, the first help topic set with `setHelpTopic` (the script editors: the scripting tutorial;
the Auth tab: the auth chapter; the environment editor: chapter 04; the import wizard and the
export dialog: chapter 08; the runner: chapter 07; the history dock and the cookies dialog: chapter
09; Preferences: chapter 10), else `index.md`.

The viewer reads nothing but the bundle: `ManualBrowser::loadResource` answers only with images
under `:/manual/images/`, its document never falls back to files or `data:` URLs, and foreign
images are replaced by their alt text before layout (from the Markdown source before Qt 6.8, whose
text formats keep none). Links are not followed by Qt (`setOpenLinks(false)`):
a bundled page opens in the window, an `http`/`https` link opens in the system browser only on a
click (through `openUrl`; `Could not open the browser` when that fails), and any other link is
refused. The manual makes no network access of its own.

## Startup, CLI and packaging

`main()` parses the command line first (`mr_app_cli`): `--version` prints
`Millenium Requester <version>` without creating a GUI, `--smoke-test` opens the main window on
temporary settings and paths and exits, anything else prints usage with exit code 2. The packaging
scripts in `packaging/` and the release workflow run both options on every package before it is
published. See [releasing.md](releasing.md).

## MCP server

`--mcp <dir>` builds a `QCoreApplication` (no widgets) and calls `mr::mcp::runMcp`. A reader thread
(`StdinRelay`) reads stdin, frames lines with `LineBuffer` and posts each to the main thread, where
`Server` dispatches it to a tool; the reply is written to stdout at once. Tools work on one headless
`ui::CollectionSession` (autosave off, `flush()` after each write), so they share the window's
storage, validation, slugs and outside-change detection: an open window reloads after an agent's
write. Read tools serve a copy redacted with `storage::redactCollectionCredentials`; write tools
refuse typed credentials. `check_script` and the sends run in `detail::pipelinePool` (8 MiB
stacks), the sends through `detail::runPipeline` with a read-only `TokenBroker` (no writes, no
refresh), cookies read and never stored, and no edits applied (`run_folder` carries them to the
next request in memory). The send switch (`mcp/allowSend`) is read at each call.

## Mock server

`http::MockServer` (`mr_http`, cpp-httplib) serves the mock routes on `127.0.0.1` only; it runs no
scripts, reads and writes no files and makes no outgoing connections. In `mr_ui`,
`detail::MockController` (`mock_controller.*`), owned by `MainWindow`, holds the one server. It is
off at every start; Tools › Mock Server starts it on the `Mock server port` preference (`mock/port`,
1024 to 65535, default 8086), read at each start, so a changed port applies at the next start.
`start` only binds the port and spawns the listener thread, so it runs on the UI thread (a few
milliseconds); a busy port (also one held on `0.0.0.0`, found by a probe socket that binds `0.0.0.0`
without listening and closes at once) reports `Port <port> is in use; change it in Preferences` and
leaves the action unchecked. Requests are answered on the server's own threads. While it runs, the
status bar shows `Mock server: http://127.0.0.1:<port>`. Unchecking the action, closing the main
window and destroying it stop the server; `stop` wakes any `/delay` wait and returns within about a
second.

## Threading rule

Network I/O and scripts never block the UI: they only run inside the send pipeline on a worker
thread (or, for an OAuth 2.0 login, on the login's worker threads), and results return to the UI
thread through Qt signals. The mock server answers on its own threads (see
[Mock server](#mock-server)). `send` is thread-safe (one libcurl handle per call) and cancellation
is cooperative through `CancelToken`. File › Open Sample Collection copies the samples on a
worker thread the main window owns (the menu item is disabled meanwhile); the window stops and
joins it when it is destroyed, and a stopped copy removes what it wrote.

Collection saves run on the UI thread. A save first reloads the collection (so a change made on
disk is never overwritten) unless nothing can have changed: no watcher notification arrived since
the last load, no reload is scheduled, and every file and directory the last load looked at still
has its size and modification time (a new or removed file changes its directory's time, so an
outside change the watcher has not reported yet is still caught).

A stamp whose time is less than 2 s before now, or after now, is racy: a change in the same tick
of the file system's clock (a few ms on Linux, 2 s on FAT) can keep it, so it counts only after a
look at what is there (the bytes the save cache saw for a file the load reads, the names the load
saw for a directory, including a plain one that is not watched). When that look fails for a file,
the save cache forgets the file. "Now" is the earlier of the client's clock and the modification
time of the file the session wrote last (the file system's own clock, read again at each save), so
a file server whose clock runs behind or ahead of the client's still has racy stamps. Only files
changed within 2 s before that "now", or after it, are racy; older files are trusted by their
stamp. A save reads the racy files once more and the rest by stamp only. On a local disk "now" is
the time of the session's last save, so the files of that save stay racy until the next save, and
a file changed outside after it stays racy too: the first save after an outside edit always looks
at the bytes, and reloads. On a file server whose clock runs ahead of the client's, each file the
session writes carries a time ahead of the client's clock and stays racy until the client's clock
passes it by 2 s, so while the session keeps writing, every save reads again the files of the
recent saves, not the whole collection.

Paths are normalised (`storage::pathKey`) only where they come from outside: the collection
directory at open and each path the watcher reports. Every other path (the save's, the
snapshot's) is built from the normal directory and used as a key as it is.

The write step keeps a `storage::SaveCache` per open collection: a file is read again only when its
stamp changed or the watcher reported it or its directory. For a file above 64 KB the cache keeps a
SHA-256 digest instead of the bytes, and it keeps a file's canonical form only when that differs
from the bytes. The watcher reports the app's own writes too. Before a reload, the session reads
each reported file and compares it with the bytes the cache last wrote or read there. It compares
each reported directory's names with those of the last load plus the files written since, and reads
every file in it the cache knows. A file the load reads that saves never read
(`collection.local.yaml`, `environments/<slug>.local.yaml`) passes when its stamp is unchanged and
not racy: it has its own watch, so an edit in place is reported for the file itself.
`tokens.local.yaml` is never read by a load. When everything matches, the reports were the app's own
writes: no reload runs, and the snapshot and cache take the new stamps. Anything else reloads: an
outside edit (even one that keeps size and time), or a new or removed file.

A save of one edited request in a 1,000-request collection takes about 20–35 ms in a Debug build,
and checking the watcher's reports after it takes about 7 ms (it reads the written folder's files).
The first save after opening, and a reload after an outside change (or after the app's own
renames, moves, deletes and current-value writes), read every file: about 0.1 s for a
1,000-request collection. This is a known limit; moving storage off the UI thread is a planned
improvement.

## Where to start reading

- `src/core/include/mr/core/model.h`: the data everything else passes around.
- `src/http/include/mr/http/client.h`: the whole HTTP contract in one header.
- `src/storage/include/mr/storage/store.h`: the on-disk contract.
- `src/ui/include/mr/ui/collection_session.h`, `request_controller.h`, then `main_window.h`.
- `tests/`: each test file shows how its module is meant to be used.

## OpenAPI import and export

`mr_openapi` is Qt-free. `loadSpec` parses a file (YAML or JSON) through yaml-cpp's event API into
an order-preserving JSON tree under the size limits, and loads relative `$ref` files inside the
spec's folder. `importSpec` maps it to a `core::Collection`; `exportSpec` maps a collection or
folder to a document. In `mr_ui`, `ImportWizard` reads and maps the spec off the UI thread
(`QtConcurrent`) and writes a new collection off it too; an import into an open collection saves on
the UI thread like any collection save (`CollectionSession::importFolder`: one sync and one save,
with the spec's credential variables renamed when the collection already uses their names).
`ExportDialog` maps and writes off the UI thread. A new collection is written by `mr_storage` into a
missing or empty folder. See [openapi.md](openapi.md).

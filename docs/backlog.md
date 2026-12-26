# Backlog

Known bugs, gaps and costs left after v0.1.0. Each entry is ready to become a GitHub issue: copy
the title, the text and the labels. Entries marked `good first issue` are small and need no deep
knowledge of the code. Remove an entry in the PR that fixes it.

Sources: the deferred lists of PRs #2 to #6, the review notes of Plan 7 and the reviews of the
wave 1 bug sweep (entries from those cite its code). Each entry was checked
against the code of v0.1.0, some by running code; items already fixed are not listed. Two
Windows-only entries could not be checked here and need a Windows run: "The file watcher holds
directory handles on Windows" and "Collection keys of unreachable UNC paths". File and line references are to that version.

## Packaging and releases

### Windows exe has no icon; no window icon anywhere

- **What happens:** `millenium_requester.exe`, its Start-menu shortcut and the taskbar show the
  default Windows program icon. Linux has `packaging/icons/millenium-requester.svg` for the desktop
  file, but the app never calls `setWindowIcon`, so title bars show a generic icon everywhere.
- **Where:** `src/app/CMakeLists.txt`, `src/app/main.cpp`, `packaging/icons/`,
  `packaging/windows/installer.iss` (no `SetupIconFile`).
- **Fix:** add a `.ico` made from the SVG and a `.rc` file with an `IDI_ICON1 ICON` line to the
  Windows sources of the executable; set `SetupIconFile` in the installer; call
  `QApplication::setWindowIcon` with the SVG from Qt resources.
- **Done when:** Explorer, the installer, the Start menu and the title bar show the app icon.
  `good first issue`

### Linux packages ship libcurl 7.81

- **What happens:** the AppImage and tar.gz are built on Ubuntu 22.04 and bundle its libcurl 7.81.
  Redirects follow 7.81's rules, and 7.81 lacks the fixes and options of later versions (the client
  falls back from `CURLOPT_PROTOCOLS_STR` to the older bit masks).
- **Where:** `.github/workflows/release.yml` (`linux` job), `src/http/src/client.cpp:377-382`.
- **Fix:** build a current libcurl (with OpenSSL and nghttp2) in the release job and bundle it, or
  move the build to a newer base once glibc 2.35 is no longer the target.
- **Done when:** the `libcurl.so` inside the AppImage is 8.x and the smoke test passes.

### Linux packages bundle only the xcb and offscreen platform plugins

- **What happens:** on a Wayland desktop the app runs through XWayland. There is no native Wayland
  window (no fractional scaling from the compositor, blurrier text on HiDPI).
- **Where:** `packaging/linux/build-appimage.sh` (`EXTRA_PLATFORM_PLUGINS=libqoffscreen.so`).
- **Fix:** add `libqwayland-generic.so` (and the Wayland client libraries) to the AppImage; keep xcb
  as the default and let `QT_QPA_PLATFORM=wayland` pick Wayland.
- **Done when:** `QT_QPA_PLATFORM=wayland ./Millenium_Requester-*.AppImage` opens a native window.

### AppImage needs glibc 2.35 or newer

- **What happens:** the packages are built on Ubuntu 22.04, so they do not start on older
  distributions (Debian 11, Ubuntu 20.04, RHEL 8).
- **Where:** `.github/workflows/release.yml` (`runs-on: ubuntu-22.04`).
- **Fix:** build in an older container (for example a manylinux-style image) with Qt 6.8 from aqt.
- **Done when:** the AppImage starts on Debian 11.

### Binaries are unsigned

- **What happens:** Windows SmartScreen shows "Windows protected your PC" for the installer and the
  exe; users must choose More info › Run anyway. Nothing proves a download came from this project
  except `SHA256SUMS` on the same release page.
- **Where:** `.github/workflows/release.yml`, `packaging/windows/`.
- **Fix:** sign the Windows exe and installer (for example through a free code-signing programme for
  open-source projects) and publish a signature for `SHA256SUMS` (GPG or Sigstore).
- **Done when:** the release has signed Windows binaries and a verifiable checksum signature.

### CI never builds the `release` preset

- **What happens:** CI builds the `ci` preset (RelWithDebInfo) only. The `release` preset (Release,
  `-O3` with GCC, MSVC `/O2`, warnings as errors) is built only by the release workflow, which runs
  on a tag or on PRs that touch packaging paths. A warning that appears only in Release breaks the
  release, not CI.
- **Where:** `.github/workflows/ci.yml`, `.github/workflows/release.yml` (`pull_request.paths`).
- **Fix:** let one CI job build the `release` preset, or add `src/**` to the release dry-run paths.
- **Done when:** a Release-only warning fails a normal PR. `good first issue`

### Long line in THIRD_PARTY_NOTICES.txt

- **What happens:** line 46 is 119 characters; the rest of the file wraps at about 80.
- **Where:** `THIRD_PARTY_NOTICES.txt:46`.
- **Done when:** every line fits in 80 columns. `good first issue`

## Scripting (`mr_scripting`, send pipeline)

### The response is copied for tests

- **What happens:** the send pipeline copies the whole response into the test script's input, so
  memory use near the 200 MB body cap can reach about twice the body size.
- **Where:** `src/ui/src/send_pipeline.cpp:114` (`tests.response = *sent.response`).
- **Fix:** move the response into the test input and back into the result after the run, or share
  it through a `std::shared_ptr<const core::Response>`.
- **Done when:** a test checks that the body buffer is the same before and after the test run (no
  copy).

### Small scripting cleanups

- **What happens:**
  - `src/scripting/src/api_vars.cpp:32`: the `st.stored == nullptr` branch of `storedMapOf` can no
    longer be reached from the script entry points, which refuse first; it only guards other uses
    of `ApiState`.
  - `src/scripting/src/api_run.cpp`: the constant for the missing-snapshot refusal has no `///`
    comment and is a `const char*`.
  - A run refused for a missing stored snapshot in the tests path leaves `results` empty, with no
    row saying why (the refusal is reported, but the Test Results tab shows nothing).
- **Fix:** comment or remove the branch; add the `///` comment and make it a `std::string_view`;
  decide whether a refused tests run shows one error row.
- **Done when:** each item is gone or decided. `good first issue`

## UI: request editor and Copy as curl (`mr_ui`, `mr_core`)

### CR LF in a body becomes LF

- **What happens:** the body editor is a `QPlainTextEdit`; `setPlainText` and `toPlainText` turn
  `\r\n` and a lone `\r` into `\n` (checked with Qt 6). Opening and editing a request whose raw body
  has CR LF line ends saves it with LF.
- **Where:** `src/ui/src/body_tab.cpp:239-266`.
- **Fix:** remember the line-end style when loading and restore it in `body()`, or keep the
  original text while the user has not edited it.
- **Done when:** a raw body with CR LF survives open, edit elsewhere in the request, and save.

### Switching the body kind clears undo

- **What happens:** changing the body kind calls `setContent(toPlainText())`, which calls
  `setPlainText` and empties the editor's undo history.
- **Where:** `src/ui/src/body_tab.cpp:184-188` (`showKind`).
- **Fix:** change only the highlighting language; do not reset the text.
- **Done when:** a test types, switches JSON → Raw, and `undo()` still works. `good first issue`

### Copy as curl leaves out the default 30 s timeout

- **What happens:** Send uses a 30 s timeout when none is set (`send_prepare.cpp:65`). Copy as curl
  fills in the defaults for redirects and TLS but not for the timeout, so the command has no
  `--max-time`.
- **Where:** `src/ui/src/request_editor.cpp:412-414`, `src/core/src/curl_export.cpp:216`.
- **Fix:** also set `timeoutMs = value_or(30000)` before `toCurl`.
- **Done when:** Copy as curl of a request without options contains `--max-time 30`.
  `good first issue`

### Copy as curl: small cleanups

- **What happens:**
  - `src/core/src/curl_export.cpp:164`: `const auto body = headOnly ? Body{} : resolved.body;`
    copies the whole body on every Copy as curl, also for large raw bodies of other methods.
  - `tests/core/curl_export_test.cpp`: the HEAD test does not check that no `Content-Type` header
    is exported for a HEAD request with a JSON body.
  - `tests/core/environment_test.cpp`: the new variables test goes through `listVariables`, so it
    covers `entriesOf` only indirectly.
- **Fix:** bind a reference to a `static const Body` for HEAD; add the `Content-Type` assertion;
  add a direct `entriesOf` case.
- **Done when:** each item is gone. `good first issue`

## UI: response view (`mr_ui`)

### Large single-line bodies stall the UI briefly

- **What happens:** Qt's layout of one long line costs about 0.3 s per MB. Long lines are wrapped
  for display only above 2 MB (`kWrapLongLinesBytes`), so a 1–2 MB single-line body stalls the UI
  for about 0.3–0.6 s. A forced highlight of an 8 MB body runs on the UI thread, with no warning.
  A forced highlight of display-wrapped JSON can colour strings oddly across the inserted breaks.
  Pretty mode never wraps: only `showRawBody` does. With the highlight limit raised in Preferences
  (up to 8 MB), a 2–8 MB JSON body whose pretty form holds one multi-MB string is shown highlighted
  and unwrapped on the UI thread, without Highlight anyway; the default 2 MB limit is not affected.
- **Where:** `src/ui/src/response_format.h:22`, `src/ui/src/response_view.cpp:295-310` (Pretty),
  `src/ui/src/response_view.cpp:362-395` (`onPrettyDone`, `showRawBody`),
  `src/ui/src/code_editor.cpp`.
- **Fix:** wrap long lines from a lower size (for example 256 KB), in Pretty as in Raw; warn before
  a forced highlight above the limit.
- **Done when:** a 2 MB single-line JSON body, and with the limit at 8 MB a 4 MB JSON body holding
  one 3 MB string, show in Raw and Pretty without a stall over 100 ms.

### The 8 MB display cut can split a character; invalid UTF-8 is replaced silently

- **What happens:** the Raw view decodes the first 8 MB with `QString::fromUtf8`. A multi-byte
  character cut at that point, and any invalid UTF-8 in a body shown as Raw, become U+FFFD without a
  note (checked with Qt 6).
- **Where:** `src/ui/src/response_view.cpp:379-382` (`showRawBody`).
- **Fix:** move the cut back to a character boundary; add the note "Invalid UTF-8 shown as �" when
  the decoded text contains replacements the body did not.
- **Done when:** tests cover a cut inside a character and a body with an invalid byte.
  `good first issue`

### Response view test gaps

- **What happens:** `wrapLongLines` never splits a CR LF pair (`response_format.cpp:41`), but no
  test has a `\r` at the wrap column. `LargeJsonAboveTwoMbStillFormatsOffTheUiThread` starts its
  clock after `showResponse` returns, so it cannot catch work done on the UI thread inside the call.
- **Where:** `tests/ui/response_view_test.cpp`, `tests/ui/appearance_test.cpp:236-252`.
- **Done when:** a CR LF test exists and the clock starts before `showResponse`. `good first issue`

## UI: skins (`mr_ui`)

### A stylesheet with syntax errors is accepted silently

- **What happens:** Qt drops broken rules without a message, so a skin author gets no hint.
- **Where:** `src/ui/src/skin.cpp` (`loadOne`).
- **Fix:** check the stylesheet by applying it to a hidden widget and catching Qt's "Could not parse
  stylesheet" message (`qInstallMessageHandler`), then add a warning.
- **Done when:** a skin whose `.qss` has a syntax error loads with a warning in the status bar.

### Stylesheet `url()` reads local images; selector cost is unbounded

- **What happens:** a user skin's stylesheet can point `url(...)` at any image file the app can
  read, and a stylesheet with very many rules can make every repaint slow. Documented in
  [skins.md](skins.md); only the 1 MB size cap applies.
- **Where:** `src/ui/src/skin.cpp`.
- **Fix:** reject `url(` values outside the skin's folder, and cap the number of rules.
- **Done when:** a stylesheet with `url(/etc/...)` loads with a warning and without that rule.

### Skin warnings: late non-UTF-8 folders and built-in warnings are dropped

- **What happens:** the loader stops at the 64th loaded user skin, so a non-UTF-8 folder name that
  sorts after it is never reported. `builtInSkins` loads with `warnings == nullptr`, so a warning in
  a built-in manifest (an unknown palette role, a bad colour) is dropped. A built-in that fails to
  load already fails `BuiltInSkinsLoad`.
- **Where:** `src/ui/src/skin.cpp:233-245`, `:272-282`; `tests/ui/skin_test.cpp:88`.
- **Fix:** collect the built-ins' warnings in the test; keep listing folders after the cap to report
  bad names.
- **Done when:** a warning from a built-in manifest fails `ctest`. `good first issue`

### Stylesheet colours do not reach the text around a coloured method

- **What happens:** in the collection tree, the History list and the request tabs, a row or tab
  whose method has a colour draws its own text, the rest of it in the palette's `Text` or
  `WindowText`. A stylesheet `color` rule on `QTabBar::tab`, `QTreeView::item` or
  `QListView::item` is ignored there, so a qss-only dark skin can show dark names on a dark tab.
  `docs/skins.md` documents it (set the palette roles, or `"methods": {}`).
- **Where:** `src/ui/src/method_delegate.cpp` (`MethodDelegate::paint`),
  `src/ui/src/request_tab_bar.cpp` (`RequestTabBar::paintEvent`).
- **Fix:** let the style draw the whole text with a clip that leaves out the method word's
  rectangle, then draw only the method word in its colour.
- **Done when:** a test skin with `QTabBar::tab { color: #eeeeee }` and
  `QTreeView::item { color: #eeeeee }` shows the names in `#eeeeee` and the method in its colour.

### Method colours: small tab-title gaps

- **What happens:**
  - While a tab is dragged, and until the tabs have settled, every title is drawn uncoloured
    (the slide offsets are private to `QTabBar`).
  - A title with `&` is drawn with the `&`, but `QTabBar` sizes the tab as if it were a mnemonic,
    so such a tab is about one character tight.
- **Where:** `src/ui/src/request_tab_bar.cpp`.
- **Fix:** escape `&` as `&&` in `RequestTabs::refreshTitle` and draw one `&` (keeping
  `tabText()` callers in mind); for the drag, track the slide offsets or draw the coloured
  titles in the moving-tab image.
- **Done when:** a test shows a `&` title as wide as its text, and the colours stay during a drag.

## Storage (`mr_storage`)

### Save cache: the stamp is taken after the rename

- **What happens:** `rememberWritten` (`src/storage/src/store_common.cpp`) stats a file after
  renaming it into place. A program that writes the file between the rename and the stat gets its
  stamp recorded with the app's contents; only a watcher report or a later stamp change corrects
  it. The window is a few microseconds.
- **Where:** `src/storage/src/store_common.cpp` (`rememberWritten`, `writeIfChanged`).
- **Fix:** stat the temporary file before the rename (the rename keeps the time), or say in a
  comment why the window is accepted.
- **Done when:** the stamp cannot belong to another writer's contents, or the comment says why it
  may.

### Save cache keeps about three times the collection in memory

- **What happens:** each open collection's `storage::SaveCache` holds every file's contents, its
  canonical form and a copy of each request: about three times the collection's bytes (a 2 MB
  body costs about 6 MB). `store.h` states it; nothing bounds it.
- **Where:** `src/storage/include/mr/storage/store.h` (`SaveCache`), `src/storage/src/store.cpp`
  (`saveFolder`).
- **Fix:** keep a digest instead of the contents for large files, or drop the canonical form when
  it equals the contents.
- **Done when:** a collection with a 2 MB body costs less than twice its bytes in the cache.

### Small storage cleanups

- **What happens:**
  - `src/storage/src/format_common.cpp` (`doubleQuoted`): each invalid UTF-8 **byte** becomes
    U+FFFD (a truncated `\xE2\x80` gives two), where Unicode's "maximal subpart" practice gives
    one. `docs/file-format.md` says "bytes that are not valid UTF-8 are written as U+FFFD", which
    matches the code.
  - `tests/storage/format_test.cpp`: the UTF-8 oracle repeats the production decoder; it has no
    overlong (`\xC0\xAF`) or surrogate (`\xED\xA0\x80`) vector.
  - The before-compare and before-rename test hooks (`store_common.cpp`) are read by every
    production save, also on the token-save thread. Setting one while a save runs is a data race;
    no comment says to set them only while no save runs.
  - `renameAllOrUndo` (`src/storage/src/store_internal.h:57`) returns `bool`, and both callers
    ignore it.
  - `store.cpp` (`saveFolder`): `existsButUnreadable(ctx, pre)` is evaluated twice per request
    script (cached, so cheap).
  - `writeNewCollection` (POSIX): `rename()` of the temporary folder replaces an *empty* directory
    created at the target after the existence check. Nothing is lost, but a re-check just before
    the rename would rule it out.
- **Fix:** keep per-byte replacement or switch to maximal subparts (and the doc with it); add the
  two vectors; add the thread comment to both hooks; mark `renameAllOrUndo` `[[nodiscard]]` or
  make it `void`; evaluate the check once; re-check the target before the rename.
- **Done when:** each item is gone or decided. `good first issue`

## UI: collections, sessions and shutdown (`mr_ui`)

### Racy stamps are missed when the file server's clock runs behind

- **What happens:** a stamp less than 2 s old is racy and is checked by its bytes or names
  (`kRacyStampWindow`, `src/ui/src/collection_session_watch.cpp`). The age is measured with the
  client's clock. On a network file system whose server clock runs more than 2 s behind the
  client, no stamp is ever racy, so a change made in a stamp's clock tick is caught only by the
  watcher.
- **Where:** `src/ui/src/collection_session_watch.cpp` (`stampNow`, `kRacyStampWindow`).
- **Fix:** measure "recent" against a time from the same file system (as git compares with the
  index file's time), for example the time of a file the session writes, or treat stamps newer
  than the client's clock as racy too.
- **Done when:** a test with stamps set 10 s in the future and in the past still finds a
  same-tick change.

### Session: watcher paths are normalised on every lookup

- **What happens:** `storage::pathKey` builds a `lexically_normal` path for every save-cache and
  snapshot lookup (about a thousand per save of a 1,000-request collection). It costs little at
  these sizes but is repeated work.
- **Where:** `src/storage/src/store_common.cpp` (`pathKey`, `lookupIn`),
  `src/ui/src/collection_session_watch.cpp`.
- **Fix:** keep keys normal from where they are built (`root_ / rel`) and normalise only watcher
  paths.
- **Done when:** a save normalises only the paths the watcher reported.

### Logout does not save state

- **What happens:** the app never handles `QGuiApplication::commitDataRequest`, so when the session
  ends (logout, shutdown) pending edits, open tabs and cookie jars are saved only if Qt closes the
  main window normally first.
- **Where:** `src/ui/src/main_window.cpp`, `src/app/main.cpp`.
- **Fix:** connect `commitDataRequest` to flush every session, the cookie jars, history and
  `AppState`.
- **Done when:** a test emits `commitDataRequest` and finds the pending edit on disk.

### The file watcher holds directory handles on Windows

- **What happens:** `QFileSystemWatcher` watches every collection directory. On Windows it keeps a
  change-notification handle open per directory, which can stop other programs (Explorer, git)
  from renaming or deleting those directories while the collection is open. This is Qt's Windows
  behaviour and cannot be checked from this code or on Linux.
- **Where:** `src/ui/src/collection_session_watch.cpp:87`, `:325`, `:346` (`watcher_.addPaths`).
- **Fix:** on Windows, watch only the collection root with `ReadDirectoryChangesW` (recursive), or
  release the watcher while the app is in the background.
- **Done when:** on Windows, a watched sub-folder can be renamed in Explorer while the collection is
  open.

### Pipeline drain test cannot fail

- **What happens:** `ClosingTheWindowDuringAScriptReturnsPromptlyAndLeavesNoWorker` still passes
  with `detail::pipelinePool().waitForDone()` removed from `~MainWindow` (checked). It guards the
  prompt close, not the drain.
- **Where:** `tests/ui/script_send_test.cpp:379`, `src/ui/src/main_window.cpp:231`.
- **Done when:** removing the drain makes a test fail.

### Collection keys of unreachable UNC paths

- **What happens:** on Windows, for a collection at `//server/share/x` whose server is down,
  `CollectionWiring::key()` walks up one ancestor at a time and calls `canonicalFilePath` on each;
  on a dead SMB share each call can block for the network timeout. The walk can also reach `/`,
  which Qt resolves against the current drive, so the key becomes `C:/server/share/x`. Keys only
  merge the recent and open lists, so the effect is at worst a missed merge or a slow rebuild of
  the Recent menu (it runs on the UI thread). Found by reading; not reproduced on Windows.
- **Where:** `src/ui/src/collection_wiring.cpp:200-220` (`key`), called from
  `src/ui/src/app_state.cpp:76-99`, `src/ui/src/main_window_recent.cpp:63-67`,
  `src/ui/src/main_window.cpp:401`.
- **Fix:** stop the walk at a UNC `//server/share` root (return the cleaned path), and do not stat
  past it.
- **Done when:** a Windows test gives `//server/share/x` (no drive letter) for an unreachable share
  and the walk stats at most the share root.

### A save failing at quit shows no error

- **What happens:** at quit `~MainWindow` settles every running send, so script edits land, and
  then destroys the sessions, which save what is pending. A save that fails then (for example
  `Refusing to write through a symbolic link: …` for a symlinked `collection.yaml` whose content
  changed) has no status bar or dialog left to report to, so the user never learns the edit was
  not saved. The pattern predates Plan 7; the symlink refusal makes it reachable.
- **Where:** `src/ui/src/main_window.cpp:222-240` (`~MainWindow`), the session save path in
  `src/ui/src/collection_session.cpp`.
- **Fix:** save the sessions in `closeEvent` before the window goes, and show failures there (keep
  the window open, or log them to a file in `AppPaths` when there is no way to show them).
- **Done when:** a test that makes a save fail at close sees the error reported.

## HTTP client and listeners (`mr_http`)

### Port probe reads other bind errors as "in use"

- **What happens:** on POSIX the port probe maps every bind error other than `EACCES` to `InUse`
  (`src/http/src/port_probe.cpp:65`). `EADDRNOTAVAIL` or `ENOBUFS` then shows `Port <port> is in
  use; ...` for the mock server and the OAuth 2.0 callback listener, where the real bind used to
  give `Cannot start the mock server: <reason>`.
- **Where:** `src/http/src/port_probe.cpp`, `src/http/src/mock_server.cpp`,
  `src/http/src/callback_listener.cpp`.
- **Fix:** return `Free` for errors other than `EADDRINUSE` and `EACCES` (the "cannot tell" rule
  the probe already uses when it cannot create a socket) and let the real bind report them.
- **Done when:** a probe failing with `EADDRNOTAVAIL` leads to the real bind's message.

### Windows and macOS: checks still open

- **What happens:** these were reasoned about but never run on the platform:
  - Mutual TLS with Schannel: `client.cpp` passes the client certificate and key as blobs; a real
    handshake on Windows is untested, and the "TLS backend refuses the blob" fallback is
    practically dead (libcurl stores blobs for any backend; Schannel fails at the handshake).
  - Restarting the mock server or the callback listener on the same port on Windows, where the
    probe runs against the old server's `TIME_WAIT` sockets and httplib may use
    `SO_EXCLUSIVEADDRUSE` (`RestartOnSamePortAfterUseWorks`).
  - `PortHeldOnWildcardIsInUse` on macOS (BSD `SO_REUSEADDR` rules).
- **Where:** `src/http/src/client.cpp`, `src/http/src/port_probe.cpp`, `tests/http/`.
- **Fix:** run those tests on Windows and macOS CI and a real mTLS handshake against a test
  server with a client CA on Windows; fix what fails.
- **Done when:** each check has passed on its platform, or has an issue of its own.

### Small HTTP cleanups

- **What happens:**
  - `src/http/src/client.cpp:339-367`: the comment on the blob fallback promises more than the
    code gives (see above).
  - `client.cpp:326`: `readWholeFile` sits outside `#ifdef MR_HTTP_CERT_BLOBS` with
    `[[maybe_unused]]`, though only the blob code uses it.
  - `client.cpp:351`: the `Cannot read ...: cannot be read` message is built by hand instead of
    with `readFailure` (`body.cpp`), so the two formats can drift.
  - `tests/http/client_test.cpp`: `GTEST_FLAG_SET(death_test_style, "threadsafe")` is never
    restored; `QuitDuringALoginLeavesNoCrash` also passes without its fix on Linux.
  - `tests/http/socket_test_helpers.h`: `socket_test::Socket` duplicates the raw-socket helpers in
    `callback_listener_test.cpp` and `mock_raw_test.cpp`; its `::send`/`::recv` casts to `int`
    would warn under `-Wsign-conversion`.
  - `tests/http/callback_listener_test.cpp`: the connection-eviction test does not check that the
    closed connection is an idle (or the oldest) one, and has an unneeded 200 ms sleep;
    `CancelAfterTheOutcomeKeepsTheOutcome` may pass without a cancel during the drain on a slow
    machine.
  - `src/http/src/callback_listener.cpp:291`: `kPollSlice` only aliases
    `detail::kCallbackPollSlice`.
- **Fix:** reword the comment; move the function into the `#ifdef`; use `readFailure`; restore
  the flag; move the older tests to the shared helpers and fix the casts; strengthen the two
  tests; use the detail constant.
- **Done when:** each item is gone. `good first issue`

## OAuth 2.0 (`mr_http`, `mr_storage`, `mr_ui`)

Deferred from Plan 8's OAuth 2.0 work (`docs/oauth2.md`). The first three are non-goals of the
design, listed so they can be picked up when someone asks.

### Password, Implicit and Device Code grants

- **What happens:** only Client Credentials and Authorization Code with PKCE are offered. OpenAPI
  schemes with only `implicit` or `password` flows are not imported.
- **Where:** `src/core/include/mr/core/model.h` (`OAuth2Grant`), `src/http/src/oauth2.cpp`,
  `src/ui/src/auth_tab.cpp`, `src/openapi/src/import_auth.cpp`.
- **Fix:** add the grant to the model, YAML, token request and form. Device Code needs a polling
  dialog; Implicit is discouraged by OAuth 2.1 and could stay out.
- **Done when:** the grant fetches a token against `tests/support/test_server.h` and the import
  maps its flow.

### Extra token and authorization parameters

- **What happens:** there is no field for `audience`, `resource`, `prompt` or other provider
  parameters. A parameter can go into the Auth URL's query, but not into the token request body.
- **Where:** `src/core/include/mr/core/model.h` (`OAuth2Settings`), `src/http/src/oauth2.cpp`.
- **Fix:** add a list of extra parameters (name, value, where: authorization, token or both) to the
  settings and the YAML; history and export must treat their values as possible credentials.
- **Done when:** a test sees an `audience` in both the authorization URL and the token request.

### No retry after a 401

- **What happens:** a request sent with a token the server has revoked gets `401`; the app does not
  fetch a new token and send again.
- **Where:** `src/ui/src/send_pipeline.cpp`.
- **Fix:** on `401` with an OAuth 2.0 token the app added, drop the token, fetch or refresh once and
  resend (scripts must not run twice).
- **Done when:** a test server that refuses the first token gets one retry with a new one.

### Token broker: lost save at quit, exception safety, runner note

- **What happens:**
  - A broker whose last reference drops on a worker after the event loop has ended is never
    deleted: its queued save is lost (the token is fetched again next run).
  - A `bad_alloc` between `lock.lock()` and `landing.landed = true` makes `~Landing` lock the
    mutex the same thread holds (self-deadlock).
  - Run Folder shows no `Fetched a new access token` or `Refreshed the access token` note.
- **Where:** `src/ui/src/token_broker.cpp` (`Landing`, `obtain`), `src/ui/src/runner_window.cpp`.
- **Fix:** flush pending saves from the worker path or at teardown; declare `landing` before the
  `unique_lock` (or unlock in `~Landing` only when not held); add a note column or tooltip to the
  runner.
- **Done when:** a test sees the token saved when the broker is released after the event loop, and
  the runner shows the note.

### Small OAuth 2.0 cleanups

- **What happens:**
  - `src/ui/src/collection_wiring.cpp:416`: clang-format split a trailing comment across the call
    (`*item); // a new tab ...`).
  - `tests/ui/oauth2_ui_test.cpp:625` and `:681` use fixed `QTest::qWait` before negative
    assertions (`PropertiesDialogUsesCurrentValues`, `CancelSlowClientCredentials`).
  - Clang Debug builds under `ctest -j8` sometimes fail the timing tests
    `Spec.HugeFileOfTinyScalarsIsRefusedQuicklyAndCheaply` and
    `Spec.LargeMappingsLoadInLinearTime`; they pass alone.
- **Fix:** put the comment on its own line; wait for a signal or a short `waitFor` that must time
  out; give the timing tests a margin or mark them `RUN_SERIAL`.
- **Done when:** each item is gone. `good first issue`

## Samples and the mock server (`mr_http`, `mr_ui`)

### Sample descriptions live only in the test scripts

- **What happens:** the request model has no description field, so each sample explains itself in
  the first comment lines of its `.test.js`. A user has to open the **Tests** tab to read it,
  and the tree shows no hint.
- **Where:** `samples/collection/*/*.test.js`, `src/core/include/mr/core/model.h`.
- **Fix:** add a `description` field to requests (file format, editor, OpenAPI import and export)
  and move the comments there.
- **Done when:** each sample shows its description without opening a script, and the file format
  doc lists the field.

### The sample copy runs on the UI thread

- **What happens:** **File › Open Sample Collection...** copies about 60 small files and moves them
  into place on the UI thread (a refused move is retried every 50 ms, for at most 1 s per copy).
  That is quick on a local disk but could pause the window on a slow network share.
- **Where:** `src/ui/src/sample_copy.cpp` (`copySamples`), `src/ui/src/main_window.cpp`
  (`askOpenSampleCollection`).
- **Fix:** run the copy off the UI thread and open the collection when it finishes.
- **Done when:** the window repaints during a copy that is slowed down by a test hook.

### Mock delay cap: the message hard-codes the number

- **What happens:** `kMockTooManyDelaysMessage` (`src/http/src/mock_routes.h:35`) says "at most 4"
  apart from `kMockMaxConcurrentDelays`, which the docs quote too. `mock_server.h` documents the
  test accessor with the name of the `detail` constant, which no public header shows, and the
  `std::atomic<int>` delay count is read outside its mutex only by that accessor.
- **Where:** `src/http/src/mock_routes.h:31-36`, `src/http/include/mr/http/mock_server.h`,
  `src/http/src/mock_server.cpp`.
- **Fix:** add `static_assert(kMockMaxConcurrentDelays == 4)` next to the message (or build the
  text from the constant); say "at most 4" in the public comment.
- **Done when:** changing the constant without the message fails to compile. `good first issue`

## OpenAPI (`mr_openapi`, import wizard)

### Export copies the whole document to choose a marker

- **What happens:** `toYaml` (`src/openapi/src/yaml_json.cpp`) calls `doc.dump(...)` to build a
  full JSON copy of the document only to choose the non-character marker, doubling peak memory on
  a large export. The rewrite after it assumes yaml-cpp never splits a double-quoted scalar across
  lines; no test pins that.
- **Where:** `src/openapi/src/yaml_json.cpp` (`toYaml`), `tests/openapi/`
  (`NonCharacterSurvivesYaml`).
- **Fix:** choose the marker by walking the strings (or check it inside `emitString`); add a title
  over 80 characters with a non-character in the middle to `NonCharacterSurvivesYaml`.
- **Done when:** an export makes no full copy of the document, and the long-title case passes.

### Small OpenAPI cleanups

- **What happens:**
  - `tests/openapi/spec_test.cpp` (`AliasAsMappingKey`): `operator[]` on a `const Json&` turns a
    missing key into an assert or undefined behaviour instead of a test failure.
  - `src/openapi/src/spec.cpp:486-489`: the `resolve` fallback (`safeKey` on a `refKeys` miss)
    skips the main-file alias added at load; the two paths differ (unreachable for refs collected
    at load).
  - `foldCase` is ASCII-only: on Windows, non-ASCII file names that differ only in case load
    twice. Warning `where` values now show lower-cased file names on Windows.
  - `examples_internal.h` and `spec_internal.h` are not listed in `add_library(mr_openapi ...)`
    (`src/openapi/CMakeLists.txt:1`); the `typeOf` `///` comment is in both `examples.cpp` and
    `examples_internal.h`.
  - `yaml_json.cpp` includes `import_internal.h` only for `lowerAscii`.
  - `docs/openapi.md:177`: "The "512 MB" in the message is the limit itself." reads oddly.
  - `FolderExportUsesGrandparentAuth` does not assert `components.securitySchemes.bearerAuth`.
  - Import into an open collection: the note `Renamed credential variables the collection already
    uses:` now also lists non-credentials (`username`, `client_id`), and no test follows a renamed
    OAuth 2.0 `client_id` or API-key value.
  - Import wizard (`src/ui/src/import_wizard.cpp`): a storage error ending in `.` would give `..`
    in `Could not write the collection: <error>.` (none does today); `FailedWriteSaysNothingWasLeft`
    covers the message, not the cleanup (the storage tests do).
- **Fix:** use `.at()`; share one `fileKey()` helper; say "ASCII letter case" in `docs/openapi.md`
  or fold Unicode, and keep the written names for `where`; list the headers and keep the comment
  on the declaration; move `lowerAscii` to a small shared header; drop the sentence; add the
  assertion; say "auth variables" (code and docs) and add the OAuth 2.0 and API-key cases; trim a
  trailing `.` and add a comment to the test.
- **Done when:** each item is gone or decided. `good first issue`

## Tests and build

### Test gaps from earlier plans

- **What happens:**
  - `MissingFolderYamlReportedOnce` says "a later loss is reported again" but never removes
    `folder.yaml` a second time (`tests/ui/collection_session_test.cpp:734-758`).
  - Nothing tests the "Too many files to watch" message (`collection_session_watch.cpp:353`).
  - No test round-trips a disabled header or an empty-valued header through the request editor
    (`RequestEditor::setItem` then `item()`).
  - No test switches the body kind away and back and checks that the form rows are kept.
  - No test sends a body file path with `..` (`send_prepare.cpp:17-29` joins it to the collection
    folder as is).
  - No test sends a custom method (for example `PURGE`) and checks what the server receives.
  - The renaming of an environment's cookie jar has no test for a failed removal of the old file
    (`cookie_jars.cpp:157-161`).
  - `SecondRunOfIdleRunnerRetargets` runs the collection twice, so it cannot tell a retarget from a
    rerun (`tests/ui/runner_test.cpp:371`).
  - The case-insensitive branch of folder-script deletion only runs on a case-insensitive file
    system (Windows and macOS CI); Linux skips it (`tests/storage/store_test.cpp:845-890`).
- **Where:** `tests/`.
- **Done when:** each point has a test (the last one: a vfat or ciopfs mount on Linux when
  available). Each point can be its own `good first issue`.

### Test server: atomics declared after the server

- **What happens:** several tests declare `TestServer server;` and then the `std::atomic` counters
  its handlers write. Locals are destroyed in reverse order, so the counters go before the server
  thread stops; a late request would write to a destroyed object.
- **Where:** for example `tests/ui/main_window_test.cpp:76-77`,
  `tests/ui/request_tabs_test.cpp:136-138`, `tests/ui/request_controller_test.cpp:294`.
- **Fix:** declare the counters before the server.
- **Done when:** no test declares state used by a handler after its `TestServer`.
  `good first issue`

### Test server: 200 ms read timeout

- **What happens:** the test server's read timeout is 200 ms (`tests/support/test_server.h:25`). A
  slow CI machine that pauses a client for longer can fail a test.
- **Where:** `tests/support/test_server.h:23-25`.
- **Fix:** raise it to a few seconds, keeping only the TLS-mismatch test fast with its own timeout.
- **Done when:** the suite passes under `stress` on a loaded machine. `good first issue`

### Send-shortcut test helper takes the last match

- **What happens:** `MainWindow` tests look for the action with `Ctrl+Return` and keep the last one
  found, while `request_tabs_test.cpp` stops at the first.
- **Where:** `tests/ui/main_window_test.cpp:176-181`.
- **Done when:** both use one helper that fails when more than one action has the shortcut.
  `good first issue`

### `qt_wait.h` needs gtest and Qt6::Test from its users

- **What happens:** `mr_test_support` links only httplib, but `qt_wait.h` includes `<QTest>` and
  `<gtest/gtest.h>`; every target that includes it must link both itself.
- **Where:** `tests/CMakeLists.txt:3-5`, `tests/support/qt_wait.h`.
- **Fix:** add a `mr_qt_test_support` interface target that links `GTest::gtest` and `Qt6::Test`.
- **Done when:** `mr_ui_tests` gets them through that target. `good first issue`

### yaml-cpp could build as a shared library

- **What happens:** the build sets `BUILD_SHARED_LIBS OFF` around yaml-cpp, but yaml-cpp reads its
  own cached option `YAML_BUILD_SHARED_LIBS`. A user who sets it to ON gets a shared yaml-cpp that
  the packages do not install.
- **Where:** `cmake/Dependencies.cmake:38-48`.
- **Fix:** `set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)`.
- **Done when:** `-DYAML_BUILD_SHARED_LIBS=ON` still gives a static yaml-cpp. `good first issue`

### No include checking

- **What happens:** missing includes that compile by accident on one standard library break on
  another (they were found by hand in earlier reviews). `.clang-tidy` has no include check.
- **Where:** `.clang-tidy`.
- **Fix:** enable `misc-include-cleaner` and fix what it reports.
- **Done when:** CI runs it with warnings as errors.

## Docs

### Lines over the wrap width

- **What happens:** many Markdown lines are longer than 100 characters, for example
  `docs/architecture.md:32`, `docs/file-format.md:279`, `src/http/README.md:4`,
  `src/openapi/README.md:7` and `README.md:27`.
- **Done when:** no Markdown line outside tables, code and links is over 100 characters.
  `good first issue`

## Manual

### Copy as curl's HEAD note is not in the manual

- **What happens:** Copy as curl of a HEAD request with a body says
  `— HEAD sends no body; body left out` (`src/ui/src/request_editor.cpp:512`), but no manual page
  mentions it.
- **Where:** `docs/manual/02-requests-and-responses.md` (Copy as curl).
- **Fix:** add a sentence that a HEAD request's body is left out, quoting the note.
- **Done when:** the note is quoted in the manual. `good first issue`

### Manual screenshots

- **What happens:** the manual (`docs/manual/`) has no pictures; chapters describe each window in
  words only. The viewer already shows bundled images from `:/manual/images/`.
- **Where:** `docs/manual/`, `docs/manual/images/` (bundled by the glob in
  `src/ui/CMakeLists.txt`).
- **Fix:** take screenshots in the Windows 2000 skin, add them under `docs/manual/images/` and
  link them from the chapters with alt text.
- **Done when:** chapters 01–03 and 06 have at least one screenshot each, and
  `Bundle.LinksAndImagesResolve` passes. `good first issue`

### Manual opened before a modal dialog stays blocked

- **What happens:** the manual moves under a modal dialog only when F1 is pressed in that dialog.
  A manual window that was open before the dialog opened stays blocked behind it (no scrolling,
  no search) until the user presses F1 in the dialog.
- **Where:** `src/ui/src/manual_window.cpp` (`ManualWindow::show`).
- **Fix:** follow `QApplication::focusChanged` or the modal widget's show event and reparent the
  manual then, without the flicker a plain reparent on every focus change gives.
- **Done when:** a manual opened before the Properties dialog can be scrolled and searched while
  the dialog is open, with no F1 press.

### Refused images show `[image]` before Qt 6.8

- **What happens:** an image the viewer refuses (not bundled) is replaced by its alt text, but the
  alt text is only readable with Qt 6.8 or newer; with Qt 6.5 to 6.7 every refused image shows
  `[image]`.
- **Where:** `src/ui/src/manual_window.cpp` (`imageStandIn`).
- **Fix:** read the alt text from the Markdown source (`ManualPage::images` with its alt) when
  `QTextFormat::ImageAltText` is not available.
- **Done when:** a refused image shows its alt text on Qt 6.5.

### Manual search matches within one paragraph only

- **What happens:** search looks at each rendered text block (paragraph, list item, table cell)
  alone, so a phrase that spans two blocks is not found.
- **Where:** `src/ui/src/manual_library.cpp` (`ManualLibrary::search`).
- **Fix:** also match across the boundary of adjacent blocks of one section, joined by a space.
- **Done when:** a phrase made of the end of one list item and the start of the next is found.

### macOS: request-tab cycling shortcut is taken by the system app switcher

- **What happens:** the request tabs cycle with `Qt::CTRL | Qt::Key_Tab` and
  `Qt::CTRL | Qt::SHIFT | Qt::Key_Tab`. On macOS `Qt::CTRL` is Cmd, so the keys are Cmd+Tab and
  Cmd+Shift+Tab, which the system app switcher takes: the app never sees them and tabs cannot be
  switched by keyboard.
- **Where:** `src/ui/src/request_tabs.cpp:26-31`; `docs/manual/11-keyboard-shortcuts.md`.
- **Fix:** on macOS bind `Qt::META | Qt::Key_Tab` (the physical Control key) and its Shift form,
  or the macOS convention Cmd+Shift+] / Cmd+Shift+[; update the chapter's macOS note and keep
  `ManualShortcuts.TableMatchesApp` passing on the macOS runner.
- **Done when:** on macOS the keys in the chapter switch request tabs. `good first issue`

### F1 topics only for script editors and Auth

- **What happens:** F1 opens a matching chapter only from a script editor (the scripting
  tutorial) and the Auth tab (the Auth chapter); everywhere else it opens the start page.
- **Where:** `setHelpTopic` calls in `src/ui/src/request_editor.cpp`, `src/ui/src/auth_tab.cpp`,
  `src/ui/src/properties_dialog.cpp`.
- **Fix:** add topics for the environment editor (chapter 04), the import wizard and export dialog
  (chapter 08), the runner window (chapter 07), the cookies dialog and history (chapter 09) and the
  Preferences dialog (chapter 10).
- **Done when:** F1 in each of those opens its chapter. `good first issue`

# Backlog

Known bugs, gaps and costs left after v0.1.0. Each entry is ready to become a GitHub issue: copy
the title, the text and the labels. Entries marked `good first issue` are small and need no deep
knowledge of the code. Remove an entry in the PR that fixes it.

Sources: the deferred lists of PRs #2 to #6, the review notes of Plan 7 and the reviews of the
wave 1 and wave 2 bug sweeps (entries from those cite their code). Each entry was checked
against the code of v0.1.0, some by running code; items already fixed are not listed. File and
line references are to that version; those of the wave 2 entries are to the code after that
sweep.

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

## HTTP client and listeners (`mr_http`)

### Windows: mutual TLS with Schannel is untested

- **What happens:** `client.cpp` passes the client certificate and key to libcurl as blobs. A real
  mutual-TLS handshake on Windows (Schannel) has never run, and the "TLS backend refuses the
  blob" fallback is practically dead: libcurl stores blobs for any backend, and Schannel would
  fail at the handshake instead. The test suite has no TLS test server with a client CA.
- **Where:** `src/http/src/client.cpp`, `tests/http/`, `tests/support/test_server.h`.
- **Fix:** add a TLS test server (127.0.0.1, a generated server certificate and client CA) to
  the test support, and a test that sends a request with a client certificate on every platform.
- **Done when:** a mutual-TLS request passes on Windows CI with Schannel.

### Small `mr_http` test gaps

- **What happens:** two checks are weaker than the code they cover. No test drives a real bind
  error to `Cannot listen for the login reply: <reason>`; only `PortProbe.OtherBindErrorsAreFree`
  pins the mapping (an `EADDRNOTAVAIL` on 127.0.0.1 is hard to provoke).
  `SeventeenthConnectionClosesTheOldestIdle` checks that no other idle connection closed only at
  the moment the oldest one ends, so a wrong close that comes later is missed.
- **Where:** `src/http/src/callback_listener.cpp:533-540`, `tests/http/callback_listener_test.cpp`,
  `tests/http/port_probe_test.cpp`.
- **Fix:** add a bind-error seam (or a test-only address) that makes the real bind fail with
  another error; in the eviction test, check the other 15 connections again after a short wait.
- **Done when:** a listener test sees `Cannot listen for the login reply:`, and the eviction test
  fails when a second idle connection is closed later.

## Collections on disk (`mr_storage`, `mr_ui`)

### Windows tree watch reports every `.git` change

- **What happens:** the recursive watch of a collection root reports everything below it. A
  collection that is also a git repository sends every `.git` change across threads, only for the
  UI thread to drop it. A large `git` operation can overflow the 64 KB change buffer, which clears
  the save cache and reloads the whole collection: safe, but wasteful.
- **Where:** `src/ui/src/win_tree_watcher.cpp` (`run`, the `FILE_NOTIFY_INFORMATION` loop).
- **Fix:** in the worker, skip names that are `.git` or start with `.git\` before emitting.
- **Done when:** on Windows, a `git commit` inside an open collection emits no report and causes
  no reload. Windows only; Linux CI cannot show it.

### Windows tree watch never retries a refused root

- **What happens:** a root whose recursive watch fails once (a share blip before the first change,
  a passing refusal of the first read, a root removed and recreated within the reload delay) is
  watched per folder until the collection is reopened. The per-folder handles bring back the
  original bug: folders cannot be renamed from outside while they are open. The app now logs
  `Cannot watch the folder tree of <folder>; changes are watched per folder instead`, but it never
  tries again.
- **Where:** `src/ui/src/win_tree_watcher.cpp` (`watch`, `refused_`),
  `src/ui/src/collection_session_watch.cpp` (`rearmWatcher`).
- **Fix:** record a refusal only when the first read in `watch` is refused, and let one later
  rearm retry the tree watch before falling back for good.
- **Done when:** a root that refused once is watched as a tree after the next rearm that succeeds.

### A file the app may not read is reported as "Too many files to watch"

- **What happens:** when adding a watch fails because the file cannot be read (a permission
  refusal), the status bar says `Too many files to watch; changes made outside the app may be
  missed`. That text is right for the inotify limit only. The Task 16 test
  `UnwatchableFileReportsTheWatchLimitOnce` triggers it with a permission refusal.
- **Where:** `src/ui/src/collection_session_watch.cpp:660-703`,
  `src/ui/include/mr/ui/collection_session.h:58`.
- **Fix:** tell the two causes apart (check the file is readable when `addPaths` refuses it) and
  word the second one, for example `Cannot watch <file>; changes made outside the app may be
  missed`; update the docs that quote the message.
- **Done when:** the test above sees the new wording and a real limit still gets the old one.

### Save cache small cleanups

- **What happens:**
  - The large-request shortcut in `saveFolder` skips `writeIfChanged`, so the before-compare test
    hook does not fire for that file. Harmless today; a future race test on a large file would
    silently not run its hook.
  - `saveCollection(dir, c, cache)` relies on `dir` being in `pathKey` form and nothing checks it.
    A future caller with a non-normal `dir` would key the cache differently from the watcher, so
    every save would reload.
- **Where:** `src/storage/src/store.cpp` (`saveFolder`, `saveCollection`),
  `src/storage/src/store_common.cpp:350-370`, `src/storage/include/mr/storage/store.h:182-185`.
- **Fix:** call the hook on the shortcut too; add a debug `assert(dir.native() == pathKey(dir))`
  through a helper that does not bump the read counter the tests check.
- **Done when:** a hook test on a large request sees its hook, and a debug build asserts on a
  non-normal `dir`. `good first issue`

## OpenAPI (`mr_openapi`)

### OpenAPI small cleanups

- **What happens:**
  - `loadSpec` adds a `writtenNames` entry for every file whose written name equals its key
    (always on Linux): redundant, harmless.
  - `anyStringContains` recurses without a bound; it is safe only because document depth is
    limited at load, and nothing says so.
  - The case-folding test in `spec_test.cpp` sits after the closing `} // namespace`, and
    `foldCaseForTesting` is reset by hand, so a throw in `loadSpec` would leave it set.
- **Where:** `src/openapi/src/spec.cpp:397`, `src/openapi/src/yaml_json.cpp:396`,
  `src/openapi/src/spec_internal.h:16`, `tests/openapi/spec_test.cpp:652`.
- **Fix:** skip the `emplace` when the name equals the key; add a comment on the recursion bound;
  move the test into the namespace and reset the flag with a small RAII guard.
- **Done when:** the three are done and the OpenAPI tests pass. `good first issue`

## Request editor, send pipeline and response view (`mr_ui`)

### Request editor and send pipeline small cleanups

- **What happens:**
  - No test edits a body whose dominant line ending is a lone CR, and none asserts that
    `changed()` stays silent on load.
  - `loadedText_` is a second copy of a body that can be large, and `body()` compares the whole
    text on each call; no comment says what that costs.
  - The pipeline test covers only the success path: no pipeline-level check that a script error
    or a refused run still returns the full response.
  - If `scripting::runTests` threw, the response moved into it would be lost; nothing restores it.
  - `ClosingDrainsThePipelinePool` compares `seen` as a raw pointer after the worker ends,
    without a comment that it is never dereferenced.
- **Where:** `tests/ui/request_editor_tabs_test.cpp`, `src/ui/src/body_tab.h:90`,
  `src/ui/src/send_pipeline.cpp:296-307`, `tests/ui/script_send_test.cpp:418-450`.
- **Fix:** add the two editor tests and the error-path pipeline test; a cost comment on
  `loadedText_`; an RAII restore (or a comment) around `runTests`; a comment on the compare.
- **Done when:** the new tests pass and the comments are in. `good first issue`

### Response view and code editor small cleanups

- **What happens:**
  - `SliceHighlighter` keeps a `QTextBlock` across slices. That is safe only because sliced
    content is read-only and every change goes through `startContent`; a direct `setPlainText` on
    a read-only `CodeEditor` above 256 KB would leave it stale. No comment says so.
  - The `CodeEditor` class doc still says highlighting stops above `kMaxPrettyPrintBytes`; the
    limit is the Preferences value.
  - The 6 MB Raw and Large Pretty stall tests assert 500 ms with about 150-200 ms to spare in a
    local Debug build, and they add about 35 s to `mr_ui_tests`.
- **Where:** `src/ui/src/code_editor.cpp` (`SliceHighlighter`),
  `src/ui/include/mr/ui/code_editor.h:50-88`, `tests/ui/response_view_test.cpp:500-570`.
- **Fix:** add the class comment and fix the doc. If a macOS or Windows runner flakes, raise the
  two asserts to 1000 ms rather than shrinking the bodies.
- **Done when:** the comments match the code and the stall tests pass on every CI runner.
  `good first issue`

## Skins and method colours (`mr_ui`)

### One stylesheet rule with a huge selector list bypasses the rule cap

- **What happens:** the cap of 2,000 rules counts top-level blocks. One rule with a huge
  comma-separated selector list (up to the 1 MB stylesheet cap) still costs Qt as many selectors,
  so selector cost stays unbounded.
- **Where:** `src/ui/src/skin.cpp` (`checkedStyleSheet`).
- **Fix:** also count top-level commas in selectors against the cap (or a separate selector cap),
  with a warning, the docs and a test.
- **Done when:** a skin with one rule of 100,000 selectors is refused with a warning and the app
  starts.

### Skin small cleanups

- **What happens:**
  - `checkUrls` matches the `url` keyword literally (any case); a CSS-escaped keyword (`\75rl(`)
    is not detected. Whether Qt's scanner turns it into a URI token is unverified.
  - `gParseFailed` and `gPreviousHandler` are plain globals written from the message handler,
    which other threads may call during the probe.
- **Where:** `src/ui/src/skin.cpp:333` (`checkUrls`), `src/ui/src/skin.cpp:391-396`.
- **Fix:** add a test that `QFrame { background-image: \75rl(/etc/x.png) }` is dropped or never
  loads (or a comment stating the assumption); make the two globals atomic.
- **Done when:** the test passes and the globals are `std::atomic`. `good first issue`

### Method colour small cleanups

- **What happens:**
  - A skin switch that keeps the palette and font but changes the base style may not re-wrap the
    tab bar's proxy style (it waits for `PaletteChange`/`FontChange`).
  - `&&` is turned into `&` after Qt elided the title; a cut inside a pair leaves a lone `&`.
  - The clip around the label is `rect.adjusted(-4, -4, 4, 4)`, a guess; a style drawing further
    out would be clipped.
  - `method_colours_test.cpp` takes the first `findChild<QProxyStyle*>()`; until `deleteLater`
    runs, that may be the old proxy.
  - Windows 11 and macOS native styles are assumed to draw tab labels through
    `proxy()->drawItemText`; only their CI can show it.
- **Where:** `src/ui/src/request_tab_bar.cpp:39-105`, `tests/ui/method_colours_test.cpp:353`.
- **Fix:** re-wrap on a base style change too; un-escape before eliding; derive the margin from
  the style or comment it; take the last `findChildren` match; watch Windows and macOS CI.
- **Done when:** a test switches between two skins with the same palette and font and sees the
  colours, and the method colour tests pass on every CI runner.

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

### OAuth 2.0 small cleanups

- **What happens:**
  - `BadAllocDoesNotDeadlock` passed before its fix (the `~Landing` guard existed): it is a
    regression guard, not a red/green test, and should say so.
  - In that test the detached thread holds a broker copy that can become the last reference.
  - The Debug-only 10 s limit in `tests/openapi/spec_test.cpp:303-306` is a workaround for a
    loaded machine (Release stays at 5 s).
  - The runner's token note is set with `setToolTip` on every column of the row, replacing any
    other tooltip.
  - At quit, a broker torn down on a thread with no event loop posts a `deleteLater` that never
    runs, so it leaks (the data is saved; this predates wave 2).
- **Where:** `tests/ui/oauth2_ui_test.cpp:952`, `src/ui/src/oauth2_login.cpp:161`,
  `src/ui/src/runner_window.cpp:233`, `src/ui/src/token_broker.cpp`.
- **Fix:** a comment on the test; join the thread (or drop the copy before `ended` is set); a
  comment on the margin; append the note to any existing tooltip; delete the broker directly when
  its thread has no event loop.
- **Done when:** the test joins its thread and no broker is left at quit. `good first issue`

## Main window, shutdown and manual (`mr_ui`)

### Shutdown small cleanups

- **What happens:**
  - `askQuitDespite` shows its box on the offscreen platform too, unlike `confirmLosingEdits`; a
    future test that closes a window with a failing save hangs instead of failing.
  - For a collection that is gone with edits pending, the box says `Could not save <name>: ...`
    but no longer lists the unsaved request names.
  - `ClosingDrainsThePipelinePool` returns on a failed `ASSERT_TRUE(waitFor(started))` while the
    pool task still points at stack atomics.
  - `collection_wiring.cpp` has more than one anonymous namespace; the middle one belongs in the
    first.
- **Where:** `src/ui/src/main_window.cpp` (`askQuitDespite`, `confirmLosingEdits`),
  `tests/ui/script_send_test.cpp:438-450`, `src/ui/src/collection_wiring.cpp:199-260`.
- **Fix:** document the offscreen behaviour beside the check (or skip the box there unless a test
  turns it on); append `wiring_->unsavedEdits(session)` to the line; drain the pool before an
  assert can return; merge the namespaces.
- **Done when:** the four are done and the UI tests pass. `good first issue`

### A session checkpoint can ask "Quit Anyway"

- **What happens:** X11 and KDE may send `commitDataRequest` for a session checkpoint, not only
  at logout. A failing save then shows **Quit Anyway** and **Cancel** although nothing quits.
- **Where:** `src/ui/src/main_window.cpp` (`commitData`, `askQuitDespite`).
- **Fix:** when a checkpoint can be told apart (`QSessionManager::isPhase2()` or the platform's
  checkpoint flag), word the buttons **Continue** and **Cancel**.
- **Done when:** a checkpoint with a failing save does not offer to quit.

### Sample copy small cleanups

- **What happens:**
  - The internal signal `sampleCopyFinished` is public in `main_window.h`, which also includes
    `<thread>`, `<atomic>` and `<optional>` for the copy's state.
  - No test cancels the copy in its move phase or before it.
  - Nothing in the UI shows that a copy is running beyond the disabled menu item.
- **Where:** `src/ui/include/mr/ui/main_window.h:116`, `src/ui/src/main_window.cpp`,
  `tests/ui/samples_test.cpp:742`.
- **Fix:** make the signal private (or move the state behind a pimpl); add the two cancel tests;
  show a status message while copying.
- **Done when:** the header has no thread includes and the cancel tests pass.

### Manual window edge cases

- **What happens:**
  - Modal B opened on the main window while modal A is open returns the manual to the main
    window when B closes, where A blocks it until F1 or another modal.
  - `![a](x.png)![b](x.png)` gives one image run with alt `a`; `b` goes to the next run with that
    source.
  - `PhraseAcrossSectionsIsNotFound` has no case with an empty heading, the only case where the
    `next.heading == block.heading` check matters.
  - No test checks that the manual moves once per modal.
  - Reference-style images still show `[image]` before Qt 6.8 (the manual uses none).
- **Where:** `src/ui/src/manual_window.cpp:119-127, 516-530`,
  `src/ui/src/manual_library.cpp:188`, `tests/ui/manual_library_test.cpp:366`.
- **Fix:** track the open modals and return to the newest one still open; keep each image's own
  alt; add the empty-heading case and a test counting the manual's `Show` events for one modal;
  handle reference-style images or say they are not supported.
- **Done when:** each case has a test that passes.

### Manual tests and screenshots small cleanups

- **What happens:** the F1 loop in `manual_ui_test.cpp` returns on a failed `ASSERT_NE(widget,
  nullptr)` and leaks the remaining widgets. The screenshots `main-window.png` and
  `request-and-response.png` show an empty Params grid with a lone checkbox row.
- **Where:** `tests/ui/manual_ui_test.cpp`, `tests/ui/manual_screenshots_test.cpp`,
  `docs/manual/images/`.
- **Fix:** own the widgets with `std::unique_ptr` (or use `EXPECT` and continue); take the
  screenshots on a sample request with params.
- **Done when:** a failing F1 case leaks nothing and the pictures show a filled Params grid.
  `good first issue`

### A cancelled logout can skip the next quit's save warning

- **What happens:** at logout (`commitDataRequest`) with no interaction allowed, failed saves are
  only logged and `quitAnyway_` is set. If another program then cancels the logout, the next
  ordinary quit skips the `Could not save <collection name>: <error>` box once; if the same save
  fails again there, edits are lost with no warning. It needs three rare events in a row.
- **Where:** `src/ui/src/main_window.cpp` (`quitAnyway_`, `closeEvent`, the commit-data slot).
- **Fix:** honour the flag only while the session is ending (`qApp->isSavingSession()`), or only
  when `closeEvent` sees the same list of failures the logout saw.
- **Done when:** a test cancels a logout after a failed save, quits normally with the save still
  failing, and sees the box.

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

## Tests and build

### `qt_wait.h` needs gtest and Qt6::Test from its users

- **What happens:** `mr_test_support` links only httplib, but `qt_wait.h` includes `<QTest>` and
  `<gtest/gtest.h>`; every target that includes it must link both itself.
- **Where:** `tests/CMakeLists.txt:3-5`, `tests/support/qt_wait.h`.
- **Fix:** add a `mr_qt_test_support` interface target that links `GTest::gtest` and `Qt6::Test`.
- **Done when:** `mr_ui_tests` gets them through that target. `good first issue`

### Test support small cleanups

- **What happens:**
  - The raw-socket server thread of the `PURGE` test parses `Content-Length` with `std::stoul`; a
    malformed value throws inside a `std::thread` and ends the whole test process.
  - `CaseInsensitiveDir` (`store_test.cpp`) does not handle a failed `fusermount -u`/`umount`
    (busy mount): the temp folder's recursive cleanup could then run into a live mount. Its
    `chattr` and mount commands go through `std::system` with unescaped paths.
- **Where:** `tests/http/client_test.cpp:537`, `tests/storage/store_test.cpp:55-115`.
- **Fix:** parse with `std::from_chars` and fail the test on a bad value; skip the cleanup (and
  report) when unmounting fails; quote the paths or run the commands without a shell.
- **Done when:** a malformed `Content-Length` fails one test, not the process. `good first issue`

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

### Racy stamps cost a read on every save

- **What happens:** a stamp less than 2 s before "now" (the earlier of the client's clock and the
  time of the session's last write), or after it, is racy and makes a save look at the bytes. On
  a file server whose clock runs ahead of the client's, every stamp stays racy for good, so every
  autosave reads about the whole collection. On a local disk the files of the last save stay racy
  until the next one: one extra read per save. This is correct, but `docs/architecture.md` does
  not state these read costs.
- **Where:** `src/ui/src/collection_session_watch.cpp:126-136` (`racyFrom`),
  `docs/architecture.md` (the racy-stamp paragraph).
- **Fix:** add one sentence on these costs to that paragraph.
- **Done when:** the paragraph names both costs. `good first issue`

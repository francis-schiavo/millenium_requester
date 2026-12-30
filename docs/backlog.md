# Backlog

Known bugs, gaps and costs left after the three bug sweeps of December 2026. Each entry is ready to
become a GitHub issue: copy the title, the text and the labels. Entries marked `good first issue`
are small and need no deep knowledge of the code. Remove an entry in the PR that fixes it.

What is left, and why:

- **Features, kept for later on purpose:** the OAuth 2.0 Password, Implicit and Device Code
  grants, extra token and authorization parameters, a retry after a 401, a description
  field for requests, and encrypted secrets.
- **Work that needs something the project does not have yet:** signed Windows binaries and a
  signed `SHA256SUMS` (a code-signing certificate), packages for distributions older than
  glibc 2.35 (a different build base), and mutual TLS with Schannel (a TLS test server on Windows CI).
- **Small cleanups and test gaps** found by the reviews of the sweeps. None of them loses data
  or breaks a rule in `AGENTS.md`.

Sources: the deferred lists of PRs #2 to #6 and #21 to #24, the review notes of Plan 7 and the
reviews of the three bug sweeps (entries from those cite their code). File and line references are to the code
at the time each entry was written.

## Packaging and releases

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

### Linux package small cleanups

- **What happens:**
  - The tar.gz gets no Wayland smoke run; only the AppImage does. Both use the same `AppRun`
    hook.
  - Some copyright years in the "libraries from Ubuntu 22.04" section of
    `THIRD_PARTY_NOTICES.txt` come from newer Debian or upstream releases, not the exact
    Ubuntu 22.04 versions.
- **Where:** `.github/workflows/release.yml` (`linux` job), `THIRD_PARTY_NOTICES.txt`.
- **Fix:** run the Wayland smoke step on the extracted tar.gz too; take the years from each
  library's `usr/share/doc/<pkg>/copyright` on the runner.
- **Done when:** both packages pass the Wayland run and the years match Ubuntu 22.04.
  `good first issue`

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

### Watch messages and Windows tree watch small cleanups

- **What happens:**
  - When `addPaths` refuses a file, the app checks whether it can read it. A permission change
    between the two gives `Too many files to watch` instead of `Cannot watch <file>`, and that
    message is shown once per session, so a later real limit is not reported.
  - A file the limit refused that later becomes unreadable is reported as `Cannot watch <file>`.
  - Each unreadable file is reported once per session: fixed, then broken again, it is not
    reported again.
  - Windows: an overflow (`ERROR_NOTIFY_ENUM_DIR`) does not count as a delivered change, so a
    watch that overflowed and then ended counts as a refusal. The rule that a watch ending
    before any change counts as a refusal lives in `watch()`, outside the tested
    `TreeWatchRetries` helper. `isGitPath` runs twice per name (worker and `treeReports`).
- **Where:** `src/ui/src/collection_session_watch.cpp` (the readability probe,
  `unwatchableReported_`), `src/ui/src/win_tree_watcher.cpp` (`run`, `watch`),
  `src/ui/src/tree_watch_reports.h`.
- **Fix:** probe once and keep the result with the refusal; reset a file's report when it is
  watched again; set the delivered flag on overflow; move the ended-before-delivering decision
  into the helper; check `.git` names in one place.
- **Done when:** each case above has a test (the Windows ones through the platform-free helper).

### Encrypted secrets

- **What happens:** secret and current values (`*.local.yaml`), OAuth tokens
  (`tokens.local.yaml`), global current values and cookie jars are stored as plain text. Dropped
  for now in December 2026, before any design: the open question is what the lock must stop. A
  copied disk, a backup or a synced folder is stopped by the OS keychain with no prompt; another
  program on the user's own session only by a master password typed at start.
- **Where:** `src/storage` (`saveLocal`, `tokens.h`, `app_data.h`); no crypto library yet.
- **Fix:** decide the threat, then the OS keychain or a master password with a vetted library.
- **Done when:** none of those files holds a secret in plain text.

### Duplicate folder small cleanups

- **What happens:**
  - The app's check for its own writes misses the new folder's directory, so one full reload
    that changes nothing follows a Duplicate (New Folder does the same).
  - If a save fails and the files are then changed outside the app, the copy's folder settings,
    scripts and empty subfolders can be lost (New Folder has the same gap).
  - The copy's order list keeps the slugs of the original's request files that could not be read.
  - No session test checks a two-level copy on disk; the core tests check it in memory.
  - `docs/oauth2.md` does not say that a duplicate starts without a token.
- **Where:** `src/core/src/collection.cpp` (`duplicateFolder`),
  `src/ui/src/collection_session.cpp` (`duplicateFolder`), `docs/oauth2.md` (tokens).
- **Fix:** add new directories to the expected names of the own-write check; keep the pending
  folder files until a save works; drop unread slugs from the copy's order; add the session test
  and the doc line.
- **Done when:** a Duplicate is followed by no reload, and a session test reads a two-level copy
  back from disk.

### Zip export small cleanups

- **What happens:**
  - If writing the temp copy fails, the error names the `mr-zip-*` temp folder, which means
    nothing to the user.
  - A crash during an export leaves an `mr-zip-*` folder in the temp directory; nothing sweeps it.
  - The temp folder has the umask's permissions for a moment before they are set to owner-only
    (it is still empty then).
  - A backslash in a slug made by hand on disk becomes a subfolder when the zip is unpacked on
    Windows.
  - F1 in the Export dialog opens the OpenAPI chapter, not "Share it as a zip".
  - Not tried by hand on Windows (CI builds and tests it).
- **Where:** `src/storage/src/archive.cpp` (`exportCollectionZip`, `writeZip`),
  `src/ui/src/export_dialog.cpp` (`setHelpTopic`).
- **Fix:** report the step that failed without the temp path; sweep old `mr-zip-*` folders of
  this user at start; create the folder owner-only; refuse or replace `\` in entry names; point F1
  at the zip section when that format is chosen.
- **Done when:** each case has a test, and a zip made on Linux unpacks right on Windows.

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

### Unsaved tab small cleanups

- **What happens:**
  - The default skin uses Tahoma, which has no italic face. Whether Windows draws an unsaved tab
    title slanted with it is not checked: Windows CI runs the UI tests on the offscreen platform,
    which finds no fonts there, so `ItalicTitleIsDrawnAndSizedForIt` skips its pixel check.
  - No test pins the tab widening for italic; in most fonts italic is as wide as regular.
  - With an elide mode set, a crowded bar can trim the last italic letter (clipped, never drawn
    past its tab).
  - While saves keep failing, another request you edit turns italic at once with the same error.
  - The accessible tab name starts with U+200B; screen readers get the reason only from the
    tooltip.
  - `collection_wiring.cpp` still has harmless `refreshTitle` calls after `setModified`.
  - `FailedSaveShowsItalicUntilSaved` could restore the folder permissions with a scope guard.
- **Where:** `src/ui/src/request_tab_bar.cpp`, `src/ui/src/request_tabs.cpp` (`setUnsavedReason`),
  `src/ui/src/collection_wiring.cpp`, `tests/ui/request_tabs_test.cpp`.
- **Fix:** check the default skin on real Windows (or give the Windows test run a font); strip the
  mark from the accessible name; drop the extra `refreshTitle` calls; use a scope guard.
- **Done when:** an unsaved tab is seen in italic on Windows with the default skin, and the
  accessible name has no U+200B.

## Skins and method colours (`mr_ui`)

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

### Selector cap small cleanups

- **What happens:**
  - Loose text before a rule (for example `@import url(a,b);`) is counted with the next rule's
    selectors, so its commas count toward the 2,000-selector cap. Rare, and it errs toward
    refusing the skin.
  - No test pins the counting to linear time on a 1 MB stylesheet.
- **Where:** `src/ui/src/skin.cpp` (`splitRules`, `selectorCount`).
- **Fix:** skip at-rules and text that ends in `;` before counting; add a timed test on the
  1 MB case.
- **Done when:** `@import url(a,b);` before one rule counts as one selector. `good first issue`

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

## New Resource and folder variables (`mr_core`, `mr_ui`)

### New Resource small cleanups

- **What happens:**
  - A global with the ID variable's name is not counted as a declaration, so the collection still
    declares it (harmless: the collection wins over globals).
  - A failed save says `Could not add the resource: its folder no longer exists`, which is wrong
    for that case.
  - An existing version folder is matched by its exact name: `V1` is not reused for `v1`.
  - OpenAPI export writes `{categories:last_id}` path parameters and `{{ParentDir(1)}}` as text.
- **Where:** `src/ui/src/collection_tree.cpp` (`newResource`), `src/openapi/src/export.cpp`.
- **Fix:** count globals; give the failed save its own message; match ignoring ASCII case; map a
  namespaced name to a snake_case parameter and resolve `ParentDir` from the folder on export.
- **Done when:** each case has a test.

### Folder variables small cleanups

- **What happens:**
  - A folder delete that fails part way and brings the folder back on reload may drop its
    in-memory current values; the next write to its `folder.local.yaml` then loses them.
  - The OAuth 2.0 token-request refusal for a missing folder secret points at Manage
    Environments, not the folder's Properties › Variables.
  - `Not saved: the folder of "<name>" changed during the send` shows in the status bar only,
    not in the Console.
  - A secret value typed by hand in `folder.yaml` is dropped without the warning
    `collection.yaml` gives.
  - The Properties Variables tab writes its whole list once touched, so a variable added on disk
    while it was open is lost (as in Manage Environments).
- **Where:** `src/ui/src/collection_session.cpp` (`removeItem`), `src/ui/src/send_pipeline.cpp`
  (`unresolvedRefusal`), `src/ui/src/collection_session_env.cpp` (`applyVariableEdits`),
  `src/storage/src/format.cpp`, `src/ui/src/properties_dialog.cpp`.
- **Fix:** re-key only when the folder is gone after the delete; pass the folder secrets to the
  OAuth 2.0 refusal; return the dropped edits so the Console shows them; warn as for the
  collection; merge the tab's changes per name.
- **Done when:** each case has a test.

## MCP server (`mr_mcp`)

### MCP server small cleanups

- **What happens:**
  - A line of deeply nested JSON (about 2 million `[`) crashes the server: the copy and dump of
    the arguments recurse.
  - `run_folder` checks Preferences › Let AI agents send requests only when the run starts.
  - `get_request` returns `request.name`, which `update_request` refuses
    (`Unknown request field "name"`), so a naive round trip fails.
  - With two headers of one credential name (one unticked), an update copies the first one's
    stored value into both.
  - `initialize` always answers protocol version `2025-06-18`, whatever the client asked for.
  - `ReadToolsNeverLeakValues` plants no URL password, proxy password, passphrase, client secret
    or folder or collection auth secret (the code redacts them; no test pins it).
  - `import_openapi` with `file` may follow a `$ref` into a `*.local.yaml` of the folder (no value
    reached a request in tests, but local files should not be read at all).
  - A send blocks the server until it ends; `notifications/cancelled` is ignored.
- **Where:** `src/mcp/src/protocol.cpp`, `src/mcp/src/tools_send.cpp`,
  `src/mcp/src/tools_write.cpp`, `src/mcp/src/tools_vars.cpp`, `tests/mcp/read_tools_test.cpp`.
- **Fix:** cap the JSON depth in `handleLine`; check the switch before each request of a run;
  ignore an unchanged `name`; match credential headers by position; echo a supported version;
  plant the missing values; refuse `*.local.yaml` in spec loading; run sends off the main loop
  and honour cancellation.
- **Done when:** each case has a test. `good first issue`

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

### X11 session-end small cleanups

- **What happens:**
  - The code treats every platform other than Windows and macOS as X11 (the BSDs too); the
    manual says "On Linux".
  - After a logout the user agreed to (Continue Without Saving) is cancelled, an outside
    `QEvent::Quit` with no new `commitDataRequest` (for example an XSMP `Die` without a
    SaveYourself) still skips the save box. The app's own Exit always asks.
- **Where:** `src/ui/src/main_window.cpp` (`commitData`, the quit filter),
  `docs/manual/` (saving at quit).
- **Fix:** say "On Linux and other X11 systems"; drop the agreement when the session manager
  reports the shutdown was cancelled, where the platform tells.
- **Done when:** the manual names the platforms the code means.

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

### Include check and CI small cleanups

- **What happens:**
  - `.clang-tidy` ignores every `yaml-cpp/` header for the include check, `yaml.h` included, so a
    missing `yaml.h` shows only as a compile error.
  - The include check runs on `src/` only; `tests/` has about 766 reports.
  - The `linux-release` job compiles the project and its fetched dependencies from scratch on
    every run (no cache), and MSVC Release (`/O2`) warnings are still built only by the
    release workflow.
- **Where:** `.clang-tidy`, `.github/workflows/ci.yml`.
- **Fix:** ignore yaml-cpp's internal headers only; fix the `tests/` reports and add `tests/` to
  the CI step; cache the fetched dependencies; build the `release` preset in the Windows job.
- **Done when:** CI checks includes in `tests/` with warnings as errors.

### Sanitizer findings and QuickJS patch upkeep

- **What happens:**
  - UBSan reports `viewport()` calls on a widget that is being destroyed, in
    `src/ui/src/variable_completer.cpp:525` and `src/ui/src/variable_highlight.cpp:356`.
  - LeakSanitizer found a 66-byte leak, allocated in QuickJS's `js_parse_string`, in 2 of 3,000
    runs that refuse allocations at random while a script compiles.
  - `cmake/patch_quickjs.cmake` now carries about 20 edits to QuickJS-ng (the time and Cancel
    compile guard and the out-of-memory compile fixes). Each QuickJS upgrade must redo them.
  - No CI job builds with sanitizers, so these were found only by hand.
- **Where:** the files above, `cmake/patch_quickjs.cmake`, `.github/workflows/ci.yml`.
- **Fix:** stop the completer and highlighter from touching the viewport once destruction has
  begun; report the out-of-memory compile bugs upstream and drop each edit once QuickJS-ng has
  it; add a Linux ASan+UBSan job that runs `mr_scripting_tests` and the `Runner.*` tests.
- **Done when:** a sanitizer job runs in CI with no reports.

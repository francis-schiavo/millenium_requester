# Bug Sweep Wave 2 (UI, manual, tests, wave 1 leftovers) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix every wave 2 entry of `docs/backlog.md` to its "Done when", as amended below,
and remove each entry from the backlog. Wave 2 covers the UI, the manual and the tests, plus the
library leftovers that wave 1's reviews added to the backlog.

**Architecture:** The fixes stay in the module that owns each bug. Six groups touch mostly
separate files, so their helpers run in parallel worktrees, in two batches:
- Batch 1, four helpers:
  - G1, library leftovers: Tasks 1–3
  - G2, request editor, response view and send pipeline: Tasks 4–6
  - G3, skins: Tasks 7–8
  - G4, sessions and shutdown: Tasks 9–12
- Batch 2 starts from the merge of batch 1:
  - G5, manual: Tasks 13–15
  - G6, tests: Task 16

Task 17 (backlog, push) is the main agent's.

**Tech Stack:** C++20, Qt 6 Widgets, GoogleTest, libcurl, cpp-httplib, yaml-cpp, nlohmann/json.

**Spec:** docs/superpowers/specs/2026-12-26-backlog-bug-sweep-design.md (wave 2). Entries are
quoted from docs/backlog.md; each task names its entry titles. An entry's **Fix** and **Done
when** are binding unless this plan rules otherwise.

## Global Constraints

- All `AGENTS.md` rules hold.
  - Use `///` on every public symbol.
  - Use no `QTRY_*`, and never a fixed `qWait` before a negative assertion: use `waitFor`.
  - Give timing assertions wide margins: CI runners are slow, so 17 ticks can show up where 50
    are expected.
  - Network calls never block the UI. Scripts get no host access. The app never deletes or
    overwrites a file it did not write, and writes files atomically, only when their meaning
    changes.
- Commit with `git commit -s` and end the message with
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Every message or limit quoted in the docs or the manual matches the code: change both in the
  same commit.
- Helpers never push, never watch CI and never use `pgrep -f` wait loops. They build with
  `cmake --build --preset dev -j2` (four helpers share 8 cores) and run tests in the foreground
  with a timeout.
- Before reporting, a helper runs `clang-tidy -p build/dev --warnings-as-errors='*'` on **every**
  `src/*.cpp` it changed, and `clang-format -i` on every file it changed. Wave 1's CI failed on
  a file left out of the tidy run.
- Windows- and macOS-only code must compile everywhere. Guard it with `#ifdef` or `GTEST_SKIP`,
  and qualify socket calls with `::` (MSVC resolves an unqualified call to `mr::http::send`).
  `QFileSystemWatcher` paths always go through `detail::watchPath`.
- Do not edit `docs/backlog.md`: Task 17 does it. Do not touch the window-icon work.

## Rulings made while writing this plan

- **"Windows and macOS: checks still open":** wave 1's CI passed `RestartOnSamePortAfterUseWorks`
  (Windows) and `PortHeldOnWildcardIsInUse` (macOS), so those two points are done. Mutual TLS with
  Schannel needs a TLS test server with a client CA that the test suite does not have. That is
  new test infrastructure, not a bug fix. Task 17 narrows the entry to that point and keeps it.
- **"The file watcher holds directory handles on Windows":** the helper first writes the Windows
  test (rename a watched sub-folder from the test while the collection is open). It then fixes
  the lock with whichever approach the entry names: recursive `ReadDirectoryChangesW` on the
  root, or releasing the watcher while the app is inactive. CI is the only check, so the test
  must fail without the fix on Windows by construction, for example by asserting that
  `MoveFileExW` succeeds.
- **Quit with a failing save:** `closeEvent` saves every session first. On failure it shows
  `Could not save <collection name>: <error>` with the buttons **Quit Anyway** and **Cancel**
  (Cancel keeps the window open). At logout (`commitDataRequest`) the same dialog shows only when
  `QSessionManager::allowsInteraction()` is true. Otherwise each failure goes to `qWarning`.

## Review Focus

1. **Session save at logout while a send is running.** Pending edits land on disk, and logout
   is not held up for longer than the existing quit drain. Test in Task 10.
2. **A body with mixed line ends** (some CR LF, some lone LF). If the user does not touch the
   body, it is saved byte-identical. Test in Task 4.
3. **A skin stylesheet with `url()` in quotes, with `..`, or as a `file:` URL.** Each points
   outside the skin folder, and each is dropped with a warning. Test in Task 7.
4. **Manual search for a phrase across a list item and a heading.** It is not found, because
   the join stays inside one section. Test in Task 13.
5. **A sample copy that is cancelled because the app quits mid-copy.** No half-copied target is
   left, and the files are kept by the same rule as now. Test in Task 12.

---

## G1: library leftovers (one helper, Tasks 1–3 in order)

### Task 1: Storage leftovers

**Entries:**
- "Save cache: the stamp is taken after the rename"
- "Save cache keeps about three times the collection in memory"
- "Small storage cleanups"

**Files:** `src/storage/src/store_common.cpp`, `src/storage/src/store_internal.h`,
`src/storage/src/store.cpp`, `src/storage/src/format_common.cpp`,
`src/storage/include/mr/storage/store.h`, `docs/file-format.md`. Tests in `tests/storage/`.

- [ ] **Step 1: Failing tests**
  - `Store.StampIsTakenBeforeTheRename`: through the before-rename hook, a writer changes the
    target's bytes after our rename. The cache's recorded stamp must not match the other
    writer's file, so the next save reads it. Stat the temporary file before the rename; the
    rename keeps the time.
  - `Store.SaveCacheCostsLessThanTwiceTheBytes`: a collection with one 2 MB raw body is saved
    with a cache. Add a `///` test-only accessor to `SaveCache` that returns the bytes the cache
    holds. The test expects less than twice the collection's bytes on disk.
  - `Format.InvalidUtf8VectorsBecomeReplacementCharacters`: overlong `\xC0\xAF` and surrogate
    `\xED\xA0\x80` both become U+FFFD. Ruling: keep per-byte replacement, which matches
    `docs/file-format.md`, and state it in a code comment.
  - `Store.NewCollectionRenameReChecksTheTarget` (POSIX): through a hook, an empty directory
    appears at the target before the final rename. The write fails with
    `Choose an empty folder for the new collection`, and the empty directory is kept.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - The cache keeps a 32-byte SHA-256 digest of the contents (use the existing `core` digest)
    instead of the contents for files above 64 KB. It drops the canonical form when it equals
    the contents.
  - Add the thread comment to both hooks:
    `/// Test only: set while no save runs (read by every save, also on the token-save thread).`
  - Mark `renameAllOrUndo` `[[nodiscard]]` and check the result at both callers.
  - Evaluate `existsButUnreadable` once per script.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `storage: stamp before the rename; smaller save cache; cleanups`

### Task 2: HTTP and mock leftovers

**Entries:**
- "Port probe reads other bind errors as \"in use\""
- "Small HTTP cleanups"
- "Mock delay cap: the message hard-codes the number"

**Files:** `src/http/src/port_probe.cpp`, `src/http/src/client.cpp`, `src/http/src/body.cpp`,
`src/http/src/callback_listener.cpp`, `src/http/src/mock_routes.h`,
`src/http/include/mr/http/mock_server.h`, `src/http/src/mock_server.cpp`. Tests in
`tests/http/`.

- [ ] **Step 1: Failing tests**
  - `PortProbe.OtherBindErrorsAreFree`: `bindErrorProblem(EADDRNOTAVAIL)` and
    `bindErrorProblem(ENOBUFS)` return `PortProblem::Free`. `EADDRINUSE` returns `InUse`, and
    `EACCES` returns `NeedsPrivilege`. Use the Windows equivalents under `#ifdef _WIN32`.
  - Add a `static_assert(kMockMaxConcurrentDelays == 4, ...)` next to the message. A comment
    says that changing the constant needs the message, the manual (chapters 12 and 13) and the
    tests changed too. A failed compile is the test.
  - Strengthen `CallbackListener.SeventeenthConnectionClosesTheOldestIdle`: the closed
    connection is the first one opened (it reads EOF), and the 200 ms sleep is gone.
  - Make `CancelAfterTheOutcomeKeepsTheOutcome` prove the cancel lands during the drain. Use a
    `///` test seam that pauses the drain, or report that it is impossible.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement** each item of "Small HTTP cleanups" to its Fix line:
  - Reword the blob-fallback comment.
  - Move `readWholeFile` inside `#ifdef MR_HTTP_CERT_BLOBS`.
  - Build the message with `readFailure`.
  - Restore `death_test_style`.
  - Move the raw-socket helpers of `callback_listener_test.cpp` and `mock_raw_test.cpp` onto
    `socket_test_helpers.h`, with checked casts.
  - Use `detail::kCallbackPollSlice`.
  - The public `mock_server.h` comment says "at most 4".
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `http: probe leaves unknown bind errors to the real bind; cleanups`

### Task 3: OpenAPI leftovers

**Entries:**
- "Export copies the whole document to choose a marker"
- "Small OpenAPI cleanups"

**Files:** `src/openapi/src/yaml_json.cpp` and `.h`, `src/openapi/src/spec.cpp`,
`src/openapi/CMakeLists.txt`, `src/openapi/src/examples.cpp`,
`src/openapi/src/examples_internal.h`, a new `src/openapi/src/ascii.h` (holds `lowerAscii`),
`src/ui/src/import_wizard.cpp`, `docs/openapi.md`. Tests in `tests/openapi/` and
`tests/ui/openapi_ui_test.cpp` (append at the end).

- [ ] **Step 1: Failing tests**
  - Extend `Export.NonCharacterSurvivesYaml` with a title of 120 characters that has U+FFFE in
    the middle.
  - `Export.YamlMakesNoFullCopy`: give `toYaml` a `///` test-only counter of `dump()` calls. It
    must be 0.
  - `OpenApiUi.ImportRenamesClashingOAuth2ClientId` and `OpenApiUi.ImportRenamesClashingApiKey`:
    the renamed name is used in the imported auth.
  - Make `Export.FolderExportUsesGrandparentAuth` also assert
    `components.securitySchemes.bearerAuth`.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Choose the marker by walking the strings.
  - Switch `AliasAsMappingKey` to `.at()`.
  - Add one `fileKey()` helper for both `safeKey` paths.
  - Ruling: keep ASCII-only case folding and say "ASCII letter case" in `docs/openapi.md`. Keep
    the names as written for `where`.
  - List both internal headers in `add_library`, and keep the `typeOf` comment on the
    declaration only.
  - Move `lowerAscii` into `ascii.h`.
  - Drop the "512 MB … the limit itself" sentence.
  - The note text becomes `Renamed auth variables the collection already uses:`, in the code
    and in `docs/openapi.md`.
  - Trim a trailing `.` before `Could not write the collection: <error>.`, and add a test
    comment saying the cleanup is covered by the storage tests.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `openapi: no full copy for the YAML marker; cleanups`

## G2: request editor, response view, send pipeline (one helper, Tasks 4–6 in order)

### Task 4: Request editor and Copy as curl

**Entries:**
- "CR LF in a body becomes LF"
- "Switching the body kind clears undo"
- "Copy as curl leaves out the default 30 s timeout"
- "Copy as curl: small cleanups"
- "Copy as curl's HEAD note is not in the manual"

**Files:** `src/ui/src/body_tab.cpp` and `.h`, `src/ui/src/request_editor.cpp`,
`src/core/src/curl_export.cpp`, `docs/manual/02-requests-and-responses.md`. Tests in
`tests/ui/` (the existing body tab and Copy as curl test files), `tests/core/curl_export_test.cpp`
and `tests/core/environment_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `BodyTab.CrLfBodySurvivesAnEditElsewhere`: load a raw body `"a\r\nb\r\n"`, edit the URL,
    save. The saved body is byte-identical.
  - `BodyTab.MixedLineEndsSurviveWhenUntouched`: `"a\r\nb\nc\r"` is kept the same way.
  - `BodyTab.EditedCrLfBodyKeepsCrLf`: type into a CR LF body. Every line end becomes `\r\n`.
    Ruling: the line-end style is the one most of the loaded body's line ends use.
  - `BodyTab.SwitchingKindKeepsUndo`: type `x`, switch JSON → Raw, call `undo()`. The text
    loses `x`.
  - `ResponseView.CopyAsCurlHasDefaultTimeout`: the command contains `--max-time 30`.
  - `CurlExport.HeadWithJsonBodyHasNoContentType`.
  - `Environment.EntriesOfFirstDeclarationWins`: the direct `entriesOf` case. Expose it through
    an existing internal header, or test its public caller with a direct assertion.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Keep the loaded text and its line-end style. `body()` returns the original text while the
    document is unmodified, and otherwise the text with the style applied.
  - `showKind` changes only the highlighting language.
  - Set `timeoutMs = value_or(30000)` next to the redirects and TLS defaults.
  - For HEAD, bind a reference to a `static const core::Body` so the body is not copied.
  - Manual chapter 02 gets one sentence quoting `— HEAD sends no body; body left out`.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `ui: keep body line ends and undo; Copy as curl timeout and HEAD note`

### Task 5: Send pipeline and scripting leftovers

**Entries:**
- "The response is copied for tests"
- "Small scripting cleanups"

**Files:** `src/ui/src/send_pipeline.cpp`, `src/scripting/src/api_vars.cpp`,
`src/scripting/src/api_run.cpp`, `src/scripting/include/mr/scripting/api.h`. Tests in
`tests/ui/script_send_test.cpp` and `tests/scripting/api_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `ScriptSend.TestRunDoesNotCopyTheBody`: the body's `data()` pointer is the same before and
    after the test-script run. Expose it through a `///` test seam in the pipeline, or move the
    response through and compare its address.
  - `Api.RefusedTestsRunShowsOneErrorRow`. Ruling: a refused tests run gives one
    `TestResult{name: "Script error", passed: false, message: "Script input has no stored snapshot"}`
    row, the same shape as other script errors.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Move the response into the test input, and move it back into the result after the run.
  - Make the refusal constant a `std::string_view` with a `///` comment.
  - Add a comment to the unreachable `stored == nullptr` branch saying which callers it
    guards.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `send: move the response through tests; scripting cleanups`

### Task 6: Response view

**Entries:**
- "Large single-line bodies stall the UI briefly"
- "The 8 MB display cut can split a character; invalid UTF-8 is replaced silently"
- "Response view test gaps"

**Files:** `src/ui/src/response_format.h` and `.cpp`, `src/ui/src/response_view.cpp`,
`docs/manual/02-requests-and-responses.md` and `docs/manual/12-limits-and-troubleshooting.md` if
they quote the wrap size. Tests in `tests/ui/response_view_test.cpp` and
`tests/ui/appearance_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `ResponseView.TwoMbSingleLineJsonDoesNotStall`: show a 2 MB single-line JSON body in Raw,
    then in Pretty. Each UI-thread step (`showResponse` and the pretty landing) takes under
    500 ms, measured from before the call. That is a wide margin; the target is 100 ms in
    Release.
  - `ResponseView.LargeStringInPrettyIsWrapped`: set the limit to 8 MB and show a 4 MB JSON
    body holding one 3 MB string. The document's longest block is at most
    `kWrapLongLinesBytes` long.
  - `ResponseView.CutInsideACharacterMovesBack`: an 8 MB cut that lands inside a 3-byte
    character leaves no U+FFFD at the end.
  - `ResponseView.InvalidUtf8IsNoted`: a body with `\xFF` shows the note
    `Invalid UTF-8 shown as �`, and a clean body shows no note.
  - `ResponseFormat.WrapNeverSplitsCrLf`: a `\r` sits at the wrap column.
  - Fix `LargeJsonAboveTwoMbStillFormatsOffTheUiThread` so its clock starts before
    `showResponse`.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Set `kWrapLongLinesBytes` to 256 KB and apply it in Pretty as in Raw.
  - A forced highlight above the limit runs the highlighter off the UI thread. If
    KSyntaxHighlighting cannot do that, ask first with `QMessageBox::question`:
    `Highlighting <size> may pause the app for a few seconds. Highlight anyway?`. Say which in
    the report, and update the manual.
  - Move the cut back to a character boundary.
  - Show the note in the existing notes label.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `ui: wrap long lines earlier; clean 8 MB cut; invalid UTF-8 note`

## G3: skins (one helper, Tasks 7–8 in order)

### Task 7: Stylesheet checks and skin warnings

**Entries:**
- "A stylesheet with syntax errors is accepted silently"
- "Stylesheet `url()` reads local images; selector cost is unbounded"
- "Skin warnings: late non-UTF-8 folders and built-in warnings are dropped"

**Files:** `src/ui/src/skin.cpp` and `skin.h`, `docs/skins.md`. Tests in
`tests/ui/skin_test.cpp`.

**Rulings:**
- A user stylesheet may use `url()` only for a file inside its own skin folder, after
  `QDir::cleanPath` and resolving symlinks. Every other `url()`, whether quoted, `..`, `file:`,
  absolute, or pointing at a `:/` resource, removes the rule with the warning
  `<skin>: url(<value>) points outside the skin folder; the rule was dropped`.
- The rule cap is 2,000 rules. Above it the stylesheet is not applied:
  `<skin>: the stylesheet has more than 2,000 rules; it was not applied`.
- The syntax-error warning is `<skin>: the stylesheet has a syntax error; Qt dropped the broken rules`.
- Built-in skins are trusted, and they keep `:/` URLs.

- [ ] **Step 1: Failing tests**
  - `Skin.StylesheetSyntaxErrorWarns`
  - `Skin.UrlOutsideFolderIsDropped`, parameterised over
    `url(/etc/x.png)`, `url("../x.png")`, `url(file:///tmp/x.png)` and `url(:/skins/win2000/x.png)`
  - `Skin.UrlInsideFolderIsKept`
  - `Skin.TooManyRulesIsNotApplied`
  - `Skin.BuiltInManifestWarningsFailTheTest`: collect `builtInSkins` warnings and expect
    none.
  - `Skin.NonUtf8FolderAfterTheCapIsReported` (POSIX)
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Check a stylesheet by applying it to a hidden widget under `qInstallMessageHandler`, then
    restore the previous handler.
  - Parse `url(...)` tokens with a small scanner that handles quotes and escapes.
  - Count rules by top-level `{` blocks.
  - After the 64-skin cap, keep listing folders only to report bad names.
- [ ] **Step 4: Docs:** `docs/skins.md` lists the three new warnings and the limits; drop the
  sentence that says `url()` may read any image. Then run the full `ctest --preset dev`: it is
  green. Tidy and format are clean.
- [ ] **Step 5: Commit** `skins: check stylesheets: syntax, url() outside the folder, rule cap`

### Task 8: Method colours

**Entries:**
- "Stylesheet colours do not reach the text around a coloured method"
- "Method colours: small tab-title gaps"

**Files:** `src/ui/src/method_delegate.cpp`, `src/ui/src/request_tab_bar.cpp` and `.h`,
`src/ui/src/request_tabs.cpp` (`refreshTitle`), `docs/skins.md`. Tests in
`tests/ui/method_colours_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `MethodColours.StylesheetTextColourReachesTheName`: a skin with
    `QTabBar::tab { color: #eeeeee }` and `QTreeView::item { color: #eeeeee }`. Grab the widget
    and sample pixels: the name pixels are `#eeeeee`, and the method pixels are the method
    colour.
  - `MethodColours.AmpersandTitleIsAsWideAsItsText`
  - `MethodColours.ColoursStayDuringADrag`: start a tab drag with `QTest` mouse events, grab
    mid-drag, and the method pixels are coloured.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Let the style draw the whole text with a clip that leaves out the method word's rectangle,
    then draw only the method word in its colour.
  - Escape `&` as `&&` in `refreshTitle`, and check the callers of `tabText()`.
  - For the drag, draw the coloured titles in the moving-tab image, or track the slide offsets.
  - Remove the workaround sentence from `docs/skins.md`.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `ui: method colours keep stylesheet text colours; tab title gaps`

## G4: sessions, shutdown, OAuth broker, samples (one helper, Tasks 9–12 in order)

### Task 9: Session watcher

**Entries:**
- "Racy stamps are missed when the file server's clock runs behind"
- "Session: watcher paths are normalised on every lookup"
- "The file watcher holds directory handles on Windows" (see Rulings)

**Files:** `src/ui/src/collection_session_watch.cpp`, `src/ui/src/collection_session.h`,
`src/storage/src/store_common.cpp` (`pathKey`, `lookupIn` only, after Task 1's edits; G1 and G4
both touch this file, so the main agent resolves the merge). If the Windows approach needs it,
create `src/ui/src/win_tree_watcher.cpp` and `.h`. Tests in
`tests/ui/collection_session_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `CollectionSession.FutureAndPastStampsAreStillChecked`: set stamps 10 s in the future and
    10 s in the past. A same-tick change is still found. Ruling: a stamp newer than the
    client's clock is racy too, and "recent" is measured against the time of the last file the
    session wrote.
  - `CollectionSession.SaveNormalisesOnlyReportedPaths`: a `///` test-only counter of `pathKey`
    calls on the save path is at most the number of reported paths.
  - `CollectionSession.WatchedSubfolderCanBeRenamed` (`#ifdef _WIN32`): while the collection is
    open, `MoveFileExW` on a watched sub-folder succeeds, and the session then reloads and shows
    the new name.
- [ ] **Step 2: Run them; they fail.** The Windows test fails on CI.
- [ ] **Step 3: Implement** per the entries and the ruling.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `session: future stamps are racy; normalise only watcher paths; Windows watcher`

### Task 10: Shutdown and keys

**Entries:**
- "Logout does not save state"
- "A save failing at quit shows no error" (see Rulings)
- "Pipeline drain test cannot fail"
- "Collection keys of unreachable UNC paths"

**Files:** `src/ui/src/main_window.cpp` and `.h`, `src/app/main.cpp` (connect only; do not touch
the icon lines), `src/ui/src/collection_session.cpp`, `src/ui/src/collection_wiring.cpp`
(`key`). Tests in `tests/ui/main_window_test.cpp`, `tests/ui/script_send_test.cpp` and
`tests/ui/app_state_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `MainWindow.CommitDataSavesPendingEdits`: emit `commitDataRequest` through a `///` test
    entry point that calls the same slot. The pending edit is on disk, and cookie jars,
    history and `AppState` are flushed.
  - `MainWindow.CommitDataDuringASendStillSaves`
  - `MainWindow.FailedSaveAtCloseAsks`: a symlinked `collection.yaml` with a pending change.
    Close shows the dialog with the exact text. **Cancel** keeps the window, and **Quit Anyway**
    closes it.
  - `ScriptSend.ClosingDrainsThePipelinePool`: count pool tasks still running after
    `~MainWindow`. It must be 0, and removing the drain makes the test fail. Show that in the
    report.
  - `AppState.UncKeyStopsAtTheShare` (`#ifdef _WIN32`): `//server/share/x` with a dead server
    gives `//server/share/x` and stats at most the share root. Add a `///` stat counter seam.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement** per the entries and the ruling.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `ui: save at logout; report a failed save at quit; drain test; UNC keys`

### Task 11: OAuth 2.0 broker and cleanups

**Entries:**
- "Token broker: lost save at quit, exception safety, runner note"
- "Small OAuth 2.0 cleanups"

**Files:** `src/ui/src/token_broker.cpp` and `.h`, `src/ui/src/runner_window.cpp`,
`src/ui/src/collection_wiring.cpp` (the comment at about line 416), `tests/ui/oauth2_ui_test.cpp`,
`tests/CMakeLists.txt` (Spec timing tests `RUN_SERIAL`, see below),
`docs/manual/07-run-folder.md`.

- [ ] **Step 1: Failing tests**
  - `TokenBroker.SaveLandsWhenReleasedAfterTheLoop`
  - `TokenBroker.BadAllocDoesNotDeadlock` (`///` allocation-failure seam)
  - `Runner.ShowsTokenNote`: a Run Folder over an OAuth 2.0 request whose token was fetched
    shows `Fetched a new access token` in the row's tooltip. The ruling is a tooltip, not a
    column.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Implement the broker fixes per the entry.
  - Replace the two fixed `qWait`s with `waitFor` on a signal, or with a short `waitFor` that
    must time out.
  - Give `Spec.HugeFileOfTinyScalarsIsRefusedQuicklyAndCheaply` and
    `Spec.LargeMappingsLoadInLinearTime` the `RUN_SERIAL` property. With
    `gtest_discover_tests`, use `PROPERTIES` on a second discovery or a `set_tests_properties`
    after discovery; if neither works, double their margin. Say which in the report.
  - Put the comment on its own line.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `oauth2: broker saves at teardown; runner token note; test cleanups`

### Task 12: Sample copy off the UI thread

**Entry:** "The sample copy runs on the UI thread"

**Files:** `src/ui/src/sample_copy.cpp` and `.h`, `src/ui/src/main_window.cpp`
(`askOpenSampleCollection`). Tests in `tests/ui/samples_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `Samples.WindowRepaintsDuringASlowCopy`: a `///` test hook slows each file down by 50 ms.
    The main window gets paint events (or a 10 ms `QTimer` ticks at least 5 times) during the
    copy, and the collection opens when it finishes.
  - `Samples.QuitDuringCopyLeavesNoHalfTarget`: quit mid-copy. The target folder does not
    exist (the copy goes to a temporary folder first, as now), and no exception escapes.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement.** Run the copy on a worker thread, `QThreadPool` or `std::thread`
  owned by the window. Deliver the result with a queued signal. Disable the menu item while a
  copy runs, and let `~MainWindow` wait for it.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `samples: copy off the UI thread`

## G5: manual (batch 2, one helper, Tasks 13–15 in order)

### Task 13: Manual window

**Entries:**
- "Manual opened before a modal dialog stays blocked"
- "Refused images show `[image]` before Qt 6.8"
- "Manual search matches within one paragraph only"

**Files:** `src/ui/src/manual_window.cpp` and `.h`, `src/ui/src/manual_library.cpp` and `.h`.
Tests in `tests/ui/manual_ui_test.cpp` and `tests/ui/manual_library_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `ManualUi.OpenBeforeModalDialogStaysUsable`: open the manual, then open Properties
    modally. The manual scrolls and its search works without an F1 press.
  - `ManualUi.RefusedImageShowsAltTextWithoutQt68`: force the fallback path, behind a `///`
    seam or a `#if QT_VERSION < 6.8` branch that the test can select. The alt text from the
    Markdown is shown.
  - `ManualLibrary.PhraseAcrossTwoListItemsIsFound`
  - `ManualLibrary.PhraseAcrossSectionsIsNotFound`
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Follow the modal widget's show event (an application event filter on `QEvent::Show` of a
    modal widget) and reparent the manual then, once per modal, so it does not flicker.
  - Read the alt text from `ManualPage::images`.
  - Match across adjacent blocks of one section, joined by a space.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `manual: usable under a modal dialog; alt text before Qt 6.8; search across blocks`

### Task 14: Shortcuts and F1 topics

**Entries:**
- "macOS: request-tab cycling shortcut is taken by the system app switcher"
- "F1 topics only for script editors and Auth"

**Files:** `src/ui/src/request_tabs.cpp`, `docs/manual/11-keyboard-shortcuts.md`, and a
`setHelpTopic` call in each of these: the environment editor, the import wizard, the export
dialog, the runner window, the cookies dialog, the history dock and the preferences dialog
(find the files with `grep -ln "class .*Dialog\|class .*Window\|class .*Dock" src/ui/src`).
Tests in `tests/ui/manual_shortcuts_test.cpp` and `tests/ui/manual_ui_test.cpp`.

- [ ] **Step 1: Failing tests**
  - `ManualUi.F1OpensChapterFrom` parameterised over pairs of a widget and a chapter:
    - environment editor → `04-variables-and-environments.md`
    - import wizard and export dialog → `08-openapi.md`
    - runner → `07-run-folder.md`
    - cookies and history → `09-history-and-cookies.md`
    - preferences → `10-skins-and-preferences.md`
  - `ManualShortcuts.TableMatchesApp` keeps passing with the macOS keys, `Qt::META | Qt::Key_Tab`
    and `Qt::META | Qt::SHIFT | Qt::Key_Tab` under `#ifdef Q_OS_MACOS`.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement.** Update the macOS note in chapter 11.
- [ ] **Step 4: Full `ctest --preset dev` is green; tidy and format are clean.**
- [ ] **Step 5: Commit** `manual: F1 topics everywhere; macOS tab cycling keys`

### Task 15: Manual screenshots

**Entry:** "Manual screenshots"

**Files:** `docs/manual/images/*.png`, chapters 01, 02, 03 and 06, and a new test-only
generator `tests/ui/manual_screenshots_test.cpp` (add it to the UI test sources).

- [ ] **Step 1:** Write `ManualScreenshots.DISABLED_Generate`. It runs only when
  `MR_WRITE_SCREENSHOTS=1`. It opens the sample collection in the `win2000` skin at
  1024×700, grabs the main window, a request with a response, the collection tree and the
  scripting tab with `QWidget::grab()`, and writes PNGs under 300 KB each into
  `docs/manual/images/`.
- [ ] **Step 2:** Run it once with
  `MR_WRITE_SCREENSHOTS=1 ./build/dev/tests/mr_ui_tests --gtest_also_run_disabled_tests --gtest_filter=ManualScreenshots.*`.
  Use the xcb platform if `DISPLAY` is set, else offscreen. Look at each PNG with the Read tool;
  if text is unreadable, fix fonts or size.
- [ ] **Step 3:** Link one image from each of chapters 01, 02, 03 and 06, with alt text.
  `Bundle.LinksAndImagesResolve` passes.
- [ ] **Step 4: Full `ctest --preset dev` is green, then commit** `manual: screenshots`

## G6: tests (batch 2, one helper)

### Task 16: Test gaps and test support

**Entries:**
- "Test gaps from earlier plans"
- "Test server: atomics declared after the server"
- "Test server: 200 ms read timeout"
- "Send-shortcut test helper takes the last match"

**Files:** `tests/support/test_server.h` and the test files each point names.

- [ ] **Step 1:** Add one test per point of "Test gaps from earlier plans", named after it. For
  the case-insensitive point, use a vfat loop mount or ciopfs when available, else
  `GTEST_SKIP` with a reason; a skip is accepted on Linux.
- [ ] **Step 2:** Move every handler-written atomic before its `TestServer`, in every test file.
  Grep for `TestServer` followed by `std::atomic` in later lines.
- [ ] **Step 3:** Raise the read timeout to 5 s. The TLS-mismatch test sets its own 200 ms
  timeout through a new `///` method, `TestServer::setReadTimeout(std::chrono::milliseconds)`.
- [ ] **Step 4:** Add one helper, `sendAction(QWidget&)`, in `tests/support/qt_wait.h` (or a new
  `tests/support/ui_helpers.h`). It returns the single `Ctrl+Return` action and fails the test
  (`ADD_FAILURE`) when there are more. Both test files use it.
- [ ] **Step 5: Full `ctest --preset dev` is green; tidy and format are clean. Commit**
  `tests: close test gaps; test server timeouts and ordering`

## Wrap-up (main agent)

### Task 17: Merge, docs check, backlog, push

- [ ] **Step 1:** Merge batch 1 (G1–G4) into `bugfix-wave-2`. Resolve the conflicts, which
  are likely in `store_common.cpp`, `main_window.cpp` and the appended tests. Run
  `cmake --preset ci && cmake --build --preset ci && ctest --preset ci`, then clang-tidy on
  every changed `src/*.cpp`, then clang-format over `src` and `tests`. Then start batch 2 from
  the merged head.
- [ ] **Step 2:** Merge batch 2 and run the same checks.
- [ ] **Step 3: Update the backlog.** Delete every wave 2 entry named in Tasks 1–16. Narrow
  "Windows and macOS: checks still open" to the Schannel mTLS point (see Rulings). Add the
  Minors the reviews defer as issue-ready entries.
- [ ] **Step 4:** Do the final whole-branch review and its fix wave. Then push, open the PR
  `Bug sweep wave 2: UI, manual and tests`, and watch CI. The PR body ends with
  `🤖 Generated with [Claude Code](https://claude.com/claude-code)`.

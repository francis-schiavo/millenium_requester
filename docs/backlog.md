# Backlog

Known bugs, gaps and costs left after v0.1.0. Each entry is ready to become a GitHub issue: copy
the title, the text and the labels. Entries marked `good first issue` are small and need no deep
knowledge of the code. Remove an entry in the PR that fixes it.

Sources: the deferred lists of PRs #2 to #6 and the review notes of Plan 7. Each entry was checked
against the code of v0.1.0, some by running code; items already fixed are not listed. Three
Windows-only entries could not be checked here and need a Windows run: "The file watcher holds
directory handles on Windows", "Non-ASCII client certificate and key paths on Windows" and
"Collection keys of unreachable UNC paths". File and line references are to that version.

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

## Core (`mr_core`)

### Duplicated variable names: secret flag lost; quadratic check

- **What happens:** when a scope declares a name twice, `entriesOf` takes the first declaration
  *that has a value*. If the first is a secret without a local value and the second is not secret,
  the second's stored value is used and the entry is not marked secret. The duplicate check scans
  all entries for each variable (O(n²)).
- **Where:** `src/core/src/environment.cpp:63-82` (`entriesOf`).
- **Fix:** let the first declaration win even without a value; track seen names in the existing
  `std::set`.
- **Done when:** a test with `[secret a, a: "x"]` gives no value for `a`, and the check uses the
  set.

### `displayOrder` is quadratic

- **What happens:** for each slug in `order` it scans all folders and requests and the result list,
  so a folder with n items costs O(n²).
- **Where:** `src/core/src/collection.cpp:93-123` (`displayOrder`).
- **Fix:** build a set of existing slugs and a set of listed slugs once.
- **Done when:** a test with 10,000 items in one folder runs in well under 100 ms.
  `good first issue`

## Storage (`mr_storage`)

### Collection saves run on the UI thread and re-read the collection

- **What happens:** every save first re-reads the collection from disk, on the UI thread: about
  0.1 s per save at 1,000 requests (stated as a known limit in `AGENTS.md`).
- **Where:** `src/storage/src/store.cpp` (`saveCollection`), `src/ui/src/collection_session.cpp`.
- **Fix:** keep a stat snapshot (size, mtime) per file and skip re-reading files that have not
  changed, or skip the re-read while the file watcher has reported nothing.
- **Done when:** a save of an unchanged 1,000-request collection takes under 20 ms.

### A request rename that fails half way is not rolled back

- **What happens:** renaming a request renames `<slug>.request.yaml`, then `.pre.js`, then
  `.test.js`. If a later rename fails, the earlier ones stay done, so the request and its scripts
  end up under different names.
- **Where:** `src/storage/src/store.cpp:592-603` (`renameItemOnDisk`).
- **Fix:** on failure, rename the files already moved back to the old slug, then report the error.
- **Done when:** a test that makes the second rename fail (POSIX: read-only target) leaves all files
  under the old name.

### Windows renames retry on every error

- **What happens:** on Windows a failed rename is retried 5 times with a growing pause (about 0.3 s
  in all), whatever the error. The retry is meant for sharing violations from virus scanners and
  indexers; a permanent error (access denied by permissions, name too long) also waits.
- **Where:** `src/storage/src/store_common.cpp:164-178` (`renamePath`),
  `src/storage/src/store.cpp:339-348` (atomic write).
- **Fix:** retry only for `ERROR_SHARING_VIOLATION` and `ERROR_ACCESS_DENIED` caused by a pending
  delete (check `ec.value()`).
- **Done when:** a permanent rename error returns at once (Windows CI test).

### Values with invalid UTF-8 or U+0085 are written raw

- **What happens:** the YAML writer escapes ASCII control characters and the BOM, but copies other
  bytes as they are. A value with invalid UTF-8 makes the file invalid YAML for other tools, and
  U+0085 (NEL) in a plain scalar is a line break for YAML 1.1 parsers. yaml-cpp reads both back
  unchanged, so the app itself is not affected.
- **Where:** `src/storage/src/format_common.cpp` (`doubleQuoted`, `isPlainSafe`).
- **Fix:** quote and escape U+0085 (`\N`), U+2028 and U+2029. YAML cannot hold invalid UTF-8 (a
  `\xNN` escape is a code point, not a byte), so replace it with U+FFFD on save and warn.
- **Done when:** `KeywordLikeValuesRoundTrip` also covers NUL, NEL, U+2028 and invalid UTF-8, and
  the written files pass a strict YAML parser.

### `y` and `n` are quoted

- **What happens:** the writer quotes `y`, `n`, `on`, `off`, `yes` and `no` because YAML 1.1 reads
  them as booleans. yaml-cpp (YAML 1.2) does not need it; the quotes make hand-written files and
  written files look different.
- **Where:** `src/storage/src/format_common.cpp` (`isPlainSafe`, the word list).
- **Fix:** decide: keep the quotes for YAML 1.1 tools (and say so in `docs/file-format.md`), or
  drop `y` and `n` from the list.
- **Done when:** the choice is in the code comment and in `docs/file-format.md`. `good first issue`

### Folder-script and request-script messages are worded differently

- **What happens:** an unreadable request script gives `Skipped <request.yaml>: could not read
  <script>`. An unreadable folder script gives `Skipped <script>: could not read it; the folder
  loads without it and the file is kept`.
- **Where:** `src/storage/src/store.cpp:80-86` (request scripts),
  `src/storage/src/store_scripts.cpp:106-113` (folder scripts).
- **Done when:** both use one sentence pattern, with a test for each. `good first issue`

### Symlinked `collection.yaml` cannot save changes

- **What happens:** by design the app never writes through a symlink. An unchanged symlinked file is
  left alone, but a real change is refused with `Refusing to write through a symbolic link: …`, so
  such collections cannot save edits to `collection.yaml`. `docs/file-format.md` does not mention
  it.
- **Where:** `src/storage/src/store_common.cpp:152` (`writeIfChanged`), `docs/file-format.md`.
- **Fix:** none planned in the code; document the error and how to replace the link with a file.
  The case at quit is covered by "A save failing at quit shows no error".
- **Done when:** `docs/file-format.md` explains the error. `good first issue`

## HTTP (`mr_http`)

### A Cancel exactly at the 200 MB cap reads as a truncated success

- **What happens:** when the body reaches `kMaxResponseBytes`, the write callback stops the
  transfer and the client turns the error into success with `truncated = true`, without checking
  the cancel token. A Cancel pressed at that moment shows a truncated response instead of
  "Request cancelled".
- **Where:** `src/http/src/client.cpp:503-505`.
- **Fix:** check `cancel.isCancelled()` before treating the cap as success.
- **Done when:** a test that cancels while the cap is hit gets `ErrorKind::Cancelled`.
  `good first issue`

### Two string allocations per header for the line-break check

- **What happens:** `hasControl` builds `std::string("\r\n\0", 3)` on every call, twice per header.
- **Where:** `src/http/src/client.cpp:465-467`.
- **Fix:** use a `static constexpr std::string_view`.
- **Done when:** the check allocates nothing. `good first issue`

### Non-ASCII client certificate and key paths on Windows

- **What happens:** the client passes the certificate and key paths to libcurl as UTF-8
  (`CURLOPT_SSLCERT`, `CURLOPT_SSLKEY`). Whether libcurl opens a UTF-8 path with non-ASCII
  characters on Windows depends on how the vcpkg libcurl was built (Unicode file name support); this
  cannot be checked from the code or on Linux.
- **Where:** `src/http/src/client.cpp:435-445`.
- **Fix:** add a Windows-only test with a certificate under a non-ASCII folder name; if it fails,
  read the files and pass them as blobs (`CURLOPT_SSLCERT_BLOB`, `CURLOPT_SSLKEY_BLOB`).
- **Done when:** that test passes on Windows CI.

## Scripting (`mr_scripting`, send pipeline)

### The response is copied for tests

- **What happens:** the send pipeline copies the whole response into the test script's input, so
  memory use near the 200 MB body cap can reach about twice the body size.
- **Where:** `src/ui/src/send_pipeline.cpp:114` (`tests.response = *sent.response`).
- **Fix:** move the response into the test input and back into the result after the run, or share
  it through a `std::shared_ptr<const core::Response>`.
- **Done when:** a test checks that the body buffer is the same before and after the test run (no
  copy).

### `stored` snapshot is a caller contract only

- **What happens:** `unset` falls back to the stored values in the script input. The header says
  the caller must fill them; nothing checks it.
- **Where:** `src/scripting/include/mr/scripting/api.h:18`, `docs/scripting-api.md`.
- **Fix:** build the snapshot inside `mr_scripting` from the scope values, or assert in debug builds
  that it matches.
- **Done when:** a test fails when a caller leaves the snapshot empty for a declared variable.

## OpenAPI (`mr_openapi`)

### Loader edge cases

- **What happens:**
  - On Windows, `$ref` paths that differ only in case load the same file twice: the file key is the
    path as written (`spec.cpp:139`, `safeKey`). The value budget still applies.
  - An unquoted `openapi: 3.10` is a YAML number, read as 3.1 and accepted as 3.1
    (`spec.cpp:257-274`).
  - The "512 MB" in `The document expands to more than 512 MB` is typed, not taken from the limit
    (`yaml_json.cpp:350`).
  - An alias used as a mapping key becomes `<complex key N>` (`yaml_json.cpp:313`).
  - No test counts the `safeKey` calls (each `$ref` should cost one).
- **Where:** `src/openapi/src/spec.cpp`, `src/openapi/src/yaml_json.cpp`,
  `tests/openapi/spec_test.cpp`.
- **Done when:** each point has a test and either a fix or a sentence in `docs/openapi.md`.

### Example warnings and types

- **What happens:** example warnings are de-duplicated with a linear search per warning (O(k²)); the
  `Example cut short: not enough memory` warning has an empty `where`; `typeOf` returns `"null"` for
  `type: ["null"]` and `""` for `type: []`, which no caller documents; the `bad_alloc` path has no
  test. Required parameters get type-generated examples (an accepted deviation; document it).
- **Where:** `src/openapi/src/examples.cpp:141-160` (`typeOf`), `:307-330` (`dedupe`, `guarded`).
- **Done when:** de-duplication uses a set, the warning names the schema, `typeOf` is documented and
  the memory path is tested (with an injected allocation failure).

### Export: a request skipped for a long path has already added its server

- **What happens:** the exporter adds a request's server before it checks the path length, so a
  request skipped because its path is longer than 1,000 characters still adds its server.
- **Where:** `src/openapi/src/export.cpp:566-619`.
- **Fix:** check the path first, then add the server.
- **Done when:** a test exports only such a request and gets no `servers`. `good first issue`

### Export: YAML turns U+FFFE into U+FFFD

- **What happens:** strings that are not plain-safe are written with yaml-cpp's double-quoted style,
  which writes U+FFFE as U+FFFD. The JSON export keeps it. The YAML emitter also lives in
  `export.cpp`, away from the parser in `yaml_json.cpp`.
- **Where:** `src/openapi/src/export.cpp:844-885` (`emitString`, `emitYaml`).
- **Fix:** escape non-characters as `\uFFFE` ourselves, and move the emitter to `yaml_json.cpp`.
- **Done when:** a value with U+FFFE survives a YAML export and re-import.

### New-collection import: partial files and no cancel

- **What happens:** when writing a new collection fails half way, the files already written stay;
  the wizard says so (`The folder may now hold partial files …`). The write cannot be cancelled.
  The sentence has no test.
- **Where:** `src/storage/src/store.cpp:445-471` (`writeNewCollection`),
  `src/ui/src/import_wizard.cpp:480-492`.
- **Fix:** write into a temporary folder next to the target and rename it at the end.
- **Done when:** a failed write leaves no new files, and a test covers the message.

### Import into an open collection keeps a clashing `username`

- **What happens:** on import into an open collection, only *secret* variables that clash are
  renamed (`token2`, ...). The Basic auth `username` is not secret, so a clashing `username` is kept
  and the imported auth uses the existing value; the note lists it as kept.
- **Where:** `src/ui/src/import_wizard.cpp:108-128`, `src/openapi/src/import_auth.cpp:40-42`.
- **Fix:** rename every auth variable that clashes, not only secrets, or say in `docs/openapi.md`
  that `username` is shared.
- **Done when:** a test imports Basic auth into a collection that has `username` and gets the chosen
  behaviour.

### `sensitiveName` blanks harmless names

- **What happens:** export and import redact by strong substrings (`token`, `secret`, `session`,
  ...) or exact words, so names like `tokenizer` are blanked; non-ASCII letters count as separators.
  This is the chosen side: never under-redact.
- **Where:** `src/openapi/src/export.cpp:75-101` (`sensitiveName`), `docs/openapi.md`.
- **Fix:** an allow-list of common harmless words, with tests that no credential name slips through.
- **Done when:** `tokenizer` is exported and every name in the current redaction tests is still
  blanked.

### OpenAPI test gaps

- **What happens:** `FolderExportUsesTheFoldersEffectiveAuth` covers one folder level only (auth on
  a grandparent is untested); `ExportFileDialogAddsTheSuffix` checks the dialog's properties but
  never saves a file.
- **Where:** `tests/openapi/export_test.cpp:545`, `tests/ui/openapi_ui_test.cpp:644`.
- **Done when:** a two-level folder test and a test that saves through the dialog exist.
  `good first issue`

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

### HEAD with a body is exported as `--request HEAD`

- **What happens:** a HEAD request with a body becomes `--request HEAD` plus `--data`. curl then
  waits for a response body that never comes, until the timeout.
- **Where:** `src/core/src/curl_export.cpp:165-171`.
- **Fix:** export `--head` and leave the body out with a note, or refuse a body on HEAD in the
  editor.
- **Done when:** the exported command for HEAD with a body returns at once.

### `proxyUrl` is saved in every proxy mode

- **What happens:** a typed proxy URL is saved even when the mode is System or None. It is not used
  (only Manual reads it, `send_prepare.cpp:130-134`), but it stays in the file.
- **Where:** `src/ui/src/options_tab.cpp:237-243`, `src/storage/src/format_fields.cpp:171-173`.
- **Fix:** decide: keep it (so switching back to Manual restores it) and document it, or drop it
  when the mode is not Manual.
- **Done when:** the choice is tested and in `docs/file-format.md`. `good first issue`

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

## UI: collections, sessions and shutdown (`mr_ui`)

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

### A privileged port is reported as "in use"

- **What happens:** a Callback URL without a port (port 80) or with a port below 1024 fails on
  Linux with `Port 80 is in use; change the Callback URL`: the bind fails with `EACCES`, not
  `EADDRINUSE`, but every bind failure gets the same message.
- **Where:** `src/http/src/callback_listener.cpp` (`listenOnLoopback`, `portInUseMessage`).
- **Fix:** keep `errno` from `bind` and report `Port <port> needs administrator rights; change the
  Callback URL` for `EACCES`; update `docs/oauth2.md`.
- **Done when:** a test that binds a port below 1024 as a normal user gets the new message.
  `good first issue`

### A login thread left behind at exit can race libcurl's teardown

- **What happens:** a login worker stuck in a DNS lookup is detached at quit after a bounded wait.
  It can still be inside libcurl when `exit()` runs OpenSSL's atexit cleanup. The handle is
  cancelled before it connects, so the window is tiny.
- **Where:** `src/ui/src/oauth2_login.cpp:118-129` (`Workers::launch`), `src/http/src/client.cpp`.
- **Fix:** set `CURLOPT_QUICK_EXIT` (libcurl 7.87 and later) so libcurl does not wait for its
  resolver thread, or use the threaded resolver's cancel.
- **Done when:** a test with a hanging resolver quits without a crash under ASan.

### The listener: busy waits and a foreign wildcard bind

- **What happens:**
  - A `poll` error that counts as "would block" (`EAGAIN`, `EINTR`; on Windows `WSAEWOULDBLOCK`,
    `WSAEINTR`, `WSAEINPROGRESS`) continues at once, without a sleep or a count; a persistent one
    would spin until the 5-minute timeout.
  - On POSIX, another program bound to the wildcard address (`0.0.0.0`) on the callback port does
    not make our `127.0.0.1` bind fail, so the port is not reported as busy; our listener gets the
    loopback traffic.
  - A local program that holds the 16 allowed connections open delays the reply until they time
    out (5 s each).
- **Where:** `src/http/src/callback_listener.cpp` (`listenForCallback`, `kMaxConnections`).
- **Fix:** sleep one poll slice after any failed `poll`; decide whether a wildcard listener on the
  port should count as busy; close the oldest idle connection instead of refusing a new one.
- **Done when:** tests cover a failing `poll`, the connection limit and a Cancel that arrives after
  the outcome is known.

### Token file: a write can race another writer

- **What happens:** a token save re-reads `tokens.local.yaml`, then writes it. Between the two
  reads inside `writeIfChanged` another writer can add an entry (which this write drops), or a hand
  edit can make the file unparsable, which this write then overwrites. `saveLocalFile` has the same
  pattern.
- **Where:** `src/storage/src/tokens.cpp` (`updateTokens`), `src/storage/src/store_common.cpp`
  (`writeIfChanged`), `src/storage/src/store_env.cpp` (`saveLocalFile`).
- **Fix:** make `writeIfChanged` refuse when the file it re-reads cannot be parsed, for every local
  file at once.
- **Done when:** a test that makes the file unparsable between the two reads keeps the user's file.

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

### History lines carry an empty OAuth 2.0 object

- **What happens:** every history line stores an `oauth2` object (about 200 bytes) whatever the
  auth kind, so 500 entries carry about 100 KB of empty fields.
- **Where:** `src/storage/src/history.cpp:113`.
- **Fix:** write `oauth2` only when the kind is `oauth2`, and make sure reading accepts a line
  without it.
- **Done when:** a Bearer request's history line has no `oauth2` key. `good first issue`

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

### The mock binds a port another app holds on `0.0.0.0` (macOS, Windows)

- **What happens:** on macOS (BSD `SO_REUSEADDR`) and Windows, binding `127.0.0.1:<port>` succeeds
  while another program listens on `0.0.0.0:<port>`. No `Port <port> is in use; change it in
  Preferences` appears, and the mock takes that program's loopback traffic on the port. The OAuth
  callback listener has the same gap.
- **Where:** `src/http/src/mock_server.cpp` (`setSocketOptions`, `start`),
  `src/http/src/callback_listener.cpp`.
- **Fix:** before binding, try a probe bind of `0.0.0.0:<port>` without `SO_REUSEADDR` and report
  the port as in use when it fails.
- **Done when:** on macOS and Windows, starting the mock on a port another socket holds on
  `0.0.0.0` gives the "in use" message.

### Eight concurrent `/delay/10` requests stall the mock

- **What happens:** requests are served by httplib's worker pool: 8 threads, or one fewer than the
  CPU cores on a machine with more than 9. That many `/delay/10` requests at once hold every
  worker, so other requests wait for up to 10 s.
- **Where:** `src/http/src/mock_server.cpp`, `src/http/src/mock_routes.cpp` (`/delay`).
- **Fix:** answer delayed requests from a timer instead of a sleeping worker, or cap how many
  delays may wait at once and answer the rest with `503`.
- **Done when:** a test with 8 `/delay/10` requests in flight gets an answer from `/json` within
  1 s.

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

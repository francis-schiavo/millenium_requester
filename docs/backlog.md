# Backlog

Known bugs, gaps and costs left after v0.1.0. Each entry is ready to become a GitHub issue: copy
the title, the text and the labels. Entries marked `good first issue` are small and need no deep
knowledge of the code. Remove an entry in the PR that fixes it.

Sources: the deferred lists of PRs #3, #5 and #6 and the review notes of Plan 7. Items fixed in
Plan 7 are not listed.

## Packaging and releases

### Windows exe has no icon

- **What happens:** `millenium_requester.exe`, its Start-menu shortcut and the taskbar show the
  default Windows program icon. Linux has `packaging/icons/millenium-requester.svg` for the desktop
  file, but the app never calls `setWindowIcon`, so title bars show a generic icon everywhere.
- **Where:** `src/app/CMakeLists.txt`, `packaging/icons/`, `packaging/windows/installer.iss`.
- **Fix:** add a `.ico` made from the SVG and a `.rc` file with an `IDI_ICON1 ICON` line to the
  Windows sources of the executable; set `SetupIconFile` in the installer; call
  `QApplication::setWindowIcon` with the SVG from Qt resources.
- **Done when:** Explorer, the installer and the Start menu show the app icon. `good first issue`

### Linux packages ship libcurl 7.81

- **What happens:** the AppImage and tar.gz are built on Ubuntu 22.04 and bundle its libcurl 7.81.
  Redirects follow 7.81's rules, and 7.81 lacks the fixes and options of later versions (the client
  falls back from `CURLOPT_PROTOCOLS_STR` to the older bit masks).
- **Where:** `.github/workflows/release.yml` (`linux` job), `src/http/src/client.cpp`.
- **Fix:** build a current libcurl (with OpenSSL and nghttp2) in the release job and bundle it, or
  move the build to a newer base once glibc 2.35 is no longer the target.
- **Done when:** the `libcurl.so` inside the AppImage is 8.x and the smoke test passes.

### Linux packages bundle only the xcb and offscreen platform plugins

- **What happens:** on a Wayland desktop the app runs through XWayland. There is no native Wayland
  window (no fractional scaling from the compositor, blurrier text on HiDPI).
- **Where:** `packaging/linux/build-appimage.sh` (`EXTRA_PLATFORM_PLUGINS`).
- **Fix:** add `libqwayland-generic.so` (and the Wayland client libraries) to the AppImage; keep xcb
  as the default and let `QT_QPA_PLATFORM=wayland` pick Wayland.
- **Done when:** `QT_QPA_PLATFORM=wayland ./Millenium_Requester-*.AppImage` opens a native window.

### AppImage needs glibc 2.35 or newer

- **What happens:** the packages are built on Ubuntu 22.04, so they do not start on older
  distributions (Debian 11, Ubuntu 20.04, RHEL 8).
- **Where:** `.github/workflows/release.yml`.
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

### Release workflow untested on MSVC Release until the first tag

- **What happens:** the `release` preset (MSVC `/W4 /WX`, Release) is first built by the release dry
  run on a PR; a warning only seen in Release breaks the release, not CI.
- **Where:** `.github/workflows/ci.yml`.
- **Fix:** let the Windows CI job build the `release` preset as well, or document that a packaging
  PR must have a green dry run.
- **Done when:** a Release-only MSVC warning fails CI. `good first issue`

### Long line in THIRD_PARTY_NOTICES.txt

- **What happens:** line 46 is 119 characters; the rest of the file wraps at about 80.
- **Where:** `THIRD_PARTY_NOTICES.txt`.
- **Done when:** every line fits in 80 columns. `good first issue`

## Skins (`mr_ui`)

### A stylesheet with syntax errors is accepted silently

- **What happens:** Qt drops broken rules without a message, so a skin author gets no hint.
- **Where:** `src/ui/src/skin.cpp` (`loadOne`).
- **Fix:** check the stylesheet by applying it to a hidden widget and watching Qt's "Could not parse
  stylesheet" message (`qInstallMessageHandler`), then add a warning.
- **Done when:** a skin whose `.qss` has a syntax error loads with a warning in the status bar.

### Stylesheet `url()` reads local images; selector cost is unbounded

- **What happens:** a user skin's stylesheet can point `url(...)` at any image file the app can
  read, and a stylesheet with very many rules can make every repaint slow. Documented in
  [skins.md](skins.md); only the 1 MB size cap applies.
- **Where:** `src/ui/src/skin.cpp`.
- **Fix:** reject `url(` values outside the skin's folder, and cap the number of rules.
- **Done when:** a stylesheet with `url(/etc/...)` loads with a warning and without that rule.

### Skin warning order and placeholder built-ins

- **What happens:** with more than 64 skin folders, the cap warning can come before a non-UTF-8
  folder warning for a folder that sorts earlier. `builtInSkins` uses `Q_ASSERT` for a broken
  built-in, which is compiled out in the `ci` and `release` presets, so a broken built-in shows as a
  plain Fusion skin named after its id. The lone-surrogate folder-name test does not run on Windows.
- **Where:** `src/ui/src/skin.cpp`, `tests/ui/skin_test.cpp`.
- **Fix:** add a unit test that loads every built-in manifest and fails on a warning.
- **Done when:** a broken built-in manifest fails `ctest`. `good first issue`

## Response view (`mr_ui`)

### Large single-line bodies stall the UI briefly

- **What happens:** a 1–2 MB single-line body (below the highlight limit) stalls the UI for about
  0.3–0.6 s while it is laid out. A forced highlight of an 8 MB single line is slow, with no
  warning. A forced highlight of display-wrapped JSON may colour strings oddly across the inserted
  breaks.
- **Where:** `src/ui/src/response_view.cpp`, `src/ui/src/code_editor.cpp`.
- **Fix:** wrap long lines for display from a lower size; highlight in chunks or warn before a
  forced highlight of a long line.
- **Done when:** a 2 MB single-line JSON body shows without a stall over 100 ms.

### Display wrapping: CR LF rule untested

- **What happens:** the rule that a display break never splits a CR LF pair has no test.
- **Where:** `tests/ui/response_view_test.cpp`.
- **Done when:** a test covers a CR LF at the wrap column. `good first issue`

### Async pretty-print test is weak

- **What happens:** the test starts its clock after `showResponse` returns, so it cannot catch work
  done on the UI thread inside the call.
- **Where:** `tests/ui/response_view_test.cpp`.
- **Done when:** the clock starts before `showResponse`. `good first issue`

## Scripting (`mr_scripting`, send pipeline)

### The response is copied for tests

- **What happens:** test scripts get a copy of the response, so memory use near the 200 MB body cap
  can reach about twice the body size.
- **Where:** `src/ui/src/send_pipeline.cpp`, `src/scripting/src/api_req_res.cpp`.
- **Fix:** pass the response by shared pointer or `std::move` it into the test run and back.
- **Done when:** a 200 MB response with a test script peaks at about one body size.

### Time and cancel refusal also applies during API setup

- **What happens:** the allocator refuses memory once the deadline has passed or Cancel was pressed.
  This also applies while the host sets up the script API, before any user code runs.
- **Where:** `src/scripting/src/script.cpp`, `src/scripting/src/api_run.cpp`.
- **Fix:** turn the time/cancel refusal on only once user code starts.
- **Done when:** a test cancels during API setup and gets the normal Cancelled result.

### `stored` snapshot is not enforced

- **What happens:** script inputs carry a snapshot of stored values (used when a script unsets a
  value). That the snapshot stays unchanged is documented, not enforced.
- **Where:** `src/scripting/src/api_vars.cpp`, `docs/scripting-api.md`.
- **Done when:** the snapshot is read-only in code (const or a separate type), or a test pins the
  documented behaviour.

### Unreadable folder-script message wording

- **What happens:** the message for an unreadable `_folder.pre.js` / `_folder.test.js` is worded
  differently from the other unreadable-file messages.
- **Where:** `src/storage/src/store_scripts.cpp`.
- **Done when:** it names the script file in the same style as the request-file messages. `good
  first issue`

### Case-insensitive folder-script branch runs only on Windows and macOS CI

- **What happens:** the delete path that takes `_Folder.pre.js` as the folder's script is only
  exercised where the file system is case-insensitive; Linux CI skips it.
- **Where:** `tests/storage/store_test.cpp`.
- **Fix:** test it on Linux with a case-insensitive mount (for example a `vfat` loop image) when
  available.
- **Done when:** the branch has a test that runs on Linux CI, or the skip is stated in the test.

## Core and storage

### Duplicate-name secret edge in `entriesOf`; O(n²) duplicate check

- **What happens:** a scope that declares the same name twice, one of them secret, hits an edge case
  in `entriesOf`; the duplicate-name check compares every pair.
- **Where:** `src/core/src/environment.cpp`.
- **Fix:** decide which declaration wins for both value and secret flag; use a hash set for the
  check.
- **Done when:** a test covers a duplicated secret name and the check is linear.

### Symlinked `collection.yaml` cannot save changes

- **What happens:** by design the app never writes through a symlink. An unchanged symlinked file is
  left alone, but a real change is refused with a link error, so such collections cannot save edits
  to `collection.yaml`.
- **Where:** `src/storage/src/store_common.cpp` (`writeIfChanged`).
- **Fix:** none planned; document the error and how to replace the link with a file.
- **Done when:** `docs/file-format.md` explains the error. `good first issue`

## Cookies and runner (`mr_ui`)

### No test for a failed old-jar removal

- **What happens:** renaming an environment moves its cookie jar; a failed removal of the old file
  has no test.
- **Where:** `src/ui/src/cookie_jars.cpp`, `tests/ui/cookies_dialog_test.cpp`.
- **Done when:** a test makes the removal fail (read-only folder, POSIX) and checks the message.
  `good first issue`

### Idle-runner retarget test uses the same folder

- **What happens:** the test that reuses an idle runner window for a new target runs the same folder
  twice, so it cannot tell a retarget from a rerun.
- **Where:** `tests/ui/runner_test.cpp`.
- **Done when:** the test retargets to a different folder and checks the new results. `good first
  issue`

### Pipeline drain test cannot fail

- **What happens:** the test for closing the window during a running pre-request script passes even
  without the drain in `~MainWindow`; it only guards the prompt close.
- **Where:** `tests/ui/main_window_test.cpp`.
- **Done when:** removing the drain makes the test fail.

## OpenAPI (`mr_openapi`)

### Loader edge cases

- **What happens:**
  - On Windows, `$ref` paths that differ only in case load the same file twice (within the budget).
  - An unquoted `openapi: 3.10` is read by YAML as the number 3.1 and accepted as 3.1.
  - The "512 MB" in `The document expands to more than 512 MB` is typed, not taken from the limit.
  - An alias used as a mapping key becomes `<complex key N>`.
  - A `null` key and an `""` key both become `""`.
  - No test counts the `safeKey` calls.

- **Where:** `src/openapi/src/spec.cpp`, `src/openapi/src/yaml_json.cpp`,
  `tests/openapi/spec_test.cpp`.
- **Done when:** each point has a test and either a fix or a sentence in `docs/openapi.md`.

### Import warnings and types

- **What happens:** warning de-duplication is O(k²); the `Not enough memory to load the spec`
  warning has an empty `where`; `typeOf` for `["null"]` is obscure; the `bad_alloc` catch has no
  test; required parameters get type-generated examples (an accepted deviation).
- **Where:** `src/openapi/src/import.cpp`, `src/openapi/src/examples.cpp`.
- **Done when:** de-duplication uses a set, the warning names the file, and the catch is tested.

### A request skipped for a long path has already added its server

- **What happens:** an operation skipped because its path is too long still leaves its server in the
  environments.
- **Where:** `src/openapi/src/import.cpp`.
- **Done when:** a skipped operation adds no server. `good first issue`

### YAML output turns U+FFFE into U+FFFD

- **What happens:** exporting a value that contains U+FFFE writes U+FFFD. The YAML emitter also
  still lives in `export.cpp` instead of `yaml_json.cpp`.
- **Where:** `src/openapi/src/export.cpp`, `src/openapi/src/yaml_json.cpp`.
- **Done when:** U+FFFE round-trips (escaped) and the emitter sits with the parser.

### New-collection import: partial files and no cancel

- **What happens:** a failed write of a new collection can leave partial files (the message asks for
  another folder); the write cannot be cancelled.
- **Where:** `src/storage/src/store.cpp` (`writeNewCollection`), `src/ui/src/import_wizard.cpp`.
- **Fix:** write into a temporary folder next to the target and rename it at the end.
- **Done when:** a failed write leaves no new files.

### Import into an open collection keeps `username`

- **What happens:** on import into an open collection, a plain `username` variable is not renamed
  when it clashes; the import note names it.
- **Where:** `src/openapi/src/import_auth.cpp`.
- **Done when:** it is renamed like the other clashing names, or the behaviour is in
  `docs/openapi.md`.

### `sensitiveName` blanks harmless names

- **What happens:** export and import redact by strong substrings (`token`, `secret`, `session`,
  ...) or exact words, so names like `tokenizer` are blanked; non-ASCII letters count as separators.
  This is the chosen side: never under-redact.
- **Where:** `src/openapi/src/export.cpp` (`sensitiveName`), `docs/openapi.md`.
- **Fix:** an allow-list of common harmless words, with tests that no credential name slips through.
- **Done when:** `tokenizer` is exported and every name in the current redaction tests is still
  blanked.

### OpenAPI test gaps

- **What happens:** the folder effective-auth test covers one level only; the suffix test checks
  properties only; a restarted, not-deleted wizard could race the cancel flag (unreachable today);
  the M5 sentence in `docs/openapi.md` has no test; the clamp test lacks explicit includes.
- **Where:** `tests/openapi/`, `tests/ui/openapi_ui_test.cpp`.
- **Done when:** each gap has a test. `good first issue`

### The HTTP client allocates a string per header

- **What happens:** each request header is built as its own `std::string` before it goes to libcurl.
- **Where:** `src/http/src/client.cpp`.
- **Done when:** headers are built in one buffer, with a benchmark showing no regression.

## Carried from PR #3 (not re-checked against the code)

These were deferred to Plan 7 in PR #3 and not taken up. Check each against the code before
opening an issue.

- CR LF becomes LF when a body passes through the body editor.
- The Raw view replaces invalid UTF-8; say so in the view.
- The 8 MiB text cut can split a UTF-8 character.
- A Cancel at the instant the 200 MB cap is hit reads as a truncated success.
- Copy as curl omits the default 30 s `--max-time`.
- Non-ASCII client certificate and key paths on Windows.
- HEAD with a body exports as `--request HEAD`.
- Switching the body kind resets undo.
- The 200 ms test-server read timeout could flake; add a raw-socket test for custom methods.
- Test gaps: `MissingFolderYamlReportedOnce` re-report, disabled and empty-value header
  round-trip, kind toggle keeps form data, `..` escape, non-ASCII body paths, a tighter
  responsiveness test.

## Docs

### Lines over the wrap width

- **What happens:** a few lines in `docs/architecture.md`, `src/http/README.md`,
  `docs/file-format.md` and the scripting docs are longer than 100 characters.
- **Done when:** no Markdown line outside tables and links is over 100 characters. `good first
  issue`


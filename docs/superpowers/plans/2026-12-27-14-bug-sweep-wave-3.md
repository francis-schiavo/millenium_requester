# Bug Sweep Wave 3 (build, packaging, docs, last leftovers) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix the wave 3 entries of `docs/backlog.md` and the user-visible bugs that wave 2's
reviews added, each to its "Done when" (as amended below), and remove each fixed entry. Then
rewrite the backlog's intro to say what is left and why.

**Architecture:** Fixes stay in the files that own each bug. Three helpers run in parallel
worktrees in batch 1. Batch 2 starts from the merge of batch 1:

- **Batch 1**
  - G1: packaging (`release.yml`, `packaging/`). Tasks 1–2.
  - G2: build and CI (`ci.yml`, CMake). Task 3.
  - G3: UI leftovers. Tasks 4–7.
- **Batch 2**
  - G4: include checking. Task 8. It touches most sources, so it runs after the others.
  - G5: docs wrap width. Task 9.

The main agent owns Task 10: backlog, final review, push.

**Tech Stack:** CMake presets, GitHub Actions, linuxdeploy, libcurl, Qt 6.8, clang-tidy.

**Spec:** docs/superpowers/specs/2026-12-26-backlog-bug-sweep-design.md (wave 3). Entries are
quoted from docs/backlog.md by title. An entry's **Fix** and **Done when** bind unless this plan
rules otherwise.

## Global Constraints

- All `AGENTS.md` rules hold. Use `///` on public symbols. Use `waitFor`, never `QTRY_*`. Write
  files atomically.
- A packaged build must pass `--version` and `--smoke-test` with Qt dev paths removed.
- Every message or limit quoted in the docs matches the code, so change both in the same commit.
- Commit with `git commit -s`, ending the message with
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Helpers never push, never watch CI and never use `git stash` or `pgrep -f` wait loops.
- Always build with the `ci` preset before reporting (`-Werror`; the `dev` preset hides warnings).
  Run `clang-tidy -p build/ci --warnings-as-errors='*'` on every changed `src/*.cpp`, and
  `clang-format -i` on every changed file.
- Windows-only sources are wrapped whole in `#ifdef _WIN32`: CI's clang-tidy reads every
  `src/*.cpp` on Linux.
- UI timing assertions compare against the run's own total, never only a fixed bound.
- Do not touch the window-icon work: `packaging/icons/`, `.rc` files, `setWindowIcon`,
  `SetupIconFile`.
- Do not edit `docs/backlog.md`; Task 10 does that.
- Code signing and the old-glibc build ("AppImage needs glibc 2.35 or newer") stay in the
  backlog: the first needs something only the user has, the second a big build change.

## Rulings made while writing this plan

- **Scope.** Wave 2's reviews added entries. This wave fixes the user-visible bugs among them:
  "Windows tree watch reports every `.git` change", "Windows tree watch never retries a refused
  root", "A file the app may not read is reported as "Too many files to watch"", "A session
  checkpoint can ask "Quit Anyway"", "A cancelled logout can skip the next quit's save warning",
  "One stylesheet rule with a huge selector list bypasses the rule cap" and "Racy stamps cost a
  read on every save" (docs). The `... small cleanups` and `... test gaps` entries stay in the
  backlog as issue-ready work.
- **libcurl.** The Linux release job builds one pinned libcurl 8.x release from the curl.se
  tarball. The plan pins the version and checks the SHA-256 published on curl.se. The build uses
  Ubuntu 22.04's OpenSSL 3 and nghttp2 and installs to a prefix the build and linuxdeploy use.
  Windows keeps vcpkg.
- **Wayland.** The AppImage and tar.gz bundle the Wayland platform plugin and its shell
  integration. `AppRun` sets `QT_QPA_PLATFORM=xcb;wayland` when the user has not set it. xcb stays
  the default, and Wayland is used when xcb cannot start (no XWayland) or the user sets
  `QT_QPA_PLATFORM=wayland`.
- **Checkpoint wording.** When `commitDataRequest` is a checkpoint, not a logout, a failing save
  shows the buttons **Continue** and **Cancel**, never **Quit Anyway**. A checkpoint is a call
  where `QGuiApplication::isSavingSession()` is true but the session manager reports no shutdown.
  The message text stays `Could not save <collection name>: <error>`.

## Review Focus

1. **A system where libcurl's dependencies come from a different OpenSSL than the bundled one.**
   The AppImage must not mix `libssl` versions: every library libcurl needs is bundled or is
   glibc. Task 1 checks this with `ldd` on the extracted AppDir.
2. **A pure Wayland session with no XWayland.** The app still opens, through the fallback in the
   platform list. Task 2 tests this under headless `weston`.
3. **A Release-only warning, for example an unused variable under `NDEBUG`.** It fails a normal
   PR. Task 3 shows this with a throwaway commit that it does not keep.
4. **A `.git` directory nested deeper, such as a submodule's `.git` file.** It is skipped like
   the top-level one. Task 4's mapping test covers `sub/.git` and `sub/.git/x`.
5. **`misc-include-cleaner` on Qt headers.** It can ask for private Qt headers (`<qwidget.h>`
   style). Task 8 configures it to keep public `<QWidget>` includes and takes no private Qt
   header.

---

## G1: packaging (batch 1, one helper, Tasks 1–2 in order)

### Task 1: libcurl 8.x in the Linux packages

**Entries:** "Linux packages ship libcurl 7.81", "Long line in THIRD_PARTY_NOTICES.txt"

**Files:**
- `.github/workflows/release.yml` (`linux` job)
- a new `packaging/linux/build-libcurl.sh`
- a new `packaging/linux/check-bundled-libcurl.sh`
- `packaging/linux/build-appimage.sh`, only if it needs the library path
- `THIRD_PARTY_NOTICES.txt`
- `docs/releasing.md`

- [ ] **Step 1:** Write `build-libcurl.sh <version> <sha256> <prefix>`.
  - It downloads `https://curl.se/download/curl-<version>.tar.xz` with the same
    retry-and-verify `fetch` as `build-appimage.sh`.
  - It builds with CMake: `-DCURL_USE_OPENSSL=ON -DUSE_NGHTTP2=ON -DBUILD_CURL_EXE=OFF
    -DBUILD_SHARED_LIBS=ON -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF -DBUILD_TESTING=OFF`.
  - It installs to `<prefix>`.
  - Pin the newest 8.x release on curl.se when you write it, with its published SHA-256. Put the
    pair in `release.yml` as env `CURL_VERSION` and `CURL_SHA256`.
- [ ] **Step 2:** Write `check-bundled-libcurl.sh <appdir> <version>`. It fails unless all of
  these hold:
  - `usr/lib/libcurl.so.4` holds the string `<version>`.
  - `ldd usr/lib/libcurl.so.4` resolves `libssl.so.3`, `libcrypto.so.3` and
    `libnghttp2.so.14` to files under `<appdir>` (or under the extracted AppDir).
  - Its `DT_NEEDED` list has no `libcurl-gnutls` or other second TLS library.

  Test the script locally against the system libcurl 7.x (expect a failure naming the version
  found) and against a local build of Step 1 in a scratch prefix (expect success), if the
  machine can build it. Otherwise say so in the report.
- [ ] **Step 3:** Change the `linux` job:
  - Install `libssl-dev` and `libnghttp2-dev`, and drop `libcurl4-openssl-dev`.
  - Run `build-libcurl.sh` into `$RUNNER_TEMP/curl`, cached with `actions/cache` keyed on
    `CURL_VERSION`.
  - Configure with `-DCMAKE_PREFIX_PATH=$RUNNER_TEMP/curl`, and give
    `LD_LIBRARY_PATH=$RUNNER_TEMP/curl/lib` to the test, package and linuxdeploy steps.
  - After packaging, extract the AppImage (`--appimage-extract`) and run
    `check-bundled-libcurl.sh` on it and on the tar.gz tree, before the smoke tests.
- [ ] **Step 4:** In `THIRD_PARTY_NOTICES.txt`:
  - Describe the Linux libcurl as "built from the curl.se release named in the release notes
    (8.x) with OpenSSL 3 and nghttp2 from Ubuntu 22.04".
  - Keep every line within 80 columns, line 46 included.
  - Add a sentence to `docs/releasing.md` on how to bump `CURL_VERSION`/`CURL_SHA256`.
- [ ] **Step 5:** Commit `packaging: build and bundle libcurl 8.x for Linux`.

### Task 2: Wayland in the Linux packages

**Entry:** "Linux packages bundle only the xcb and offscreen platform plugins"

**Files:**
- `packaging/linux/build-appimage.sh`, and the AppRun or hook it installs
- `.github/workflows/release.yml`
- `packaging/linux/smoke-test.sh`, only if it needs an option
- `docs/manual/12-limits-and-troubleshooting.md`, or the chapter that names platforms
- `docs/releasing.md`

- [ ] **Step 1:** Add `libqwayland-generic.so` to the bundled platform plugins. Also bundle the
  Wayland client libraries, and the Qt plugin folders `wayland-shell-integration`,
  `wayland-decoration-client` and `wayland-graphics-integration-client`. With
  linuxdeploy-plugin-qt that means `EXTRA_PLATFORM_PLUGINS` plus `EXTRA_QT_MODULES=waylandclient`.
  Check the plugin's README for the variable names at the pinned tag.
- [ ] **Step 2:** In the AppRun hook, use `export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-xcb;wayland}"`
  (see Rulings). Apply the same rule to the tar.gz launcher.
- [ ] **Step 3:** CI test in the `linux` job:
  - Install `weston`.
  - Start `weston --backend=headless-backend.so --socket=mr-wayland &` with
    `XDG_RUNTIME_DIR=$RUNNER_TEMP/xdg` (mode 0700).
  - Run the AppImage smoke test with `QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=mr-wayland`.
  - Also run it with `DISPLAY` unset and no `QT_QPA_PLATFORM`, so the fallback must pick Wayland.
  - Stop weston afterwards.
- [ ] **Step 4:** Docs. The manual says the app uses X11 (XWayland) by default and how to choose
  Wayland, and `docs/releasing.md` mentions the Wayland smoke test.
- [ ] **Step 5:** Commit `packaging: bundle the Wayland platform plugin`.

## G2: build and CI (batch 1, one helper)

### Task 3: Release preset in CI, test-support target, static yaml-cpp

**Entries:** "CI never builds the `release` preset", "`qt_wait.h` needs gtest and Qt6::Test from
its users", "yaml-cpp could build as a shared library"

**Files:** `.github/workflows/ci.yml`, `tests/CMakeLists.txt`, `cmake/Dependencies.cmake`

- [ ] **Step 1:** Add a `linux-release` job to `ci.yml`.
  - Same container and dependencies as `linux`.
  - It runs `cmake --preset release -DMR_FETCH_KSYNTAXHIGHLIGHTING=OFF` (match what the `linux`
    job does for KSyntaxHighlighting) and `cmake --build --preset release`. No tests: warnings
    are the point.
  - Prove it: on a scratch branch that is never pushed, add `int unused = 0;` under
    `#ifdef NDEBUG` in a source file and show that `cmake --build --preset release` fails locally
    and `--preset ci` does too. If `ci` does not fail, say so: that is the case the job catches.
    Discard the change.
- [ ] **Step 2:** Add `add_library(mr_qt_test_support INTERFACE)` linking `mr_test_support`,
  `GTest::gtest` and `Qt6::Test`, and use it in `mr_ui_tests` (and any other target that
  includes `qt_wait.h`) instead of linking those two directly.
- [ ] **Step 3:** In `Dependencies.cmake`, add
  `set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)` before yaml-cpp is fetched. Check it:
  configure a scratch build with `-DYAML_BUILD_SHARED_LIBS=ON`, and see that
  `build/<x>/_deps/yaml_cpp-build` holds `libyaml-cpp.a` and no `.so`.
- [ ] **Step 4:** The full `ctest --preset ci` passes. Then commit
  `build: release preset in CI; qt test-support target; static yaml-cpp`.

## G3: UI leftovers (batch 1, one helper, Tasks 4–7 in order)

### Task 4: Windows tree watch: skip `.git`, retry a refused root

**Entries:** "Windows tree watch reports every `.git` change", "Windows tree watch never retries
a refused root"

**Files:**
- `src/ui/src/tree_watch_reports.h` (and its `.cpp` if it has one)
- `src/ui/src/win_tree_watcher.cpp` and `.h`
- `src/ui/src/collection_session_watch.cpp`
- tests in `tests/ui/` (the existing `TreeWatch` tests, and `collection_session_test.cpp`)

- [ ] **Step 1: Failing tests.**
  - `TreeWatch.GitNamesAreSkipped`: `detail::treeReports` gives no report for `.git`,
    `.git\HEAD`, `sub\.git` or `sub\.git\x`. It still reports `.gitignore` and `a.git.yaml`.
  - `TreeWatch.RefusedRootIsRetriedOnce`: put the refusal bookkeeping in a platform-free
    `detail::` helper. A root whose first read was refused is retried at the next rearm; after a
    second refusal it stays per-folder until reopen. A root that only lost its watch later
    (after delivering changes) is retried every rearm. Give the helper a `///` comment.
- [ ] **Step 2:** Run them; they fail.
- [ ] **Step 3:** Implement. Skip in the worker before emitting. Record a refusal only when the
  first read in `watch()` is refused, as the entry says.
- [ ] **Step 4:** The full `ctest --preset ci` passes. Then commit
  `session: Windows tree watch skips .git and retries a refused root`.

### Task 5: Unreadable watched file is worded apart from the limit

**Entry:** "A file the app may not read is reported as "Too many files to watch""

**Files:**
- `src/ui/src/collection_session_watch.cpp`
- `src/ui/include/mr/ui/collection_session.h`
- the docs and manual that quote the message: find them with
  `grep -rn "Too many files to watch" docs src`
- tests in `tests/ui/collection_session_test.cpp`

- [ ] **Step 1: Failing tests.**
  - `UnwatchableFileReportsTheWatchLimitOnce` becomes `UnreadableFileIsReportedByName`. It
    expects `Cannot watch <file>; changes made outside the app may be missed`, where `<file>` is
    the path relative to the collection root, once per file.
  - A new test, behind a `///` seam that makes `addPaths` refuse a readable file, still expects
    `Too many files to watch; changes made outside the app may be missed`.
  - Guard both with `GTEST_SKIP` where `chmod` cannot make a file unreadable (Windows, root).
- [ ] **Step 2:** Run them; they fail.
- [ ] **Step 3:** Implement. When `addPaths` refuses a path, tell an unreadable file apart from
  the limit. Update every doc that quotes either message.
- [ ] **Step 4:** The full `ctest --preset ci` passes. Then commit
  `session: name a watched file the app cannot read`.

### Task 6: Checkpoint and cancelled-logout prompts

**Entries:** "A session checkpoint can ask "Quit Anyway"", "A cancelled logout can skip the next
quit's save warning"

**Files:** `src/ui/src/main_window.cpp` and `.h`, the manual chapter that describes saving at
quit, tests in `tests/ui/main_window_test.cpp`

- [ ] **Step 1: Failing tests.** Use the existing `///` test entry point for `commitData`; extend
  it to say checkpoint or shutdown, and whether interaction is allowed.
  - `MainWindow.CheckpointWithFailingSaveOffersContinue`: the box shows **Continue** and
    **Cancel**, never **Quit Anyway**.
  - `MainWindow.CancelledLogoutStillWarnsAtNextQuit`: a logout with no interaction and a failing
    save, then a normal close with the save still failing. The close shows the
    `Could not save <collection name>: <error>` box.
- [ ] **Step 2:** Run them; they fail.
- [ ] **Step 3:** Implement. Honour the logout's agreement only while the session is ending,
  per the entry's Fix. Word the checkpoint per the Rulings, and update the manual sentence on
  saving at quit.
- [ ] **Step 4:** The full `ctest --preset ci` passes. Then commit
  `ui: checkpoints never offer to quit; a cancelled logout still warns`.

### Task 7: Selector cap for skin stylesheets

**Entry:** "One stylesheet rule with a huge selector list bypasses the rule cap"

**Files:** `src/ui/src/skin.cpp`, `docs/skins.md`, tests in `tests/ui/skin_test.cpp`

- [ ] **Step 1: Failing test.** `Skin.HugeSelectorListIsNotApplied`: a skin with one rule of
  100,000 comma-separated selectors is not applied. The warning is
  `<skin>: the stylesheet has more than 2,000 selectors; it was not applied`, and the app falls
  back as it does for the rule cap.
- [ ] **Step 2:** Run it; it fails.
- [ ] **Step 3:** Implement. Count top-level selectors (top-level commas plus one per rule)
  against a 2,000 cap, with a `static_assert` tying the constant to the message as the rule cap
  does. `docs/skins.md` lists the limit and the warning.
- [ ] **Step 4:** The full `ctest --preset ci` passes. Then commit
  `skins: cap selectors as well as rules`.

## G4: include checking (batch 2, one helper)

### Task 8: `misc-include-cleaner` in CI

**Entry:** "No include checking"

**Files:** `.clang-tidy`, and any `src/**` and `tests/**` source it flags. CI already runs
clang-tidy on `src/*.cpp` with warnings as errors.

- [ ] **Step 1:** Enable `misc-include-cleaner` in `.clang-tidy`. Set `IgnoreHeaders` so that
  Qt's private and lower-case headers (`.*/qt6/.*/q[a-z_]*\.h`, `.*_p\.h`) and the system
  internals libstdc++ maps badly (`bits/.*`) are never suggested. Public Qt includes stay in
  the `<QWidget>` form.
- [ ] **Step 2:** Run clang-tidy over every `src/**/*.cpp` with the `ci` build. Fix each report
  by adding the missing include or removing the unused one. Never add a private header.
- [ ] **Step 3:** Build every preset available locally (`ci`, `release`) and run the full
  `ctest --preset ci`. Windows-only files cannot be checked here, so add includes there only by
  reading them.
- [ ] **Step 4:** Commit `build: check includes with misc-include-cleaner`. If the diff is very
  large, split it into one commit per module.

## G5: docs (batch 2, one helper)

### Task 9: Wrap width and the racy-stamp read cost

**Entries:** "Lines over the wrap width", "Racy stamps cost a read on every save"

**Files:** every `*.md` in the repository outside `docs/superpowers/` and `build/`, and
`docs/architecture.md` (the racy-stamp paragraph)

- [ ] **Step 1:** Re-wrap every Markdown line over 100 characters outside tables, code blocks,
  headings and lines that are one link or URL.
  - Do not change any wording. Check by comparing `tr -s ' \n' ' '` of each file before and
    after: the result must be identical.
  - Find the lines with
    `grep -rn --include='*.md' -E '^.{101,}' . | grep -v -E 'docs/superpowers|/build/'`, ignoring
    table rows and code.
- [ ] **Step 2:** Add the read cost to the racy-stamp paragraph in `docs/architecture.md`, in
  the entry's terms. On a file server whose clock runs ahead, every autosave reads about the
  whole collection. On a local disk, the files of the last save cost one extra read on the next
  save.
- [ ] **Step 3:** Commit `docs: wrap at 100 columns; racy-stamp read cost`.

## Wrap-up (main agent)

### Task 10: Merge, backlog, review, push

- [ ] **Step 1:** Merge batch 1.
  - Run `cmake --preset ci && cmake --build --preset ci && ctest --preset ci`, clang-tidy on
    every changed `src/*.cpp`, and clang-format.
  - Start batch 2 from the merged head. Merge it and run the same checks.
- [ ] **Step 2:** Update the backlog.
  - Delete every entry fixed in Tasks 1–9.
  - Rewrite the intro to say what remains and why: features the user kept in the backlog
    (OAuth Password/Implicit/Device Code, extra OAuth parameters, the 401 retry, request
    descriptions, a GitHub Pages site), signing (needs the user's certificate), the old-glibc
    build (a big build change), Schannel mutual TLS (needs a TLS test server), and the small
    cleanups.
  - Add the Minors the reviews defer.
- [ ] **Step 3:** Run the final whole-branch review and its one fix wave. Then push and open
  the PR `Bug sweep wave 3: build, packaging and docs`, with the body ending
  `🤖 Generated with [Claude Code](https://claude.com/claude-code)`. The release workflow also
  runs on this PR, because it touches `packaging/**`. Both workflows must be green before
  merging.

# Skins, Performance, Packaging and Releases Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ship v0.1.0: switchable skins (4 built in, user skins from a folder), font and highlight-limit
preferences, checked performance targets, the most important deferred fixes, and GitHub Releases
with a Linux AppImage + tar.gz and a Windows zip + installer.

**Architecture:** Skins live in `mr_ui` (`skin.h`): a manifest (`skin.json`) + optional `.qss` +
editor theme name, built-ins in Qt resources, user skins in `<configDir>/skins/<id>/`. The app gains
`--version` and `--smoke-test` so packaged builds can be checked without a display. Packaging is
scripts under `packaging/`; a tag-triggered workflow builds, smoke-tests, checksums and publishes.

**Tech Stack:** C++20, Qt 6.5+ Widgets, KF6 SyntaxHighlighting, CMake presets, GitHub Actions,
linuxdeploy (+ Qt plugin), windeployqt, Inno Setup.

**Spec:** docs/superpowers/specs/2026-12-22-millenium-requester-design.md (§7 Skins, §9, §11)

## Global Constraints

- Shipped skins: **Windows 2000** (default: Qt "Windows" style + palette `#d4d0c8` greys, navy
  gradient on in-app headers: pane headers, dock titles), **Modern Light**, **Modern Dark** (Qt
  "Fusion" style + palettes), **High Contrast**.
- A skin = a folder with a manifest (name, base Qt style, palette) plus an optional Qt stylesheet
  (`.qss`) and an editor colour theme. Users drop skins into the skins folder in their config dir.
- Switch from View › Skin, applied live without restart. Editor syntax colours follow the skin
  (KSyntaxHighlighting themes). Font family and size are preferences independent of the skin.
- Performance: cold start to usable window < 1 s; idle CPU 0% (no polling, no animations);
  responses up to 50 MB open without hanging; highlighting and pretty printing disabled above a
  configurable size (default 2 MB) with a button to force them; 1,000-request tree < 300 ms.
- No network access except the user's own requests (packaging scripts may download build tools;
  the app never does). No telemetry, no update check.
- Licence MIT; Qt under LGPLv3 with dynamic linking: release bundles ship Qt as shared libraries
  plus the LGPL text and a third-party notices file.
- Releases: Linux AppImage (+ tar.gz), Windows zip (+ installer), unsigned, `SHA256SUMS`, each
  artifact smoke-tested before publishing. macOS CI job back on, allowed to fail.
- CI runs cost time: implementers never push; the controller pushes only when a task needs CI
  (Task 6) and at the end.
- AGENTS.md rules hold: `///` on every public symbol, no `QTRY_*` (use `waitFor`/`FIND`),
  MSVC /W4 /WX and clang-tidy warnings-as-errors, `git commit -s`, never delete or overwrite a
  file the app did not write.

## Review Focus

1. A user skin with a broken, huge or hostile manifest/stylesheet → skipped with a warning; the app
   still starts with Windows 2000 (Task 1: `BadUserSkinsAreSkippedWithWarnings`).
2. The saved skin no longer exists (folder deleted) → Windows 2000, no crash (Task 2:
   `MissingSavedSkinFallsBackToWin2000`).
3. Switching to Modern Dark with editors open → editor theme turns dark, text stays readable, no
   restart (Task 2: `EditorsFollowSkinTheme`).
4. A packaged build on a machine without Qt or dev packages → starts (Task 6: smoke test runs the
   packaged binary with Qt paths removed from the environment).
5. A tag whose version differs from `project(VERSION)` → the release fails before publishing
   (Task 6: `check-version` step).

---

### Task 1: Skin model and loader

**Files:**
- Modify: `src/ui/include/mr/ui/skin.h`, `src/ui/src/skin.cpp`
- Create: `src/ui/skins/{win2000,modern-light,modern-dark,high-contrast}/skin.json`,
  `src/ui/skins/win2000/skin.qss`, `src/ui/skins/skins.qrc` (prefix `/skins`)
- Modify: `src/ui/CMakeLists.txt` (add the qrc), `src/app/main.cpp`
- Test: `tests/ui/skin_test.cpp`

**Interfaces:**
- Produces:
  ```cpp
  namespace mr::ui {
  struct Skin {
      QString id;           // folder name; built-ins: win2000, modern-light, modern-dark, high-contrast
      QString name;         // manifest "name"
      QString baseStyle;    // manifest "style": a QStyleFactory key
      QPalette palette;
      QString styleSheet;   // contents of the stylesheet file, or empty
      QString editorTheme;  // KSyntaxHighlighting theme name, or empty = pick by palette lightness
      bool builtIn = false;
  };
  std::vector<Skin> builtInSkins();
  std::vector<Skin> loadSkins(const std::filesystem::path& userSkinsDir, QStringList* warnings);
  const Skin* findSkin(const std::vector<Skin>& skins, const QString& id); // nullptr if absent
  void applySkin(QApplication& app, const Skin& skin);
  std::filesystem::path userSkinsDir(const AppPaths& paths); // configDir / "skins"
  }
  ```
  `loadSkins` returns built-ins first, then valid user skins sorted by id. A user skin whose id equals
  a built-in id gets id `user-<id>`. `applyWin2000Skin` is removed; `main.cpp` applies `win2000`.
- Manifest (`skin.json`):
  `{"name": "...", "style": "Windows"|"Fusion"|…, "palette": {"<QPalette::ColorRole name>": "#rrggbb", …},
  "stylesheet": "skin.qss", "editorTheme": "Default"}`. Only `name` and `style` are required.

- [ ] **Step 1: Write the failing tests** in `tests/ui/skin_test.cpp`:
  - `BuiltInSkinsLoad`: ids in order `win2000, modern-light, modern-dark, high-contrast`; names
    `Windows 2000`, `Modern Light`, `Modern Dark`, `High Contrast`; `win2000.baseStyle == "Windows"`,
    its `palette.color(QPalette::Window) == QColor("#d4d0c8")`, `Highlight == #0a246a`, its
    `styleSheet` non-empty; Modern Light/Dark use `Fusion`; Modern Dark `Window` lightness < 100;
    High Contrast: black `Window`, white `WindowText`.
  - `UserSkinLoadsFromFolder`: a temp `skins/ocean/skin.json` + `skin.qss` → a skin with id `ocean`,
    its stylesheet text, `builtIn == false`, listed after the built-ins.
  - `BadUserSkinsAreSkippedWithWarnings`: each case is skipped (or field ignored) with this exact
    warning text (`<id>` = folder name):
    - invalid JSON → `Skin "<id>": skin.json is not valid JSON`
    - manifest > 64 KB → `Skin "<id>": skin.json is larger than 64 KB`
    - missing name/style → `Skin "<id>": skin.json needs "name" and "style"`
    - stylesheet `../x.qss`, `a/b.qss`, `C:\x.qss` or a symlink → `Skin "<id>": the stylesheet must be a file in the skin's folder`
    - stylesheet > 1 MB → `Skin "<id>": the stylesheet is larger than 1 MB`
    - unknown style → loaded with `Fusion` and `Skin "<id>": unknown style "<style>"; using Fusion`
    - bad role / colour → field ignored, `Skin "<id>": unknown palette role "<role>"` /
      `Skin "<id>": "<value>" is not a colour for <role>`
    - a folder without `skin.json` and plain files in `skins/` → silently ignored.
    - `skins/` missing → no warning, only built-ins.
  - `SameIdAsBuiltInIsRenamed`: user `skins/win2000/` → id `user-win2000`.
  - `ApplySkinSetsStyleAndPalette`: after `applySkin(app, modern-dark)`,
    `app.style()->name().compare("fusion", Qt::CaseInsensitive) == 0` and the app palette's Window
    equals the skin's; after applying win2000, `qApp->styleSheet()` equals its stylesheet.
- [ ] **Step 2: Run** `ctest --preset dev -R Skin` → FAIL (does not compile).
- [ ] **Step 3: Implement** with `QJsonDocument`; read at most limit+1 bytes; palette roles by
  `QMetaEnum::fromType<QPalette::ColorRole>()`; colours via `QColor::fromString` + `isValid()`.
  `applySkin` sets style (fallback `Fusion`), palette, stylesheet (empty clears), and stores
  `editorTheme` in `app.setProperty("mr.editorTheme", …)`. The win2000 qss draws the navy gradient
  (`#0a246a` → `#a6caf0`, white bold text) on the widgets that already act as pane headers and on
  `QDockWidget::title`; find those widgets (`objectName`) in `main_window.cpp`/`collection_tree.cpp`
  and give them `objectName("paneHeader")` if they have none.
- [ ] **Step 4: Run** `ctest --preset dev -R Skin` → PASS; full `ctest --preset dev` → PASS.
- [ ] **Step 5: Commit** `ui: skins from manifests; four built-in skins`.

### Task 2: View › Skin, fonts, highlight limit

**Files:**
- Modify: `src/ui/src/main_window.cpp`, `src/ui/include/mr/ui/main_window.h`,
  `src/ui/src/code_editor.cpp`, `src/ui/include/mr/ui/code_editor.h`,
  `src/ui/src/preferences_dialog.cpp`, `src/ui/include/mr/ui/preferences_dialog.h`,
  `src/ui/src/response_view.cpp`, `src/app/main.cpp`
- Create: `src/ui/include/mr/ui/appearance.h`, `src/ui/src/appearance.cpp`
- Test: `tests/ui/appearance_test.cpp`

**Interfaces:**
- Consumes: Task 1's `loadSkins`, `findSkin`, `applySkin`, `userSkinsDir`.
- Produces (`appearance.h`):
  ```cpp
  namespace mr::ui {
  inline constexpr auto kSkinKey = "ui/skin";              // default "win2000"
  inline constexpr auto kFontFamilyKey = "ui/fontFamily";  // "" = the skin's font
  inline constexpr auto kFontSizeKey = "ui/fontSize";      // 0 = the skin's size; else 6..24
  inline constexpr auto kHighlightLimitKey = "ui/highlightLimitMb"; // 1..50, default 2
  /// Applies the saved skin (falling back to win2000) and font to `app`; returns the skin id used.
  QString applyAppearance(QApplication& app, QSettings& settings, const std::vector<Skin>& skins);
  /// The highlight / pretty-print limit in bytes from settings (clamped 1..50 MB).
  std::size_t highlightLimitBytes(const QSettings& settings);
  }
  ```
  `CodeEditor` gets `void setHighlightLimit(std::size_t bytes)` (default
  `core::kMaxPrettyPrintBytes`) and re-picks its theme on `QEvent::ApplicationPaletteChange`:
  `mr.editorTheme` app property by name if valid, else the repository default Dark or Light theme by
  `palette().color(QPalette::Base).lightness() < 128`.

- [ ] **Step 1: Write the failing tests** in `tests/ui/appearance_test.cpp`:
  - `ViewMenuListsSkinsAndSwitchesLive`: View › Skin has one checkable action per skin
    (`objectName` `skinAction_<id>`), exactly one checked; triggering `skinAction_modern-dark` makes
    the app palette dark, checks it, saves `ui/skin = modern-dark`; no restart, open tabs kept.
  - `MissingSavedSkinFallsBackToWin2000`: `ui/skin = gone` → `applyAppearance` returns `win2000`.
  - `EditorsFollowSkinTheme`: an open `CodeEditor`'s theme is a dark theme after switching to Modern
    Dark and a light one after Windows 2000 (`highlighter theme().isValid()` and its
    `editorColor(BackgroundColor)` lightness).
  - `FontPreferenceOverridesSkinFont`: family `DejaVu Sans Mono`, size 13 → `QApplication::font()`
    has them after apply and after a skin switch; size 99 → clamped to 24; 0 → the skin's size.
  - `HighlightLimitIsConfigurable`: Preferences spin box `highlightLimitMb` (1–50, default 2, suffix
    ` MB`); limit 1 MB → a 1.5 MB JSON response shows the existing "Large body" note and no
    highlighting; 4 MB limit → highlighted.
- [ ] **Step 2: Run** `ctest --preset dev -R Appearance` → FAIL.
- [ ] **Step 3: Implement.** `main.cpp` loads skins with `userSkinsDir(AppPaths::standard())`, calls
  `applyAppearance` before building the window; warnings go to the status bar once the window shows.
  Preferences adds `Font:` (`QFontComboBox`, first item `(skin default)`), `Size:` (0 = skin
  default, 6..24), `Highlight bodies up to:` (MB) on a new `Appearance` group; applying saves and
  re-applies live. Response view and body editors read `highlightLimitBytes`.
- [ ] **Step 4: Run** `ctest --preset dev` → PASS.
- [ ] **Step 5: Commit** `ui: View › Skin, font and highlight-limit preferences`.

### Task 3: Performance checks, --version, --smoke-test

**Files:**
- Modify: `src/app/main.cpp`, `src/app/CMakeLists.txt` (version define from `PROJECT_VERSION`)
- Create: `src/app/cli.h`, `src/app/cli.cpp` in a static library `mr_app_cli` (links `mr_ui`; the
  executable links it, so tests can too), `tests/ui/perf_test.cpp`,
  `tests/app/cli_test.cpp` (+ `tests/CMakeLists.txt` entry)
- Modify: `src/ui/src/main_window.cpp` (About dialog)

**Interfaces:**
- Produces: `mr::app::CliAction parseCli(const QStringList& args)` with
  `enum class CliAction { Run, PrintVersion, SmokeTest, Usage }`; `--version` prints
  `Millenium Requester 0.1.0` (from `PROJECT_VERSION`) and exits 0; `--smoke-test` builds the main
  window with a temporary `QSettings` file and temp `AppPaths`, shows it, processes events until it is
  exposed, prints `smoke-test ok <ms> ms`, exits 0 (non-zero on any failure); unknown options print
  usage and exit 2. Works with `QT_QPA_PLATFORM=offscreen`.

- [ ] **Step 1: Write the failing tests:**
  - `Cli.ParsesOptions`: `{}`→Run, `{"--version"}`→PrintVersion, `{"--smoke-test"}`→SmokeTest,
    `{"--nope"}`→Usage.
  - `Perf.MainWindowStartsQuickly`: construct + show + process events < 1000 ms when `NDEBUG`,
    < 3000 ms otherwise.
  - `Perf.IdleWindowHasNoActiveTimers`: after show and 500 ms of idle, no `QTimer` reachable from
    `QApplication::allWidgets()` (and their children) is active, and no `QAbstractAnimation` runs.
  - `Perf.FiftyMegabyteResponseOpens`: a 50 MB JSON body set on the response view returns within
    3 s (Debug) with highlighting off and the UI thread free (a 0 ms single-shot fires within 200 ms
    after it).
  - Check the 1,000-request tree test (`collection_tree_test.cpp`) still asserts 300 ms.
- [ ] **Step 2: Run** → FAIL. Fix what the idle and 50 MB tests expose (stop timers that keep running,
  e.g. a repeating timer without work), not the thresholds.
- [ ] **Step 3: Implement** the CLI; About shows version, `MIT licence`, a `Third-party licences…`
  button opening `THIRD_PARTY_NOTICES.txt` (Task 6 adds it; read it from the app dir; if absent, the button shows `Third-party notices are not included in this build.`).
- [ ] **Step 4: Run** `ctest --preset dev` → PASS;
  `QT_QPA_PLATFORM=offscreen build/dev/src/app/millenium_requester --smoke-test` → `smoke-test ok`.
- [ ] **Step 5: Commit** `app: --version and --smoke-test; performance checks`.

### Task 4: Deferred fixes — credentials, files and lifetimes

Fix each, with the test named. Read the cited code first.

**Files:** as each item says. **Interfaces:** none new beyond what is listed.

- [ ] **Step 1: Write the failing tests, then fix:**
  1. **Long-key JSON export** (`src/openapi/src/export.cpp`): redact credential-looking members
     before the long-key text fallback, so the fallback text is the redacted dump.
     Test `Export.LongKeyBodyIsStillRedacted` (`{"password":"S3CRET","<1,100×k>":1}` → no `S3CRET`).
  2. **Credential names by word, not substring** (`sensitiveName`, shared by export and import):
     split names on non-alphanumerics and camelCase; sensitive when a word is one of `auth`,
     `authorization`, `password`, `passwd`, `pwd`, `secret`, `token`, `key`, `apikey`, `cookie`,
     `session`, `credential`, `credentials`, `signature`, or the name joins `api`+`key`.
     Test `Export.CredentialWordsOnly`: `author`, `keyword`, `tokenizer`, `monkey` kept;
     `password`, `X-Api-Key`, `apiKey`, `client_secret`, `accessToken`, `Authorization` blanked.
  3. **Script files through symlinks** (`src/storage/src/store_scripts.cpp`): refuse like request
     YAML (same message style). Test in `tests/storage/store_test.cpp` (POSIX only).
  4. **Relative wizard paths** (`src/ui/src/import_wizard.cpp`, export dialog): a relative path
     resolves against `QDir::home()`. Test in `tests/ui/openapi_ui_test.cpp`.
  5. **Environment editor drafts** (PR #5 m5): a send or run that edits variables merges per value
     into an open Environment editor instead of discarding its drafts. Test in
     `tests/ui/environment_editor_test.cpp`.
  6. **Pipeline pool lifetime** (PR #5 m6): the pool is owned by the main window (or drained in
     `~MainWindow`) so no worker outlives `QApplication`. Test: closing the window during a running
     pre-request script returns promptly and nothing runs after.
  7. **Closing a tab mid-send** (PR #5): the send's variable edits still apply to the session.
     Test in `tests/ui/environment_send_test.cpp`.
- [ ] **Step 2: Run** `ctest --preset dev` → PASS.
- [ ] **Step 3: Commit** `fix: credential words, symlinked scripts, lifetimes and drafts`.

### Task 5: Deferred fixes — scripting and OpenAPI correctness

- [ ] **Step 1: Write the failing tests, then fix:**
  1. `toEqual` (`src/scripting/src/prelude.cpp`): DataView compares bytes; Set and Map compare by
     deep-equal membership. Tests in `tests/scripting/expect_test.cpp`.
  2. A non-Error rejection (`Promise.reject(42)`, `throw {a:1}`) reports `Uncaught 42` /
     `Uncaught {"a":1}` (JSON.stringify, else `String()`). Test in `script_test.cpp`.
  3. Cancel stops the spec read (final review M4): `LoadLimits` gains
     `const std::atomic<bool>* cancel = nullptr`, checked every 4,096 parse events and between files;
     when set, `loadSpec` returns the error `Cancelled`. The wizard sets it on Cancel/close.
     Tests `Spec.CancelStopsLoading` and the wizard's existing cancel test asserting the worker ends.
  4. Refused oversized examples are remembered per resolved node, so one refused example never
     costs twice. Test `Import.RefusedExampleChargedOnce` (2 distinct 8 MB examples × 100 ops each:
     the import is not cut at 128 MB and gives ≤ 4 warnings).
  5. A mixed-case `_Folder.pre.js` is treated like `_folder.pre.js` on folder delete only on
     case-insensitive file systems; on case-sensitive ones it is a stray file and kept. Test.
- [ ] **Step 2: Run** `ctest --preset dev` → PASS.
- [ ] **Step 3: Commit** `fix: toEqual, rejections, cancellable spec loads, refused examples`.

### Task 6: Packaging, release workflow, macOS CI

**Files:**
- Create: `packaging/linux/millenium-requester.desktop`, `packaging/icons/millenium-requester.svg`
  (an original icon: a stylised envelope with an arrow, flat, 4 colours), `packaging/linux/build-appimage.sh`,
  `packaging/windows/build-zip.ps1`, `packaging/windows/installer.iss`, `THIRD_PARTY_NOTICES.txt`,
  `.github/workflows/release.yml`
- Modify: `CMakeLists.txt` / `src/app/CMakeLists.txt` (`install()` of the binary, LICENSE,
  THIRD_PARTY_NOTICES.txt, desktop file, icon), `CMakePresets.json` (`release` configure/build/test
  presets: `Release`, `MR_WARNINGS_AS_ERRORS=ON`), `.github/workflows/ci.yml` (macOS on)

**Decisions:**
- `THIRD_PARTY_NOTICES.txt`: for Qt 6 (LGPLv3, full LGPL text and "Qt is dynamically linked; you may
  replace the Qt libraries"), KF6 SyntaxHighlighting (MIT), libcurl (curl licence), QuickJS-ng (MIT),
  yaml-cpp (MIT), nlohmann/json (MIT), OpenSSL (Apache-2.0) on Windows; each with its copyright line
  and licence text.
- Linux: built on `ubuntu-22.04` with Qt 6.8 from `jurplel/install-qt-action`, `libcurl4-openssl-dev`,
  `-DMR_FETCH_KSYNTAXHIGHLIGHTING=ON`, preset `release`; `build-appimage.sh <build> <out>` runs
  `cmake --install` into an AppDir, then linuxdeploy with the Qt plugin (pinned release URLs), output
  `Millenium_Requester-<ver>-x86_64.AppImage` and `millenium-requester-<ver>-linux-x86_64.tar.gz`
  (the AppDir contents).
- Windows: `build-zip.ps1 <build> <out>` installs, runs `windeployqt --release --no-translations`,
  copies vcpkg curl/OpenSSL/zlib/nghttp2 DLLs, writes `millenium-requester-<ver>-windows-x64.zip`;
  `installer.iss` (Inno Setup 6, per-user install, Start-menu shortcut, uninstaller) gives
  `millenium-requester-<ver>-windows-x64-setup.exe`. Unsigned.
- `release.yml`: on `push: tags: ['v*']` and `workflow_dispatch` (no publish). Jobs: `check-version`
  (tag `vX.Y.Z` must equal `project(VERSION)`; else fail with `Tag vX does not match project version Y`),
  `linux`, `windows` (build, `ctest --preset release`, package, smoke test, upload artifacts),
  `publish` (tags only: download artifacts, `sha256sum * > SHA256SUMS`, `gh release create "$TAG"
  --title "Millenium Requester $VER" --generate-notes` with all files). Smoke tests run the packaged
  binary with `QT_QPA_PLATFORM=offscreen` and Qt dev paths removed (`env -u QT_PLUGIN_PATH -u
  LD_LIBRARY_PATH` on Linux, the zip extracted to a fresh dir with `PATH` reset to system dirs on
  Windows): `--version` must print the version, `--smoke-test` must print `smoke-test ok`.
- ci.yml: remove the macOS `if: false` (keep `continue-on-error: true`).

- [ ] **Step 1:** Write the files above. Locally: `cmake --preset release && cmake --build --preset
  release && ctest --preset release`, then `packaging/linux/build-appimage.sh build/release out` and
  run the AppImage with `--version` and `--smoke-test` (offscreen). Expected: version line and
  `smoke-test ok`.
- [ ] **Step 2: Commit** `release: packaging scripts and tag-triggered release workflow`.
- [ ] **Step 3 (controller):** push the branch once and run `gh workflow run release.yml --ref
  plan-07-polish-release`; both jobs must pass and upload the four artifacts. Fix and re-run only the
  failing job (`gh run rerun --failed`) where possible.

### Task 7: Docs and backlog

**Files:**
- Create: `docs/skins.md` (manifest fields, limits and warnings from Task 1, where the folder is per
  OS, an example skin), `docs/releasing.md` (bump `project(VERSION)`, tag `vX.Y.Z`, what the workflow
  does, how to check `SHA256SUMS`), `docs/backlog.md`
- Modify: `README.md` (Install: download from Releases, AppImage `chmod +x`, Windows unsigned
  warning; skins; remove done items from "Planned"), `AGENTS.md` (skins row text in `mr_ui`, app
  row: `--version`, `--smoke-test`; packaging paths), `docs/architecture.md`, `src/ui/README.md`,
  `CONTRIBUTING.md` (release preset)

- [ ] **Step 1:** `docs/backlog.md` lists every deferred item from PR #2–#6 descriptions not fixed in
  Tasks 4–5, grouped by module, each as an issue-ready entry: title, scope (files), done-criteria
  (spec §11.1 "issues … describing scope and done-criteria"). Mark small ones `good first issue`.
- [ ] **Step 2:** Roadmap (maintainer, 2026-12-23): README "Planned" lists Plan 8, in this order:
  1. A good manual and in-app help, especially how to use the scripting system.
  2. Autocomplete of the available variables everywhere `{{var}}` can be used.
  3. Sample requests.
  4. GitHub Pages or a wiki documenting the features.
- [ ] **Step 3:** Check every limit and message quoted in the docs against the code (grep).
- [ ] **Step 4: Commit** `docs: skins, releasing, backlog, roadmap`.

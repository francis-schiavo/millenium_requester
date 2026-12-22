# Environments, Variables, Cookies and History Implementation Plan (Plan 4 of 7)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `{{variables}}` become usable end to end (spec §8.2): collection variables, environments with an active one per collection, globals, stored vs current vs secret values (current and secret only in `*.local.yaml`), red highlighting of unresolved names; plus a cookie jar per collection + environment, request history, and a recent-collections menu.

**Architecture:** `mr_core` gains the variable/environment model and a scope builder; `mr_storage` reads/writes `environments/*.yaml`, `*.local.yaml`, globals, cookie jars and history (all Qt-free; app-level files live in directories the UI passes in from `QStandardPaths`); `mr_http` loads/returns cookies through libcurl's cookie engine; `mr_ui` adds the Environment combo/menu, the Environment editor, highlighting, the Cookies dialog, the History dock and Recent Collections. Send and Copy as curl keep sharing `detail::prepareRequest`, now fed real scopes.

**Tech Stack:** C++20, Qt 6 Widgets (+ `QStandardPaths`), yaml-cpp, nlohmann/json, libcurl (`CURLOPT_COOKIELIST`, `CURLINFO_COOKIELIST`), GoogleTest.

**Spec:** `docs/superpowers/specs/2026-12-22-millenium-requester-design.md` (§8.2 variables and environments, §8.4 layout/app-level data/history, §8.1 cookies, §7 menus/status bar/dialogs). Previous plans 1–3 are merged; their PR descriptions (#1–#3) list deferred items — the "Plan 4" ones are in Task 9.

## Global Constraints

- Everything in Plans 1–3's Global Constraints still holds (C++20, Qt 6 ≥ 6.5, Linux + Windows + macOS CI with MSVC `/W4 /WX`, no Qt in core/storage/http, `///` on every public symbol, tests only 127.0.0.1 and temp dirs, `waitFor`/`FIND`, never `QTRY_*`, no `exec()` in tests, UTF-8/UTF-16 path helpers, `git commit -s`).
- Syntax `{{name}}` anywhere: URL, params, headers, body, auth fields. Scopes, highest precedence first: **script-local → environment → collection → global** (script-local is an empty scope until Plan 5).
- Every variable has a **stored value** (git-tracked YAML) and an optional **current value** (local only). Resolution uses the current value when present (an explicitly set empty string counts as present), else the stored value.
- **Secret** variables have no stored value at all; their value lives only in the local file and is masked in the UI.
- Values typed as "current" and values set by scripts go to `*.local.yaml`, never to tracked files: **sending never creates a diff** in the collection.
- Layout: `environments/<slug>.yaml` (tracked), `environments/<slug>.local.yaml` (local), `collection.local.yaml` (local current values of collection variables). New collections already get `.gitignore` with `*.local.yaml`. The root name `environments` is reserved: new folder slugs never take it.
- Each open collection remembers its own active environment (stored in the app's settings, not in the collection); the toolbar combo shows and changes the active environment of the collection that owns the current tab; scratch tabs have no environment (globals only).
- App-level data (globals, history, cookie jars, recent collections) lives in the platform config/data directories (`QStandardPaths::AppConfigLocation` / `AppDataLocation`), never in a collection.
- History: last **500** sent requests by default, response body stored up to **1 MB** per entry, whole history capped at **50 MB**; browsable, re-openable, clearable.
- Cookies: a jar per collection + environment (scratch tabs: one shared "no collection" jar), viewable and clearable.
- Unresolved variables are highlighted in red (`#c00000`) in the URL field and the body editor; resolved ones in navy (`#000080`); the tooltip names the value's scope and shows the value (secrets as `••••••`).
- Format stays `version: 1`; every new key optional; files rewritten only when their meaning changes; the app never deletes or overwrites a file it did not write.

## Review Focus

1. **The same name in several scopes, with current values set to `""`, unset, or only in the local file of a deleted variable** → precedence is exactly env → collection → global, `""` current wins over stored, orphan local values are kept but unused. Pinned in Task 1 (`PrecedenceAndCurrentValues`, `EmptyCurrentValueWins`) and Task 2 (`OrphanLocalValuesAreKept`).
2. **A secret variable with no local value on this machine** (fresh clone) → Send refuses with `Secret variable "token" has no value on this machine; set its current value in Environment › Manage Environments` and sends nothing. Pinned in Task 4 (`SecretWithoutValueStopsSend`).
3. **Setting current values, switching environments and sending many times** → `git status` stays clean: tracked files are byte-identical. Pinned in Task 3 (`CurrentValuesNeverTouchTrackedFiles`).
4. **A broken or hand-edited `environments/x.yaml` or `*.local.yaml`** (bad YAML, unknown keys, a `value:` on a secret) → the file is kept and reported, other environments keep working, a secret's tracked value is never read or shown. Pinned in Task 2 (`BrokenEnvironmentFileIsKeptAndReported`, `SecretStoredValueIsIgnored`).
5. **The active environment renamed/deleted (in the app or by `git pull`) while a request is in flight or a tab is open** → the in-flight request uses the scopes captured at send time; the combo falls back to "No environment" with a status message; nothing crashes. Pinned in Task 3 (`ActiveEnvironmentDeletedOnDisk`) and Task 4 (`InFlightRequestKeepsItsScopes`).

---

## File Structure

```
src/core/include/mr/core/environment.h  src/core/src/environment.cpp   # Variable, Environment, LocalValues, buildScopes, placeholders
src/core/include/mr/core/cookies.h                                     # Cookie
src/core/include/mr/core/history.h                                     # HistoryEntry
src/storage/src/format_env.cpp          (+ format_internal.h)          # environment, local, globals YAML
src/storage/include/mr/storage/app_data.h src/storage/src/app_data.cpp # globals, cookie jars, history files
src/http/src/cookies.cpp                                               # cookie engine glue
src/ui/src/collection_session_env.cpp                                  # environments/local values in the session
src/ui/include/mr/ui/app_paths.h        src/ui/src/app_paths.cpp
src/ui/include/mr/ui/environment_editor.h src/ui/src/environment_editor.cpp
src/ui/src/variable_highlight.cpp (+ private header)
src/ui/include/mr/ui/cookies_dialog.h   src/ui/src/cookies_dialog.cpp
src/ui/include/mr/ui/history_dock.h     src/ui/src/history_dock.cpp  src/ui/src/history_store.cpp
```

---

### Task 1: Variable model and scope building (core)

**Files:** Create `src/core/include/mr/core/environment.h`, `src/core/src/environment.cpp`; modify `collection.h` (`Collection` gains `std::vector<Variable> variables; std::vector<Environment> environments;`), `variables.h/.cpp` (placeholder scanning); tests `tests/core/environment_test.cpp`.

**Interfaces (produces, `mr::core`):**
- `struct Variable { std::string name; std::string value; bool secret = false; bool operator==(const Variable&) const = default; };` — `value` is the stored value, always empty when `secret`.
- `struct Environment { std::string slug; std::string name; std::vector<Variable> variables; bool operator==(const Environment&) const = default; };`
- `using LocalValues = std::map<std::string, std::string, std::less<>>;` — current values by name (present = set).
- `struct LocalState { LocalValues collection; std::map<std::string, LocalValues, std::less<>> environments; bool operator==(const LocalState&) const = default; };` — keyed by environment slug.
- `struct Globals { std::vector<Variable> variables; LocalValues current; };` (globals are app-level; stored and current both live outside any collection).
- `VariableScopes buildScopes(const Collection& c, const std::string* activeEnvSlug, const LocalState& local, const Globals& globals, VariableMap scriptLocal = {});` — pushes, highest first: scriptLocal, environment, collection, globals; each scope maps name → current if present, else stored; secret without current → absent from the scope.
- `std::vector<std::string> missingSecrets(const Collection& c, const std::string* activeEnvSlug, const LocalState& local, const Globals& globals, const std::vector<std::string>& unresolved);` — the unresolved names that are declared secret in some scope with no current value.
- `struct Placeholder { std::size_t begin; std::size_t end; std::string name; };` (byte offsets of `{{…}}` including braces) and `std::vector<Placeholder> findPlaceholders(std::string_view text);` — same parsing rules as `resolveVariables` (Plan 3: `{{}}` → name `""`, spaces trimmed, `{{{x}}}` → `x` with outer braces outside the span).
- `struct VariableSource { std::string value; std::string scope; bool secret; };` and `std::optional<VariableSource> describeVariable(std::string_view name, …same args as buildScopes)` — `scope` is `"Environment: <name>"`, `"Collection"`, `"Globals"`.

- [ ] **Step 1: Write the failing tests**
  - `PrecedenceAndCurrentValues`: `x` defined in globals (`g`), collection (`c`), env (`e`) → `e`; remove from env → `c`; collection current `cc` → `cc`; no active env → collection's.
  - `EmptyCurrentValueWins`: stored `abc`, current `""` → `""`.
  - `SecretWithoutCurrentIsAbsent` and `missingSecrets` returns `["token"]` for unresolved `token` declared secret; a non-secret unresolved name is not returned.
  - `ScriptLocalScopeIsHighest`.
  - `FindPlaceholdersMatchesResolver`: for `a{{x}}b{{ y }}{{}}{{{z}}}` → names `x`,`y`,`""`,`z` with the exact spans; and for every input in Plan 3's variable tests, the names found equal `resolveVariables(...).unresolved` when scopes are empty.
  - `DescribeVariableNamesScope`.
- [ ] **Step 2–4:** run (fail) → implement → run `ctest --preset dev -R Environment` (pass, plus all core tests).
- [ ] **Step 5: Commit** `git commit -s -m "core: variables, environments, local values and scope building"`

---

### Task 2: Environment, local and app-level files (storage)

**Files:** Create `src/storage/src/format_env.cpp`, `src/storage/include/mr/storage/app_data.h`, `src/storage/src/app_data.cpp`; modify `format_*.cpp` (collection.yaml `variables:`), `store.cpp/.h` (load/save environments and local files with the collection; reserve `environments`), `docs/file-format.md`; tests `tests/storage/environment_store_test.cpp`, `tests/storage/app_data_test.cpp`.

**Interfaces (produces, `mr::storage`):**
- YAML: `collection.yaml` `variables: [{name, value, secret}]` (omitted when empty; `value` omitted when secret or empty). `environments/<slug>.yaml`: `version: 1`, `name`, `variables` (same shape). `collection.local.yaml` and `environments/<slug>.local.yaml`: `version: 1`, `values: {<name>: <current>}` (a map, emitted sorted by name).
- `LoadResult` gains `core::LocalState local;` and loaded `Collection::environments`/`variables`; environment files are `environments/*.yaml` excluding `folder.yaml`, `*.request.yaml`, `*.local.yaml` (a legacy user folder named `environments` with `folder.yaml` still loads as a folder). Env slug = file stem; display order = sorted by name (case-insensitive).
- `SaveResult saveLocal(const std::filesystem::path& dir, const core::LocalState& local);` — writes only local files whose meaning changed; never writes a local file for an environment that has no values and no file.
- `namesInUse(root)` always contains `environments`; new environment slugs avoid names in use in `environments/` (including `.local.yaml` stems).
- `app_data.h`: `core::Globals loadGlobals(const std::filesystem::path& file, std::string& error); bool saveGlobals(const std::filesystem::path& file, const core::Globals&, std::string& error);` (`globals.yaml`: `version: 1`, `variables`, `values`); cookie jars and history are added by Tasks 7 and 8 to this header.
- A secret variable's `value:` in a tracked file is ignored on read (and dropped on the next rewrite) and reported once: `"<file>: secret variable \"<name>\" has a value in a tracked file; it was ignored"`.

- [ ] **Step 1: Write the failing tests**
  - `CollectionVariablesRoundTrip`, `EnvironmentFilesRoundTrip`, `LocalFilesRoundTrip` (values sorted, `""` kept).
  - `OrphanLocalValuesAreKept`: local file has `old: 1` for a variable no longer declared → after load + saveLocal with an unrelated change, `old: 1` is still in the file.
  - `BrokenEnvironmentFileIsKeptAndReported`: `environments/bad.yaml` with invalid YAML → `LoadResult.unreadable` lists it, other environments load, saving the collection leaves its bytes unchanged.
  - `SecretStoredValueIsIgnored` (and the warning text above).
  - `EnvironmentsNameIsReserved`: `addFolder(root, "Environments")` gets slug `environments-2`; `LegacyEnvironmentsFolderStillLoads`.
  - `OldCollectionsLoadUnchanged` (Plan 3 collection without variables → identical model, no rewrite on save).
  - `GlobalsRoundTrip`, `MissingGlobalsFileIsEmpty`.
- [ ] **Step 2–4:** run (fail) → implement → run `ctest --preset dev -R "Store|Format|Environment|AppData"` (pass).
- [ ] **Step 5: Commit** `git commit -s -m "storage: environments, local values and globals files"`

---

### Task 3: Environments in the collection session

**Files:** Create `src/ui/src/collection_session_env.cpp`; modify `collection_session.h/.cpp` (keep each file under ~450 lines), `app_state.h/.cpp`; tests `tests/ui/session_environment_test.cpp`.

**Interfaces (produces, `mr::ui::CollectionSession`):**
- `const core::LocalState& localState() const;` `std::optional<std::string> activeEnvironment() const;` `bool setActiveEnvironment(std::optional<std::string> slug);` (unknown slug → false).
- `bool setCurrentValue(const std::optional<std::string>& envSlug, const std::string& name, std::optional<std::string> value);` — `nullopt` value = clear (back to stored); saved to the local file at once (debounce not needed; small file).
- `std::optional<std::string> addEnvironment(const std::string& name);` (returns slug), `bool renameEnvironment(slug, name)` (renames the file and its `.local.yaml` stem only if the slug changes; display-name-only rename rewrites `name:`), `std::optional<std::string> duplicateEnvironment(slug)`, `bool removeEnvironment(slug)` (deletes `<slug>.yaml` and `<slug>.local.yaml` only — files the app manages), `bool updateEnvironmentVariables(slug, std::vector<core::Variable>)`, `bool updateCollectionVariables(std::vector<core::Variable>)` — all re-read disk first, save immediately, roll back on failure (Plan 3 rule), emit `environmentsChanged()`.
- Signal `void environmentsChanged();` (list, active, variables or local values changed — from the app or disk).
- `AppState` gains `QString activeEnvironment(const QString& collectionKey) const; void setActiveEnvironment(const QString& collectionKey, const QString& slug);` (QSettings group `environments/active`, key = canonical collection dir).
- The session watches `environments/` and the local files like the rest; an external change merges and emits `environmentsChanged`.

- [ ] **Step 1: Write the failing tests**
  - `CurrentValuesNeverTouchTrackedFiles`: record bytes of every non-`.local.yaml` file; set current values, switch environments 5 times, clear values → every tracked file byte-identical; `collection.local.yaml` and `environments/dev.local.yaml` hold the values.
  - `AddRenameDuplicateRemoveEnvironment` (files on disk follow; remove keeps a stray `environments/notes.txt`).
  - `ActiveEnvironmentDeletedOnDisk`: active `dev`, delete `environments/dev.yaml` externally → `activeEnvironment()` becomes empty, `environmentsChanged` emitted, `problem("Environment \"Dev\" no longer exists; using no environment")`.
  - `ExternalEnvironmentEditIsMerged`.
  - `ActiveEnvironmentIsRemembered` (AppState round trip, restored on reopen).
  - `FailedEnvironmentSaveRollsBack`.
- [ ] **Step 2–4:** run (fail) → implement → run `--repeat until-fail:3` (pass).
- [ ] **Step 5: Commit** `git commit -s -m "ui: environments and local values in the collection session"`

---

### Task 4: Real scopes for Send and Copy as curl; Environment combo, menu and status bar

**Files:** Create `src/ui/include/mr/ui/app_paths.h`, `src/ui/src/app_paths.cpp`; modify `send_prepare.h/.cpp`, `collection_wiring.cpp`, `request_controller.*`, `main_window.cpp`; tests `tests/ui/environment_send_test.cpp`.

**Interfaces:**
- `struct AppPaths { std::filesystem::path configDir; std::filesystem::path dataDir; static AppPaths standard(); };` — from `QStandardPaths::AppConfigLocation`/`AppDataLocation`, created on first use; tests pass temp dirs. `MainWindow` takes an `AppPaths` (constructor overload; the default uses `standard()`).
- `SendContext` gains `core::VariableScopes scopes;` and `std::vector<std::string> secretNames` (declared secrets without a value); the provider builds them with `buildScopes` from the session's model + local state + active environment + globals (scratch tabs: globals only). Scopes are captured when Send is pressed; later changes don't affect the in-flight request.
- `prepareRequest` refuses before sending when an unresolved name is a missing secret: error text `Secret variable "<name>" has no value on this machine; set its current value in Environment › Manage Environments` (several: comma-joined names, plural wording `Secret variables "a", "b" have no value…`); other unresolved names keep Plan 1's `Unresolved variable: a, b`. Copy as curl keeps copying with placeholders (Plan 3 rule).
- Toolbar: right-aligned `Environment:` label + combo (`environmentCombo`): first item `No environment`, then the active collection's environments by name; disabled for scratch tabs; follows the current tab's collection; changing it calls `setActiveEnvironment` and persists via `AppState`.
- Environment menu: `&Manage Environments…` (`Ctrl+E`), `&Globals…`, separator, one checkable item per environment of the current collection (mirrors the combo).
- Status bar section `statusEnvironment`: `Env: <name>` or `Env: none`.

- [ ] **Step 1: Write the failing tests**
  - `SendUsesActiveEnvironment` (TestServer: URL `{{base}}/x`, env `dev` base = server URL → request arrives; switch to `prod` with another value → arrives there).
  - `SecretWithoutValueStopsSend` (exact text; server saw nothing).
  - `GlobalsResolveInScratchTabs`.
  - `InFlightRequestKeepsItsScopes`: server delays 300 ms; send with env `dev`, switch to `prod` immediately → the request that arrives used `dev`'s value.
  - `ComboFollowsCurrentTabsCollection` (two collections with different active environments; switching tabs switches the combo; scratch tab → disabled).
  - `CopyAsCurlUsesEnvironmentValues`.
- [ ] **Step 2–4:** run (fail) → implement → run `--repeat until-fail:3` (pass).
- [ ] **Step 5: Commit** `git commit -s -m "ui: environment combo and menu; send with real variable scopes"`

---

### Task 5: Environment editor and Globals dialog

**Files:** Create `src/ui/include/mr/ui/environment_editor.h`, `src/ui/src/environment_editor.cpp` (split the variable table widget into `variable_table.cpp` if over ~450 lines); modify `main_window.cpp` (menu actions open it); tests `tests/ui/environment_editor_test.cpp`.

**Interfaces:**
- `class EnvironmentEditor : public QDialog` — left: list `environmentList` with `Collection variables` first, then environments; buttons `&New…`, `&Rename…`, `D&uplicate`, `&Delete`. Right: `VariableTable` with columns `Name`, `Stored value`, `Current value`, `Secret` (checkbox), always one empty trailing row. Secret rows: stored cell disabled and empty, current cell masked (`••••••`) unless `Show values` (`showSecrets` checkbox) is ticked. Buttons `OK`, `Cancel`, `Apply`.
- `bool apply();` (tests call it directly) writes declarations (names, stored values, secret flags) via `updateEnvironmentVariables`/`updateCollectionVariables` and current values via `setCurrentValue`; returns false and keeps the dialog open on failure.
- Marking a variable secret moves its stored value into its current value (never loses the value, never leaves it in the tracked file); un-marking leaves stored empty.
- An empty current cell means "not set"; a context-menu action `Set current value to empty` stores `""`; `Reset current value` clears it. Current values set differently from stored are shown in bold.
- `GlobalsDialog` reuses `VariableTable` for globals, saving through `saveGlobals` to `<configDir>/globals.yaml`.

- [ ] **Step 1: Write the failing tests**
  - `EditingStoredAndCurrentWritesTheRightFiles` (stored → `environments/dev.yaml`; current → `dev.local.yaml`; tracked file has no current value).
  - `MarkingSecretMovesValueToLocal` (and the tracked file no longer contains the value text anywhere).
  - `SecretValuesAreMaskedUntilShown`.
  - `EmptyCurrentVersusUnset` (both reachable, round trip).
  - `NewRenameDuplicateDeleteFromEditor`.
  - `GlobalsDialogSaves`.
- [ ] **Step 2–4:** run (fail) → implement → run `--repeat until-fail:3` (pass).
- [ ] **Step 5: Commit** `git commit -s -m "ui: environment editor and globals dialog"`

---

### Task 6: Variable highlighting in the URL field and body editor

**Files:** Create `src/ui/src/variable_highlight.cpp` (+ private header); modify `request_editor.cpp`, `code_editor.*`, `body_tab.cpp`; tests `tests/ui/variable_highlight_test.cpp`.

**Interfaces:**
- `class VariableLookup` (private) — wraps the editor's current `SendContext` data: `std::optional<core::VariableSource> find(std::string_view name) const`. The editor refreshes it on `environmentsChanged`, tab activation and combo changes (no `edited` emitted).
- URL field: `findPlaceholders` spans formatted via `QLineEdit` input-method formats (`QInputMethodEvent::Attribute` `TextFormat`) — resolved navy `#000080`, unresolved red `#c00000` and underlined. Body editor (`CodeEditor`): the same through `QTextEdit::ExtraSelection`s, recomputed at most every 150 ms while typing and only for bodies ≤ 2 MB (`kMaxPrettyPrintBytes`).
- Tooltip over a placeholder (URL and body): `base = https://dev.example (Environment: Dev)`, secrets `token = •••••• (Environment: Dev, secret)`, unknown `missing: not defined`.

- [ ] **Step 1: Write the failing tests**
  - `UrlPlaceholdersAreColouredByResolution` (inspect the line edit's formats: span offsets and colours).
  - `BodyPlaceholdersAreColoured` (extra selections).
  - `HighlightFollowsEnvironmentSwitch` (switching env turns a red span navy; no `edited`).
  - `TooltipShowsScopeAndMasksSecrets` (call the tooltip text function directly).
  - `LargeBodyIsNotScanned` (3 MB body → no extra selections).
- [ ] **Step 2–4:** run (fail) → implement → run `--repeat until-fail:3` (pass).
- [ ] **Step 5: Commit** `git commit -s -m "ui: highlight resolved and unresolved variables"`

---

### Task 7: Cookie jars

**Files:** Create `src/core/include/mr/core/cookies.h`, `src/http/src/cookies.cpp`; modify `client.h/.cpp` (send takes/returns cookies), `app_data.h/.cpp` (jar files), `request_controller.*`, `collection_wiring.cpp`; create `src/ui/include/mr/ui/cookies_dialog.h`, `src/ui/src/cookies_dialog.cpp`; tests `tests/http/cookies_test.cpp`, `tests/storage/app_data_test.cpp`, `tests/ui/cookies_dialog_test.cpp`.

**Interfaces:**
- `struct Cookie { std::string domain; bool includeSubdomains; std::string path; bool secure; std::int64_t expires; std::string name; std::string value; bool httpOnly = false; bool operator==(const Cookie&) const = default; };` (`expires` 0 = session cookie).
- `SendOptions` gains `std::vector<core::Cookie> cookies;` (sent in via `CURLOPT_COOKIELIST` Netscape lines after enabling the engine with `CURLOPT_COOKIEFILE ""`); `SendResult` gains `std::vector<core::Cookie> cookies;` (read back with `CURLINFO_COOKIELIST`, the full jar after the transfer, including redirects).
- Jar files: `<dataDir>/cookies/<key>.json` where key = the FNV-1a 64-bit hash (16 lowercase hex chars) of the canonical collection dir + `"\n"` + env slug (or `"-"`); JSON `{version:1, collection, environment, cookies:[…]}`. `std::vector<core::Cookie> loadCookieJar(path, std::string& error); bool saveCookieJar(path, …)`. Session cookies are kept in memory only (never written).
- `CookieJars` (UI, owned by MainWindow): `jarFor(collectionKey, envSlug)`, merged with the send result on the UI thread when the response arrives; saved 1 s after the last change.
- Tools menu `&Cookies…` opens `CookiesDialog` for the current tab's collection + environment: table `Domain`, `Path`, `Name`, `Value`, `Expires` (`Session` for 0), `Secure`; buttons `&Delete`, `Clear &All`, `Close`.

- [ ] **Step 1: Write the failing tests**
  - http: `ServerCookieIsReturned` (Set-Cookie on `/login`), `JarCookieIsSent` (server sees `Cookie: a=1`), `RedirectCookiesAreKept`.
  - storage: `CookieJarRoundTrip`, `SessionCookiesAreNotWritten`.
  - ui: `CookiesArePerEnvironment` (login under `dev` → cookie visible for dev, absent for prod, sent only under dev), `ClearAllEmptiesTheJarFile`, `CookiesSurviveRestart`.
- [ ] **Step 2–4:** run (fail) → implement → run (pass).
- [ ] **Step 5: Commit** `git commit -s -m "cookies: a jar per collection and environment, cookies dialog"`

---

### Task 8: History

**Files:** Create `src/core/include/mr/core/history.h`; extend `app_data.h/.cpp`; create `src/ui/include/mr/ui/history_dock.h`, `src/ui/src/history_dock.cpp`, `src/ui/src/history_store.cpp`; modify `request_controller.*`, `main_window.cpp`, `request_tabs.*` (open from history); tests `tests/storage/history_test.cpp`, `tests/ui/history_dock_test.cpp`.

**Interfaces:**
- `struct HistoryEntry { std::int64_t sentAtMs; std::string collectionDir; std::vector<std::string> itemPath; std::string environment; core::Request request; std::optional<core::Response> response; std::string error; bool bodyTruncated = false; };` — `request` is the request as typed (before variables are resolved, so no resolved secrets are stored); `response.body` cut to 1 MB with `bodyTruncated`.
- Storage: `<dataDir>/history/history.jsonl`, one JSON object per line, newest last. `bool appendHistory(dir, const HistoryEntry&, const HistoryLimits&, std::string& error)`, `std::vector<HistoryEntry> loadHistory(dir, std::string& error)` (skips and counts unreadable lines), `bool clearHistory(dir, …)`. `struct HistoryLimits { std::size_t maxEntries = 500; std::size_t maxBodyBytes = 1'000'000; std::size_t maxFileBytes = 50'000'000; };` — when over a limit, the file is rewritten atomically keeping the newest entries.
- `HistoryStore` (UI) appends on a single background `QThreadPool` (max 1 thread) so writes never block the UI and stay ordered; signal `entryAdded`.
- View menu `&History` toggles a dock (`historyDock`, right side by default): list rows `HH:MM:SS  GET  200  https://…/pets` (errors show `—` and the error), filter box, `Clear History` button (asks nothing; status `History cleared`). Double-click opens a new scratch tab titled `<METHOD> <name or URL> (history)` with the request and the stored response shown.

- [ ] **Step 1: Write the failing tests**
  - storage: `AppendAndLoadInOrder`, `MaxEntriesTrimsOldest` (limit 3, append 5 → newest 3), `LargeBodyIsCut`, `FileCapTrims`, `CorruptLineIsSkipped`, `ClearEmptiesHistory`.
  - ui: `SendAddsHistoryEntry` (TestServer), `HistoryStoresTypedNotResolvedRequest` (URL `{{base}}/x` stored with the placeholder; the secret value never appears in `history.jsonl`), `DoubleClickReopensWithResponse`, `ClearHistoryEmptiesDock`.
- [ ] **Step 2–4:** run (fail) → implement → run `--repeat until-fail:3` (pass).
- [ ] **Step 5: Commit** `git commit -s -m "history: record sent requests, history dock"`

---

### Task 9: Recent collections, Plan 3 leftovers and docs

**Files:** Modify `main_window.cpp`, `app_state.*`, `collection_tree_menu.cpp`, `src/storage/src/format_fields.cpp`, `src/ui/src/auth_tab.cpp`, `properties_dialog.cpp`, docs; tests in `tests/ui/app_state_test.cpp`, `tests/ui/main_window_test.cpp`, `tests/storage/format_test.cpp`, `tests/ui/auth_options_test.cpp`.

- [ ] **Step 1: Tests and fixes**
  - File › `Recent Collections` submenu: last 10 opened (newest first, deduped by canonical dir); entries whose folder is missing are shown disabled with ` (not found)`; `Clear Recent List` at the bottom. Collections remembered as open but missing at start (Plan 3) are listed there and can be removed with `Forget Missing Collections`. Tests `RecentListOrderAndCap`, `MissingCollectionCanBeForgotten`.
  - Storage: `auth.in` is validated only when `kind: apikey` (a stray `in:` on other kinds is ignored). Test `StrayInIsIgnoredForOtherKinds`.
  - Properties dialog: choosing `No auth` explicitly over a hand-edited `inherit` writes `none` (track "user touched the combo", not value equality). Test `ExplicitNoAuthOverInheritIsWritten`.
  - Docs: README "What works" (environments, variables, cookies, history), `docs/file-format.md` (variables, environments, local files, secrets — replace the "from Plan 4" notes with real instructions; recommend secret variables for tokens), `docs/architecture.md` (scopes, local files, app data dirs, cookie jars, history), module READMEs, AGENTS.md rules (local values never in tracked files; app-level data dirs). Re-render `docs/images/main-window.png` with an active environment in the combo and a `{{base}}` URL highlighted (throwaway program in the scratchpad; look at the PNG before committing).
- [ ] **Step 2: Verify** `ctest --preset dev`, `ctest --preset ci`, clang-format, clang-tidy.
- [ ] **Step 3: Commit** `git commit -s -m "ui: recent collections; plan 3 leftovers; docs for environments"`

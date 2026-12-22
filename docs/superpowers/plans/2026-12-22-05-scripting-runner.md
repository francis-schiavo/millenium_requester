# JavaScript Scripting and Run Folder Implementation Plan (Plan 5 of 7)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Pre-request scripts and tests in JavaScript at collection, folder and request level (spec §8.3), with the `req`/`res`/`env`/`test`/`expect` API, a sandbox with time and memory limits, Test Results and Console tabs, a Preferences dialog for the limits, and Run Folder / Run Collection with a results list (spec §8.4).

**Architecture:** A new Qt-free module `mr_scripting` embeds QuickJS-ng: one fresh runtime + context per script run, an interrupt handler for the wall-time limit and cancel, a memory limit, and the API built from C++ functions plus a small embedded JavaScript prelude (`test`, `expect`). `mr_core` gains a scope snapshot that scripts read and edit. `mr_storage` reads and writes folder and collection scripts. In `mr_ui`, one send pipeline (pre-request scripts → `detail::prepareRequest` → `http::send` → tests) runs on a worker thread for both the request editor and the runner; script edits to variables are applied on the UI thread afterwards.

**Tech Stack:** C++20, QuickJS-ng **v0.18.0** (MIT, FetchContent, library only, no `quickjs-libc`), Qt 6 Widgets, KSyntaxHighlighting (`JavaScript`), GoogleTest.

**Spec:** `docs/superpowers/specs/2026-12-22-millenium-requester-design.md` (§8.3 scripting, §8.4 layout and Run, §7 request/response tabs, Preferences, §4 anti-goals, §9 threading, §10 `scripting` module, §11.1 `docs/scripting-api.md`). Plans 1–4 are merged; their PR descriptions list deferred items: the "Plan 5" ones from PR #4 are Task 9 (PR #2's "Plan 5" item was written under the old numbering and belongs to Plan 6, OpenAPI).

## Global Constraints

- Everything in Plans 1–4's Global Constraints still holds (C++20, Qt 6 ≥ 6.5, Linux + Windows CI with MSVC `/W4 /WX` (macOS job off until Plan 7), no Qt in core/storage/http/**scripting**, `///` on every public symbol, tests only 127.0.0.1 and temp dirs, `waitFor`/`FIND`, never `QTRY_*`, no `exec()` in tests, `git commit -s`, clang-tidy `--warnings-as-errors='*'` on all of `src/`).
- Engine: **QuickJS-ng**, embedded. **Each script run gets a fresh context** (and runtime). No `quickjs-libc`: no `std`/`os` modules, no module loader, no `setTimeout`.
- Hooks: pre-request script and tests (post-response) at **collection, folder and request** level. Run order for both hooks: **collection → folder(s), outermost first → request**.
- API (our own; no Postman compatibility): `req` (method, url, headers get/set/remove, body get/set; writable in pre-request, read-only in tests), `res` (status, headers, body text, `json()`, timings; tests only), `env`/`collection`/`globals` (`get`, `set`, `unset`), `vars` (script-local, same methods), `test(name, fn)`, `expect(value)` with `toBe`, `toEqual`, `toContain`, `toMatch`, `toBeTruthy`, …, `console.log/info/warn/error` → Console tab, `crypto` (hashes, HMAC, `randomUUID`), `base64`, `Date`.
- Sandbox: **no file system, no network, no process access**. Default limits **5 s wall time and 64 MB memory per script**, configurable in Preferences.
- **Scripts never run on import**, on open, or for Copy as curl; they run only when the user sends a request or runs a folder/collection.
- Values set by scripts (`env.set`, `collection.set`, `globals.set`) are current values: they go to `*.local.yaml` (globals: `globals.yaml`), never to tracked files.
- "Run" uses the collection's active environment and the cookie jar of that collection + environment.
- Script execution is off the UI thread; the UI never blocks.
- Response tabs: Response, Headers (n), **Test Results (passed/total)**, **Console**. Request tabs gain **Pre-request Script** and **Tests**.
- `docs/scripting-api.md` is the `req`/`res`/`env` reference users and contributors share.

## Review Focus

1. **A script that never ends, allocates without bound or recurses deeply** (`while(true){}`, `let a=[];for(;;)a.push('x'.repeat(1e6))`, `function f(){f()} f()`) → the run stops with a clear message (`Script stopped after 5 s (limit in Tools › Preferences)`, `Script ran out of memory (64 MB limit)`, `InternalError: stack overflow`), the UI stays responsive, the app does not crash, also on Windows (1 MB default thread stack). Pinned in Task 2 (`WallTimeLimitStops`, `MemoryLimitStops`, `DeepRecursionIsAnError`) and Task 6 (`RunawayScriptKeepsUiResponsive`).
2. **A collection received from someone else** → its scripts cannot reach files, the network or processes, and nothing runs when it is opened, edited, copied as curl or imported. Pinned in Task 2 (`SandboxHasNoHostAccess`) and Task 6 (`OpeningAndCopyAsCurlRunNoScripts`).
3. **Tests over a large, binary or non-JSON response** (50 MB body, PNG, invalid UTF-8, `res.json()` on HTML) → a clear test failure or script error, never a crash; invalid UTF-8 shows as U+FFFD. Pinned in Task 3 (`ResponseBodyEdgeCases`).
4. **`env.set` with no active environment, on a secret, or for a name no scope declares; many runs in a row** → defined behaviour (below), values only in local files, `git status` clean after a run. Pinned in Task 1 (`LocalOnlyValuesResolve`), Task 3 (`EnvSetWithoutEnvironmentThrows`) and Task 8 (`RunNeverTouchesTrackedFiles`).
5. **Cancel during a long script or in the middle of a run** → stops within 100 ms of the next interrupt check, the request is not sent (pre-request) or its results are marked cancelled, remaining run items are "Not run", variable edits from requests that finished are kept. Pinned in Task 2 (`CancelStopsScript`) and Task 8 (`StopMarksRestNotRun`).

---

## File Structure

```
cmake/Dependencies.cmake                                    # + quickjs-ng v0.18.0 (library only)
src/core/include/mr/core/environment.h  src/core/src/environment.cpp   # + ScopeValues, VariableEdit, local-only values
src/scripting/                                              # new module mr_scripting (no Qt)
  include/mr/scripting/script.h         src/script.cpp      # runScript, ScriptLimits, ScriptOutcome, console, errors
  include/mr/scripting/api.h            src/api_req_res.cpp src/api_vars.cpp
  src/prelude.js (embedded as a C++ raw string, prelude.cpp)  # test(), expect()
  include/mr/scripting/digest.h         src/digest.cpp      # MD5, SHA-1, SHA-256, SHA-512, HMAC, base64
src/storage/src/store.cpp (+ store_scripts.cpp)             # _folder.*.js, _collection.*.js
src/ui/src/send_pipeline.h  src/ui/src/send_pipeline.cpp    # worker pipeline shared by editor and runner
src/ui/include/mr/ui/preferences_dialog.h  src/ui/src/preferences_dialog.cpp
src/ui/src/test_results_view.cpp  src/ui/src/console_view.cpp
src/ui/include/mr/ui/runner_window.h  src/ui/src/runner_window.cpp  src/ui/src/run_plan.cpp
docs/scripting-api.md
```

---

### Task 1: Scope snapshot and variable edits (core)

**Files:** modify `src/core/include/mr/core/environment.h`, `src/core/src/environment.cpp`; tests `tests/core/environment_test.cpp`.

**Interfaces (produces, `mr::core`):**
- `struct ScopeValues { VariableMap globals; VariableMap collection; std::optional<VariableMap> environment; VariableMap local; };` — effective values per scope (current if present, else stored; a secret without current is absent); `environment` empty when no environment is active; `local` is script-local (`vars`).
- `ScopeValues scopeValues(const Collection& c, const std::string* activeEnvSlug, const LocalState& local, const Globals& globals);`
- `VariableScopes toScopes(const ScopeValues& values);` — pushes globals, collection, environment, local (last wins). `buildScopes(...)` becomes `toScopes(scopeValues(...))` with `scriptLocal` as `local`.
- `enum class EditScope : std::uint8_t { Environment, Collection, Globals };` and `struct VariableEdit { EditScope scope; std::string name; std::optional<std::string> value; bool operator==(const VariableEdit&) const = default; };` (`nullopt` = unset the current value).
- `void applyEdit(ScopeValues& values, const VariableEdit& edit, const Collection& c, const std::string* activeEnvSlug, const LocalState& local, const Globals& globals);` — set: the scope now has `value`; unset: the scope falls back to the stored value (or absent for a secret / undeclared name).
- **Ruling (changes a Plan 4 rule):** a current value in a local file for a name the scope does not declare (set by a script, or left by a variable deleted outside the app) **is used** for resolution, as a local-only variable. `scopeViews` is the single place that decides, so `buildScopes`, `missingSecrets`, `describeVariable` and highlighting agree. `describeVariable` reports scope `"Environment: Dev (local only)"` / `"Collection (local only)"` / `"Globals (local only)"` for such values.

- [ ] **Step 1: Write the failing tests** — `ScopeValuesMatchBuildScopes` (same lookups as `buildScopes` for a fixture with all four scopes, secrets and `""` current values); `LocalOnlyValuesResolve` (`collection.local.yaml`-style current `x=1` with no declaration → `x` resolves to `1`, `describeVariable` says `Collection (local only)`); `ApplyEditSetAndUnset` (set env `token=a` → lookup `a`; unset → stored `s`; unset a secret → absent); update Plan 4's `OrphanLocalValuesAreKept` to expect the orphan to resolve.
- [ ] **Step 2: Run** `ctest --preset dev -R Environment` — expect the new tests to fail to compile/fail.
- [ ] **Step 3: Implement** in `environment.cpp`; `scopeViews` adds undeclared current values after declared ones.
- [ ] **Step 4: Run** `ctest --preset dev` — all pass.
- [ ] **Step 5: Commit** `core: scope snapshot, variable edits, local-only values`.

### Task 2: Scripting module and sandbox (QuickJS-ng)

**Files:** `cmake/Dependencies.cmake` (FetchContent `quickjs-ng`, `GIT_TAG v0.18.0`, library target only: no `qjs` executable, no libc; our warning flags never applied to it); create `src/scripting/` (CMake target `mr_scripting`, links `mr_core` + QuickJS-ng, `README.md`), `include/mr/scripting/script.h`, `src/script.cpp`; tests `tests/scripting/script_test.cpp` (new `mr_scripting_tests`, `DISCOVERY_TIMEOUT 60`).

**Interfaces (produces, `mr::scripting`):**
- `struct ScriptLimits { std::chrono::milliseconds wallTime{5000}; std::size_t memoryBytes = 64U * 1024U * 1024U; };`
- `enum class LogLevel : std::uint8_t { Log, Info, Warn, Error };` `struct ConsoleLine { LogLevel level; std::string text; std::string origin; };`
- `struct ScriptError { std::string origin; std::string message; int line = 0; };` — `message` like `ReferenceError: x is not defined`; `line` from the stack (0 if unknown).
- `struct ScriptSource { std::string origin; std::string fileName; std::string code; };` — `origin` is what the UI shows (`Collection pre-request`, `Folder "Pets" tests`, `Request tests`); `fileName` the collection-relative path used in stacks (`pets/_folder.pre.js`).
- `struct ScriptRun { std::vector<ConsoleLine> console; std::optional<ScriptError> error; };`
- `using CancelCheck = std::function<bool()>;`
- `ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits, const CancelCheck& cancelled);` (public) and an internal `detail::runScript(..., const std::function<void(JSContext*)>& installApi)` in a private header under `src/scripting/src/` that Tasks 3–4 use — no QuickJS type appears in a public header. Each run: new runtime + context; `JS_SetMemoryLimit`, `JS_SetMaxStackSize(rt, 1 MiB)`, interrupt handler checking the deadline and `cancelled()`; installs `console`; evaluates as a global script (not a module); runs pending jobs (promises) until none are left or the limit hits; converts an uncaught exception to `ScriptError`. Messages verbatim: timeout `Script stopped after 5 s (limit in Tools › Preferences)` (the number is the limit in seconds), memory `Script ran out of memory (64 MB limit)`, cancel `Cancelled`, non-UTF-8 source `<fileName> is not valid UTF-8`.
- Console: each line capped at 10,000 bytes, a run at 1,000 lines, then one line `… console output truncated`; arguments are joined with spaces, objects as `JSON.stringify` (falling back to `String(x)`).
- Callers must run `runScript` on a thread with at least 4 MiB of stack (Task 6 provides one).

- [ ] **Step 1: Failing tests** — `ConsoleIsCaptured` (`console.log("a", 1, {b:2})` → `a 1 {"b":2}`, `warn` level Warn); `UncaughtErrorHasLine` (error on line 3 → `line == 3`, message starts with `ReferenceError`); `FreshContextEachRun` (`globalThis.x = 1` then a second run sees `typeof x === "undefined"`); `WallTimeLimitStops` (`while(true){}` with a 200 ms limit → `Script stopped after 0.2 s (limit in Tools › Preferences)`, returns within 1 s; the limit is printed in seconds with at most one decimal, so 5000 ms prints `5 s`); `MemoryLimitStops` (8 MB limit, unbounded allocation → memory message); `DeepRecursionIsAnError` (`function f(){f()} f()` → error containing `stack overflow`, run on a `std::thread` with 4 MiB stack via a test helper); `CancelStopsScript` (cancel flag set from another thread after 50 ms → `Cancelled` within 300 ms); `SandboxHasNoHostAccess` (each of `require`, `process`, `fetch`, `XMLHttpRequest`, `std`, `os`, `setTimeout`, `WebAssembly` is `undefined`; `import("x")` rejects; `load` / `readFile` undefined); `PromisesSettle` (`Promise.resolve().then(()=>console.log("later"))` logs `later`); `InvalidUtf8SourceIsRejected`.
- [ ] **Step 2: Run** — fail. **Step 3: Implement.** **Step 4: Run** `ctest --preset dev -R Script` and the full suite — pass; `ci` preset builds with MSVC-style flags locally.
- [ ] **Step 5: Commit** `scripting: QuickJS-ng sandbox with limits, console and errors`.

### Task 3: `req`, `res` and variable API

**Files:** create `include/mr/scripting/api.h`, `src/api_req_res.cpp`, `src/api_vars.cpp`; tests `tests/scripting/api_test.cpp`.

**Interfaces (produces):**
- `struct PreRequestInput { core::Request request; core::ScopeValues scopes; bool hasEnvironment; };` `struct PreRequestOutput { core::Request request; core::ScopeValues scopes; std::vector<core::VariableEdit> edits; ScriptRun run; };`
- `PreRequestOutput runPreRequest(const std::vector<ScriptSource>& scripts, PreRequestInput input, const ScriptLimits& limits, const CancelCheck& cancelled);` — runs each script in order on the same request/scopes; stops at the first error (later scripts do not run); `run.console` holds all lines; edits from scripts that ran (also from a failing one, up to its error) are kept in order.
- `struct TestsInput { core::Request sentRequest; core::Response response; core::ScopeValues scopes; bool hasEnvironment; };` `struct TestResult { std::string name; bool passed; std::string message; std::string origin; };` `struct TestsOutput { std::vector<TestResult> results; std::vector<core::VariableEdit> edits; core::ScopeValues scopes; std::vector<ConsoleLine> console; std::vector<ScriptError> errors; };`
- `TestsOutput runTests(const std::vector<ScriptSource>& scripts, TestsInput input, const ScriptLimits& limits, const CancelCheck& cancelled);` — every script runs even if an earlier one failed; a script error is also recorded as a failed `TestResult` named `Script error` with the error text.
- JS API (exact; document in Task 9's `docs/scripting-api.md`):
  - `req.method`, `req.url` (strings; the request **as typed**, `{{placeholders}}` unresolved — they resolve after the pre-request scripts); `req.headers.get(name)` (case-insensitive, first enabled match, `undefined` if none), `.set(name, value)` (replaces every header of that name with one enabled row), `.remove(name)`, `.all()` (array of `{name, value}`, enabled rows only); `req.body.get()` (text for Json/Raw, URL-encoded text for Form, `null` for None/Multipart/File), `req.body.set(text)` (kind Json stays Json, anything else becomes Raw keeping its content type, None becomes Raw `text/plain`). In tests every setter throws `TypeError: req is read-only in tests`.
  - `res.status`, `res.statusText`, `res.headers.get(name)` (values of all headers with that name joined by `, `), `res.headers.all()`, `res.body` (getter, created on first access; invalid UTF-8 → U+FFFD; throws `Error: response body is too large for the script memory limit` when it cannot be allocated), `res.json()` (throws `SyntaxError` on invalid JSON), `res.time` (total ms, number), `res.timings` (`{dns, connect, tls, firstByte, total}` in ms). `res` is `undefined` in pre-request scripts.
  - `env`, `collection`, `globals`, `vars`: `get(name)` → string or `undefined`, `set(name, value)` (value converted with `String()`; records a `VariableEdit`, except `vars` which only changes `ScopeValues::local`), `unset(name)`. With no active environment `env.get` returns `undefined` and `env.set` / `env.unset` throw `Error: no environment is active`. `set` on a secret is allowed (it sets its current value).

- [ ] **Step 1: Failing tests** — `PreRequestCanEditRequest` (method, URL, header set/remove, body set on Json and Form); `TestsSeeReadOnlyReq`; `UrlIsAsTyped` (`req.url` contains `{{base}}`); `ResponseAccessors` (status, statusText, headers join, json, timings in ms); `ResponseBodyEdgeCases` (invalid UTF-8 → U+FFFD; `res.json()` on HTML throws SyntaxError caught by the script; a 32 MB body with an 8 MB limit → the too-large error, no crash); `EnvSetRecordsEdits` (set, unset, collection, globals → edits in order; `vars.set` → no edit but later `vars.get` and resolution see it); `EnvSetWithoutEnvironmentThrows`; `FirstPreRequestErrorStopsTheChain`; `TestScriptErrorBecomesFailedResult`.
- [ ] **Step 2–4:** run → fail, implement, run → pass.
- [ ] **Step 5: Commit** `scripting: req, res, env, collection, globals and vars`.

### Task 4: `test`, `expect`, `crypto`, `base64`

**Files:** create `src/prelude.js` + `src/prelude.cpp` (raw string), `include/mr/scripting/digest.h`, `src/digest.cpp`; tests `tests/scripting/expect_test.cpp`, `tests/scripting/digest_test.cpp`.

**Interfaces (produces):**
- `test(name, fn)`: calls `fn`; passes unless it throws or returns a promise that rejects; records `{name, passed, message}`; failures do not stop later tests. Available in pre-request scripts too.
- `expect(value)` returns matchers, each also under `.not`: `toBe` (`Object.is`), `toEqual` (deep, objects/arrays/primitives), `toContain` (string substring or array element by `Object.is`), `toMatch` (RegExp or string), `toBeTruthy`, `toBeFalsy`, `toBeDefined`, `toBeUndefined`, `toBeNull`, `toBeGreaterThan`, `toBeGreaterThanOrEqual`, `toBeLessThan`, `toBeLessThanOrEqual`, `toHaveLength`, `toHaveProperty(path[, value])`. Failure messages: `expected <actual> to be <expected>` (values shown with `JSON.stringify`, cut at 200 chars), `expected <actual> not to …` for `.not`.
- `crypto.md5(text)`, `crypto.sha1`, `crypto.sha256`, `crypto.sha512` → lowercase hex of the UTF-8 bytes; `crypto.hmac(algorithm, key, text)` (`"md5"|"sha1"|"sha256"|"sha512"`, else throws `TypeError: unknown algorithm`) → hex; `crypto.randomUUID()` → RFC 4122 v4 from `std::random_device`. `base64.encode(text)` (UTF-8), `base64.decode(text)` → string (throws `Error: invalid base64` on bad input; invalid UTF-8 → U+FFFD).
- `mr::scripting::digest(Algorithm, std::string_view) -> std::string` (raw bytes), `hmac(Algorithm, key, data)`, `toHex`, `base64Encode`, `base64Decode -> std::optional<std::string>`. Our own implementation (no new dependency).

- [ ] **Step 1: Failing tests** — `DigestKnownVectors` (RFC 1321, FIPS 180 "abc" and "" vectors, RFC 4231 HMAC-SHA256 test case 1 and 2, RFC 2202 HMAC-MD5/SHA1 case 1); `Base64RoundTrip` (RFC 4648 vectors, invalid input → nullopt); `MatchersPassAndFail` (one passing and one failing case per matcher and `.not`, exact failure message for `toBe`); `AsyncTestRejects`; `UuidShape` (`/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/`).
- [ ] **Step 2–4:** run → fail, implement, run → pass.
- [ ] **Step 5: Commit** `scripting: test, expect, crypto and base64`.

### Task 5: Folder and collection scripts on disk (storage)

**Files:** modify `src/core/include/mr/core/collection.h` (`Folder` gains `std::string preRequestScript; std::string testScript;` — the root folder's are the collection's), `src/storage/src/store.cpp` (split script code into `store_scripts.cpp` if `store.cpp` passes ~450 lines), `namesInUse`; `docs/file-format.md`; tests `tests/storage/store_test.cpp`.

**Interfaces / rules:**
- Files: `<folder dir>/_folder.pre.js`, `_folder.test.js`; collection root `_collection.pre.js`, `_collection.test.js`. `slugify` produces only `[a-z0-9-]`, so these never clash with app-made slugs. A hand-made request whose stem is `_folder` / `_collection` keeps its request file; the `_folder.*.js` / `_collection.*.js` files are the folder's / collection's scripts (documented).
- Same rules as request scripts: read as raw bytes; written only when non-empty and changed; an empty script deletes the file only if the app loaded it; an unreadable script is reported and never overwritten or deleted; deleting a folder deletes its `_folder.*.js` with it; renaming a folder keeps them (directory rename).
- `namesInUse` lists `_folder`, `_collection` stems so nothing new takes them.

- [ ] **Step 1: Failing tests** — `FolderAndCollectionScriptsRoundTrip`; `EmptyFolderScriptDeletesOnlyOwnFile`; `UnreadableFolderScriptIsKept`; `DeletingFolderRemovesItsScripts`; `Plan4CollectionLoadsUnchanged` (fixture without scripts saves byte-identically).
- [ ] **Step 2–4:** run → fail, implement, run → pass.
- [ ] **Step 5: Commit** `storage: folder and collection scripts`.

### Task 6: Send pipeline with scripts (UI, worker thread)

**Files:** create `src/ui/src/send_pipeline.h/.cpp`; modify `request_controller.h/.cpp`, `request_editor.cpp`, `collection_wiring.cpp` (provider fills scripts, scope values, limits, edit sink), `collection_session_env.cpp` (apply edits), `main_window_env.cpp` (globals edits saved); tests `tests/ui/script_send_test.cpp`.

**Interfaces (produces, `mr::ui`):**
- `SendContext` gains `std::vector<scripting::ScriptSource> preScripts, testScripts;` (collection → folders → request, empty for none), `core::ScopeValues scopeValues; bool hasEnvironment; scripting::ScriptLimits limits;`. `SendContext::scopes` is removed: Send resolves with `toScopes(scope values after the pre-request scripts)`, Copy as curl with `toScopes(scopeValues)`. and `std::function<void(std::vector<core::VariableEdit>)> applyEdits` (called once on the UI thread when the send ends — response, error or cancel — with every edit in order; bound at press time to the collection + environment of that moment, like `storeCookies`).
- `detail::PipelineResult runPipeline(detail::PipelineInput input, const std::shared_ptr<http::CancelToken>& token);` — worker-thread only, all inputs by value: pre-request scripts (`runPreRequest`) → `prepareRequest` with `toScopes(scopes after scripts)` → refusal check → `http::send` → `runTests` (only with a response). `PipelineResult { std::optional<core::Response> response; std::vector<core::Cookie> cookies; QString error; std::vector<scripting::TestResult> tests; std::vector<scripting::ConsoleLine> console; std::vector<core::VariableEdit> edits; core::Request sent; };`. A pre-request error stops the send with `Pre-request script error (<origin>, line N): <message>`.
- The pipeline runs in a dedicated `QThreadPool` with `setStackSize(8 MiB)` and at most `QThread::idealThreadCount()` threads.
- `RequestController` signals gain `testsFinished(std::vector<scripting::TestResult>)` and `consoleOutput(std::vector<scripting::ConsoleLine>)`, emitted before `finished`/`failed`.
- Limits come from `QSettings` keys `scripts/timeLimitMs` (default 5000) and `scripts/memoryLimitMb` (default 64), read when Send is pressed.
- Copy as curl keeps calling `prepareRequest` directly and **never runs scripts** (documented in its tooltip: `Scripts do not run for Copy as curl`).
- Edits apply through `CollectionSession::setCurrentValue` (environment / collection) and the window's globals (`saveGlobals`); a failed write is reported once via the usual `problem` path.

- [ ] **Step 1: Failing tests** (127.0.0.1 test server) — `PreRequestScriptSetsHeaderAndVariable` (`req.headers.set("X-A", "1"); env.set("n", "2")` with URL `/echo?n={{n}}` → server sees `X-A: 1` and `n=2`; `dev.local.yaml` has `n`; tracked files byte-identical); `TestsSetTokenFromResponse` (`env.set("token", res.json().token)` → next send's `{{token}}` resolves); `ScriptOrderIsCollectionFolderRequest` (console lines in that order, pre and tests); `PreRequestErrorStopsSend` (server not hit, message exact); `RunawayScriptKeepsUiResponsive` (`while(true){}` with 500 ms limit: a 20 ms `QTimer` keeps firing, then the timeout message); `CancelDuringScript` (Cancel during a 5 s busy loop → `Cancelled` within 300 ms, server not hit, edits made before the cancel are applied); `OpeningAndCopyAsCurlRunNoScripts` (a pre-script that would `env.set` → after open, edit and Copy as curl the local file is unchanged and the console is empty).
- [ ] **Step 2–4:** run → fail, implement, run → pass (`--repeat until-fail:3` for the new UI tests).
- [ ] **Step 5: Commit** `ui: run scripts around sends on a worker thread`.

### Task 7: Script editors, Test Results, Console and Preferences (UI)

**Files:** modify `request_editor.cpp` (tabs), `properties_dialog.cpp` (folder/collection script tabs), `response_view.cpp`; create `test_results_view.cpp`, `console_view.cpp`, `preferences_dialog.h/.cpp`; `main_window.cpp` (Tools › `&Preferences…`); `environment_editor.cpp` / `variable_table.cpp` (local-only rows); tests `tests/ui/script_ui_test.cpp`.

**Interfaces / UI (exact):**
- Request tabs, in order: Params, Headers (n), Body, Auth, Options, **Pre-request Script**, **Tests** (object names `preScriptEditor`, `testScriptEditor`; `CodeEditor` with language `JavaScript`; edits mark the tab modified and autosave like other fields). The Properties dialog for a folder and for the collection gains the same two tabs, saved with its other settings.
- Response tabs: Response, Headers (n), **Test Results (p/t)** (object name `testResultsView`; label `Test Results` when no tests ran; rows `✓ name` / `✗ name — message` with origin as tooltip; failed rows in `#c00000`), **Console** (object name `consoleView`; read-only monospace; `[info]`, `[warn]`, `[error]` prefixes, plain for log; origin as tooltip; cleared on each send).
- Tools › `&Preferences…` opens `PreferencesDialog` (object name `preferencesDialog`): Scripts group with `Time limit per script:` spin box `1`–`300` s (default 5) and `Memory limit per script:` `8`–`1024` MB (default 64); OK saves to `QSettings` (`scripts/timeLimitMs`, `scripts/memoryLimitMb`), Cancel discards.
- Environment editor: local-only values (Task 1) show as rows with the name in italics and tooltip `Set on this machine only (not declared in the collection)`; actions `Declare` (adds a non-secret declaration with an empty stored value) and the usual delete (clears the value).

- [ ] **Step 1: Failing tests** — `ScriptTabsSaveToFiles` (type in Pre-request Script → `<slug>.pre.js` written after autosave); `FolderScriptsInProperties` (`_folder.test.js` written on OK); `TestResultsTabShowsCounts` (`Test Results (1/2)` after a send with one failing test, failing row red); `ConsoleShowsLevels`; `PreferencesChangeLimits` (set 1 s → a `while(true){}` script stops with `Script stopped after 1 s …`); `LocalOnlyRowsShowAndDeclare`.
- [ ] **Step 2–4:** run → fail, implement, run → pass.
- [ ] **Step 5: Commit** `ui: script editors, test results, console and preferences`.

### Task 8: Run Folder / Run Collection

**Files:** create `run_plan.cpp` (+ private header), `runner_window.h/.cpp`; modify `collection_tree_menu.cpp` (context menu `Run Folder` on folders, `Run Collection` on the collection; also in the Collection menu for the current collection), `main_window.cpp`; tests `tests/ui/runner_test.cpp`.

**Interfaces / behaviour:**
- `std::vector<core::ItemPath> runOrder(const core::Folder& folder, const core::ItemPath& base);` — depth-first in display order (`core::displayOrder`), requests of a folder before its sub-folders' as `displayOrder` gives them.
- `RunnerWindow(CollectionSession*, core::ItemPath folder, ...)` non-modal (object name `runnerWindow`), title `Run: <folder or collection name> — <environment name or No environment>`. One run per collection at a time: starting another for the same collection focuses the open window.
- Steps through `runOrder` one request at a time with the Task 6 pipeline: environment, scopes and cookie jar of the collection + its active environment **when Run is pressed**; after each request, on the UI thread, its variable edits and cookies are applied and the next request starts from the updated scopes and jar.
- List (`QTreeWidget`, object name `runResults`): one row per request `METHOD  name   status   time   tests p/t` (`—` for no response); child rows per test (`✓`/`✗` + message); a pre-request error, refusal (unresolved / missing secret) or transport error shows in the row's message column and the run goes on. Summary label: `N requests, P/T tests passed, E errors` (`runSummary`). Buttons `Stop` (cancels the current request; the rest show `Not run`), `Run Again`, `Close`.
- Runs are **not** recorded in History (Ruling: keeps the 500-entry history for manual sends; cost if wrong: a run's requests are not re-openable from History). Requests are taken from the session's model (unsaved editor edits included, as the model holds them).

- [ ] **Step 1: Failing tests** — `RunOrderIsDisplayOrder`; `RunShowsResultsPerTest` (3 requests against 127.0.0.1, one failing test → summary `3 requests, 2/3 tests passed, 0 errors`); `TokenFromFirstRequestFlowsToSecond` (tests of `login` set `token`; second request's header `{{token}}` reaches the server); `ErrorsDoNotStopTheRun` (unresolved variable in request 2 → its row shows `Unresolved variable: x`, request 3 runs); `StopMarksRestNotRun`; `RunNeverTouchesTrackedFiles` (tracked file bytes and mtimes unchanged after a run with `env.set`); `SecondRunFocusesWindow`.
- [ ] **Step 2–4:** run → fail, implement, run → pass (`--repeat until-fail:3`).
- [ ] **Step 5: Commit** `ui: run folder and run collection`.

### Task 9: Plan 4 leftovers and docs

**Files:** as each item says; `docs/scripting-api.md` (new), `docs/architecture.md`, `docs/file-format.md`, `README.md`, `AGENTS.md` (module map row `mr_scripting | src/scripting | QuickJS-ng sandbox, req/res/env/test/expect API, limits | core, QuickJS-ng`; rule: scripts never run on open/import/Copy as curl; no host access in scripts), `src/scripting/README.md`.

PR #4 "Plan 5" deferred items:
- `.gitignore` check: a later `!…local.yaml` negation after a covering line cancels coverage (warn). Test `NegationAfterCoveringLineWarns`.
- Tests: Ctrl+E falls back to the tree selection with two collections open and no tabs; the environment editor's apply order (set, declare, clear).
- `CookieJars::rename`: check the new file after `flush()`; report a failed removal of the old jar.
- `.gitignore` warning uses a collection-relative path like other messages.
- `~MainWindow`: disconnect `tree_` and `tabs_` from the window first; remove the `!wiring_` guards in handlers.
- History kind name tables: `static_assert` their sizes against the enums.
- Recent list: show the path the user opened (keep the canonical key for de-duplication); tests for the read-side cap of 10 and a folder-level explicit None.
- Tests for drag disabled / `EditRole` on masked variable rows.
- Long line in `docs/architecture.md:112`.
- (No change, noted in docs: a server's delete of a cookie that another send rotated removes the newer value; pre-fix history files are not re-redacted.)

- [ ] **Step 1:** failing tests for the items above. **Step 2–4:** fail → fix → pass. **Step 5:** `docs/scripting-api.md` covers every API member with one example each, the limits, the run order, the sandbox, and what never runs scripts; spot-check each claim against the code.
- [ ] **Step 6: Commit** `scripting docs; plan 4 leftovers`.

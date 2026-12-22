# Walking Skeleton Implementation Plan (Plan 1 of 6)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A buildable, CI-tested project in which a Windows-2000-styled Qt window sends one HTTP request (method, URL, headers, raw/JSON body) and shows the status, time, size, headers and syntax-highlighted body of the response.

**Architecture:** Qt-free libraries `mr_core` (data model, `{{variable}}` resolution, JSON pretty printing) and `mr_http` (libcurl, blocking `send` run on a worker thread) under a Qt Widgets library `mr_ui` and a thin `millenium_requester` executable. Tests are GoogleTest; HTTP tests talk to an in-process cpp-httplib server on 127.0.0.1, never the internet.

**Tech Stack:** C++20, CMake ≥ 3.28 + Ninja + CMakePresets, Qt 6 Widgets/Concurrent (≥ 6.5), KF6 SyntaxHighlighting, libcurl, nlohmann/json, GoogleTest, cpp-httplib (tests only), GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-22-millenium-requester-design.md`

**The series** (each plan ends with working software):
1. **Walking skeleton** (this plan)
2. Collections & storage: YAML collections on disk, tree, request tabs, autosave, file watching
3. Complete request editing: params, form/multipart, auth, environments & variables UI, cookies, options, history, copy as curl, run folder
4. Scripting: QuickJS-ng sandbox, `req`/`res`/`env`/`test`/`expect`, Console & Test Results
5. OpenAPI import/export
6. Skins, performance hardening, packaging & releases

## Global Constraints

- Language C++20; `cmake_minimum_required(VERSION 3.28)`.
- Platforms: Linux and Windows build and pass tests in CI; macOS job is `continue-on-error: true`.
- Licence MIT; every dependency MIT-compatible; Qt linked dynamically (LGPLv3).
- No network access by the app except the user's own requests. Tests never touch the internet (only 127.0.0.1).
- `mr_core` and `mr_http` must not include or link any Qt header/library. `mr_core` may use the standard library and nlohmann/json only.
- Namespaces: `mr::core`, `mr::http`, `mr::ui`. Headers under `src/<module>/include/mr/<module>/`.
- Every public class and function has a Doxygen `///` comment.
- Code formatted by the repo `.clang-format`; CI fails on unformatted code.
- UI never blocks: network calls run off the UI thread.
- Response body above 2 MB (2 * 1024 * 1024 bytes): syntax highlighting and pretty printing are off.
- Win2000 palette base colour `#d4d0c8`; highlight `#0a246a`.
- Commits carry `Signed-off-by:` (`git commit -s`).

## Review Focus

1. **Server unreachable / connection refused / timeout** → the response pane shows a readable error ("Could not connect to 127.0.0.1:1 …"), Send is re-enabled, nothing crashes. Pinned in Task 4 (`SendReportsConnectError`) and Task 6 (`ShowsErrorWhenServerUnreachable`).
2. **URL typed without a scheme** (`localhost:8080/pets`) → treated as `http://`. Pinned in Task 4 (`AddsHttpSchemeWhenMissing`).
3. **Unresolved `{{variable}}` in the URL** → request is not sent; message names the variable. Pinned in Task 6 (`RefusesToSendWithUnresolvedVariable`).
4. **Large or binary response bodies** → a 3 MB body shows without highlighting and without freezing; a non-UTF-8 body shows as "Binary body, N bytes" instead of garbage. Pinned in Task 5 (`DisablesHighlightingAboveLimit`) and Task 6 (`ShowsBinaryBodySummary`).
5. **Clicking Send again while a request is in flight** → the button reads "Cancel" and cancels; no second request starts. Pinned in Task 4 (`CancelStopsSlowRequest`) and Task 6 (`SendButtonTogglesToCancel`).

---

## File Structure

```
CMakeLists.txt                 # top level: options, deps, add_subdirectory
CMakePresets.json              # dev (Debug) and ci (RelWithDebInfo) presets
cmake/Dependencies.cmake       # find_package / FetchContent for every dependency
.clang-format  .clang-tidy  .gitignore  LICENSE
.github/workflows/ci.yml
src/core/   CMakeLists.txt README.md include/mr/core/{model.h,variables.h,json_format.h} {variables.cpp,json_format.cpp}
src/http/   CMakeLists.txt README.md include/mr/http/client.h client.cpp
src/ui/     CMakeLists.txt README.md include/mr/ui/{skin.h,code_editor.h,request_controller.h,main_window.h} *.cpp
src/app/    CMakeLists.txt main.cpp
tests/core/ tests/http/ tests/ui/      # one GoogleTest executable per module
tests/support/test_server.h            # cpp-httplib fixture used by http and ui tests
AGENTS.md CLAUDE.md README.md CONTRIBUTING.md CODE_OF_CONDUCT.md docs/architecture.md
.github/pull_request_template.md .github/ISSUE_TEMPLATE/{bug.yml,task.yml}
```

The CLion template `main.cpp` at the root is deleted in Task 1.

---

### Task 1: Project skeleton, dependencies and CI on all platforms

Proves early that every dependency builds on Linux, Windows and macOS. KSyntaxHighlighting has no vcpkg port for KF6, so Windows/macOS build it (and extra-cmake-modules) from source with FetchContent.

**Files:**
- Delete: `main.cpp`
- Modify: `CMakeLists.txt`, `.gitignore` (add `build/`)
- Create: `CMakePresets.json`, `cmake/Dependencies.cmake`, `.clang-format`, `.clang-tidy`, `LICENSE`, `.github/workflows/ci.yml`, `src/{core,http,ui,app}/CMakeLists.txt`, `src/app/main.cpp`, `tests/CMakeLists.txt`, `tests/core/smoke_test.cpp`

**Interfaces:**
- Produces: CMake targets `mr_core` (STATIC), `mr_http` (STATIC), `mr_ui` (STATIC), executable `millenium_requester`, test executables `mr_core_tests`, `mr_http_tests`, `mr_ui_tests` registered with `gtest_discover_tests`; interface target `mr_test_support` (cpp-httplib + `tests/support`). Presets `dev` and `ci` with `build`/`test` presets of the same names.
- Option `MR_FETCH_KSYNTAXHIGHLIGHTING` (default `OFF` on Linux, `ON` elsewhere): when ON, FetchContent `extra-cmake-modules` and `syntax-highlighting` at tag `v6.13.0` (KDE invent.kde.org mirrors on GitHub: `KDE/extra-cmake-modules`, `KDE/syntax-highlighting`) and build them as part of the tree; when OFF, `find_package(KF6SyntaxHighlighting 6.0 REQUIRED)`.
- Pinned FetchContent: nlohmann/json `v3.11.3`, googletest `v1.15.2`, cpp-httplib `v0.18.3`. libcurl via `find_package(CURL REQUIRED)` (apt on Linux, vcpkg `curl[ssl]` on Windows, brew on macOS). Qt via `find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent Test)`.

- [ ] **Step 1: Write the smoke test** `tests/core/smoke_test.cpp`: `TEST(Smoke, Builds) { EXPECT_EQ(1 + 1, 2); }`, wired into `mr_core_tests`.
- [ ] **Step 2: Write top-level `CMakeLists.txt`** (project `millenium_requester` VERSION 0.1.0, C++20 required, no extensions, `enable_testing()`, include `cmake/Dependencies.cmake`, add `src/*` and `tests`), `cmake/Dependencies.cmake`, per-module `CMakeLists.txt` (each library may start with one placeholder `.cpp`), `src/app/main.cpp` that creates a `QApplication` and an empty `QMainWindow` titled `Millenium Requester`.
- [ ] **Step 3: Write `CMakePresets.json`**: generator Ninja, `binaryDir` `${sourceDir}/build/${presetName}`; `dev` = Debug, `ci` = RelWithDebInfo with `CMAKE_COMPILE_WARNING_AS_ERROR=ON`; test presets set `QT_QPA_PLATFORM=offscreen` and `output.outputOnFailure=true`.
- [ ] **Step 4: Install Linux deps locally and build**

Run: `sudo apt install qt6-base-dev libkf6syntaxhighlighting-dev libcurl4-openssl-dev ninja-build clang-format && cmake --preset dev && cmake --build --preset dev && ctest --preset dev`
Expected: `100% tests passed, 0 tests failed out of 1`

- [ ] **Step 5: Add `.clang-format`** (`BasedOnStyle: LLVM`, `IndentWidth: 4`, `ColumnLimit: 100`, `PointerAlignment: Left`, `IncludeBlocks: Regroup`) and `.clang-tidy` (`bugprone-*,modernize-*,performance-*,readability-identifier-naming,-modernize-use-trailing-return-type`; classes `CamelCase`, functions/variables `camelBack`, members `camelBack` with suffix `_`). Add `LICENSE` (MIT, `Copyright (c) 2026 The Millenium Requester contributors`).
- [ ] **Step 6: Write `.github/workflows/ci.yml`**, triggered on `push` to `main` and on every `pull_request`:
  - `format`: ubuntu-latest, `clang-format --dry-run --Werror` over `src/` and `tests/`.
  - `linux`: ubuntu-latest with `container: debian:trixie`; apt deps as in Step 4 plus `g++ cmake git`; `cmake --preset ci && cmake --build --preset ci && ctest --preset ci`.
  - `windows`: windows-latest; `jurplel/install-qt-action@v4` (Qt `6.8.*`); `ilammy/msvc-dev-cmd@v1`; vcpkg `curl[ssl]` with `CMAKE_TOOLCHAIN_FILE` set; Strawberry Perl is preinstalled (needed by syntax-highlighting's build); `-DMR_FETCH_KSYNTAXHIGHLIGHTING=ON`; same configure/build/test.
  - `macos`: macos-latest, `continue-on-error: true`, `brew install qt curl ninja`, fetch KSyntaxHighlighting, same steps.
- [ ] **Step 7: Verify CI.** Push a branch to GitHub (the maintainer creates the repo) and open a PR.
Expected: `format`, `linux`, `windows` green; `macos` green or failed-but-allowed. If the Windows KSyntaxHighlighting fetch fails, stop and report it — later tasks depend on it.
- [ ] **Step 8: Commit** `git commit -s -m "Set up CMake project, dependencies and CI"`

---

### Task 2: Core data model and variable resolution

**Files:**
- Create: `src/core/include/mr/core/model.h`, `src/core/include/mr/core/variables.h`, `src/core/variables.cpp`
- Test: `tests/core/variables_test.cpp`

**Interfaces:**
- Produces (`mr::core`):
  - `struct Header { std::string name; std::string value; bool enabled = true; };`
  - `enum class BodyKind { None, Json, Raw };` (Form/Multipart arrive in Plan 3)
  - `struct Body { BodyKind kind = BodyKind::None; std::string text; std::string contentType; };` (`contentType` empty → Json sends `application/json`, Raw sends `text/plain`)
  - `struct Request { std::string method = "GET"; std::string url; std::vector<Header> headers; Body body; };`
  - `struct Timings { std::chrono::microseconds dns{}, connect{}, tls{}, firstByte{}, total{}; };`
  - `struct Response { int status = 0; std::string reason; std::vector<Header> headers; std::string body; Timings timings; };`
  - `using VariableMap = std::map<std::string, std::string, std::less<>>;`
  - `class VariableScopes { public: void push(VariableMap scope); std::optional<std::string> lookup(std::string_view name) const; };` — scopes pushed later win (push global, then collection, then environment, then local).
  - `struct Resolved { std::string text; std::vector<std::string> unresolved; };`
  - `Resolved resolveVariables(std::string_view input, const VariableScopes& scopes);`
  - `Request resolveRequest(const Request& request, const VariableScopes& scopes, std::vector<std::string>& unresolved);` — resolves url, header names/values, body text; appends unresolved names without duplicates.
- Rules: `{{ name }}` → name trimmed of spaces; single pass (substituted values are not re-scanned); an unresolved placeholder stays verbatim in the output; an unterminated `{{` is literal text.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(Variables, SubstitutesFromScope) {
    VariableScopes s; s.push({{"baseUrl", "http://localhost:8080"}});
    auto r = resolveVariables("{{baseUrl}}/pets", s);
    EXPECT_EQ(r.text, "http://localhost:8080/pets");
    EXPECT_TRUE(r.unresolved.empty());
}
TEST(Variables, LaterScopeWins) {
    VariableScopes s; s.push({{"a", "global"}}); s.push({{"a", "env"}});
    EXPECT_EQ(resolveVariables("{{a}}", s).text, "env");
}
TEST(Variables, TrimsSpacesInName) {
    VariableScopes s; s.push({{"id", "7"}});
    EXPECT_EQ(resolveVariables("/pets/{{ id }}", s).text, "/pets/7");
}
TEST(Variables, KeepsUnresolvedVerbatimAndReportsIt) {
    auto r = resolveVariables("{{baseUrl}}/pets", VariableScopes{});
    EXPECT_EQ(r.text, "{{baseUrl}}/pets");
    EXPECT_EQ(r.unresolved, std::vector<std::string>{"baseUrl"});
}
TEST(Variables, DoesNotRescanSubstitutedValues) {
    VariableScopes s; s.push({{"a", "{{b}}"}, {"b", "x"}});
    EXPECT_EQ(resolveVariables("{{a}}", s).text, "{{b}}");
}
TEST(Variables, UnterminatedBraceIsLiteral) {
    EXPECT_EQ(resolveVariables("a {{b", VariableScopes{}).text, "a {{b");
}
TEST(Variables, ResolveRequestCoversUrlHeadersBodyWithoutDuplicates) {
    Request req{.method = "POST", .url = "{{host}}/x",
                .headers = {{"Authorization", "Bearer {{token}}"}},
                .body = {BodyKind::Json, R"({"t":"{{token}}"})", ""}};
    VariableScopes s; s.push({{"host", "http://h"}});
    std::vector<std::string> missing;
    auto out = resolveRequest(req, s, missing);
    EXPECT_EQ(out.url, "http://h/x");
    EXPECT_EQ(missing, std::vector<std::string>{"token"});
}
```

- [ ] **Step 2: Run** `ctest --preset dev -R Variables` — Expected: build fails (headers missing).
- [ ] **Step 3: Implement** the model headers and `variables.cpp` per the Interfaces block.
- [ ] **Step 4: Run** `ctest --preset dev -R Variables` — Expected: 7 passed.
- [ ] **Step 5: Commit** `git commit -s -m "core: request/response model and {{variable}} resolution"`

---

### Task 3: JSON pretty printing

**Files:**
- Create: `src/core/include/mr/core/json_format.h`, `src/core/json_format.cpp`
- Test: `tests/core/json_format_test.cpp`

**Interfaces:**
- Produces: `std::optional<std::string> mr::core::prettyPrintJson(std::string_view text);` — `nullopt` when `text` is not valid JSON or is larger than `kMaxPrettyPrintBytes`; otherwise 2-space indented output that **keeps key order** (use `nlohmann::ordered_json`). `inline constexpr std::size_t kMaxPrettyPrintBytes = 2 * 1024 * 1024;`

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(JsonFormat, IndentsAndKeepsKeyOrder) {
    EXPECT_EQ(prettyPrintJson(R"({"z":1,"a":[true,null]})"),
              "{\n  \"z\": 1,\n  \"a\": [\n    true,\n    null\n  ]\n}");
}
TEST(JsonFormat, InvalidJsonGivesNullopt) { EXPECT_FALSE(prettyPrintJson("{oops").has_value()); }
TEST(JsonFormat, OverLimitGivesNullopt) {
    std::string big = "\"" + std::string(kMaxPrettyPrintBytes, 'a') + "\"";
    EXPECT_FALSE(prettyPrintJson(big).has_value());
}
```

- [ ] **Step 2: Run** `ctest --preset dev -R JsonFormat` — Expected: FAIL (not defined).
- [ ] **Step 3: Implement** `prettyPrintJson` (parse with `allow_exceptions=false`, `dump(2)`).
- [ ] **Step 4: Run** `ctest --preset dev -R JsonFormat` — Expected: 3 passed.
- [ ] **Step 5: Commit** `git commit -s -m "core: order-preserving JSON pretty printer"`

---

### Task 4: HTTP client on libcurl

**Files:**
- Create: `src/http/include/mr/http/client.h`, `src/http/client.cpp`, `tests/support/test_server.h`
- Test: `tests/http/client_test.cpp`

**Interfaces:**
- Consumes: `mr::core::Request`, `Response`, `Header`, `Timings`, `BodyKind` (Task 2).
- Produces (`mr::http`):
  - `struct SendOptions { bool followRedirects = true; std::chrono::milliseconds timeout{30000}; bool verifyTls = true; };`
  - `enum class ErrorKind { None, Cancelled, Timeout, Resolve, Connect, Tls, InvalidUrl, Other };`
  - `struct SendResult { std::optional<core::Response> response; ErrorKind error = ErrorKind::None; std::string message; };` — `response` set iff `error == None`.
  - `class CancelToken { public: void cancel() noexcept; bool isCancelled() const noexcept; };` (wraps `std::atomic<bool>`)
  - `SendResult send(const core::Request& request, const SendOptions& options, const CancelToken& cancel);` — blocking; thread-safe (one curl easy handle per call; `curl_global_init` once via `std::call_once`).
- Behaviour pinned by the spec and Review Focus: URL with no `://` gets `http://` prepended; disabled headers are not sent; Json body without a Content-Type header adds `Content-Type: application/json`; cancellation checked in `CURLOPT_XFERINFOFUNCTION`; timings from `CURLINFO_*_TIME_T` (dns = namelookup, connect = connect − namelookup, tls = appconnect − connect, firstByte = starttransfer, total = total); `message` is human-readable and includes the host for Resolve/Connect.
- `tests/support/test_server.h`: `class TestServer { public: TestServer(); ~TestServer(); int port() const; httplib::Server& server(); std::string url(std::string_view path) const; };` — binds 127.0.0.1 on a free port, runs `listen_after_bind` on a thread, stops in the destructor. Routes are added by each test before first request.

- [ ] **Step 1: Write the failing tests** (each registers its own route on a `TestServer`)

```cpp
TEST(HttpClient, GetReturnsStatusHeadersBody)          // route /hello → 200, "hi", X-Test: 1
    // EXPECT status 200, body "hi", a header {"X-Test","1"}, timings.total > 0
TEST(HttpClient, PostSendsBodyAndJsonContentType)      // route echoes body and Content-Type
    // Request{POST, Json, R"({"a":1})"} → echoed body equal, content type "application/json"
TEST(HttpClient, DisabledHeadersAreNotSent)            // header {"X-Off","1",false} absent on server
TEST(HttpClient, AddsHttpSchemeWhenMissing)            // url "127.0.0.1:<port>/hello" → 200
TEST(HttpClient, FollowsRedirectsOnlyWhenEnabled)      // /r → 302 /hello; enabled → 200, disabled → 302
TEST(HttpClient, SendReportsConnectError)              // "http://127.0.0.1:1/" → ErrorKind::Connect, message contains "127.0.0.1"
TEST(HttpClient, TimeoutReportsTimeout)                // route sleeps 500 ms, timeout 100 ms → ErrorKind::Timeout
TEST(HttpClient, CancelStopsSlowRequest)               // route sleeps 2 s; cancel from another thread after 100 ms
    // → ErrorKind::Cancelled and send() returns in < 1 s
TEST(HttpClient, InvalidUrlReportsInvalidUrl)          // url "http://" → ErrorKind::InvalidUrl
```

- [ ] **Step 2: Run** `ctest --preset dev -R HttpClient` — Expected: build fails (`client.h` missing).
- [ ] **Step 3: Implement** `TestServer`, then `send` per the Interfaces block (`CURLOPT_HEADERFUNCTION` to collect headers, keeping only the final response's headers after redirects; reason phrase from the status line).
- [ ] **Step 4: Run** `ctest --preset dev -R HttpClient` — Expected: 9 passed.
- [ ] **Step 5: Commit** `git commit -s -m "http: libcurl client with timings, timeouts and cancellation"`

---

### Task 5: Win2000 skin and code editor

**Files:**
- Create: `src/ui/include/mr/ui/skin.h`, `src/ui/skin.cpp`, `src/ui/include/mr/ui/code_editor.h`, `src/ui/code_editor.cpp`
- Test: `tests/ui/main.cpp` (GoogleTest main that constructs a `QApplication`), `tests/ui/skin_test.cpp`, `tests/ui/code_editor_test.cpp`

**Interfaces:**
- Produces (`mr::ui`):
  - `void applyWin2000Skin(QApplication& app);` — `QStyleFactory::create("Windows")`; palette: Window/Button `#d4d0c8`, Base `#ffffff`, Highlight `#0a246a`, HighlightedText `#ffffff`, Text/WindowText/ButtonText `#000000`, Mid `#808080`, Dark `#404040`, Light `#ffffff`; font family list `Tahoma, Verdana, DejaVu Sans` at 9 pt. (Full skin system is Plan 6.)
  - `class CodeEditor : public QPlainTextEdit` — line-number gutter (grey `#808080` numbers, right-aligned); monospace font (`QFontDatabase::systemFont(QFontDatabase::FixedFont)`); `void setLanguage(const QString& definitionName);` (e.g. `"JSON"`); `void setContent(const QString& text);` which turns highlighting off when `text.size()` in UTF-8 bytes exceeds `mr::core::kMaxPrettyPrintBytes`; `bool isHighlighting() const;`. Highlighter: `KSyntaxHighlighting::SyntaxHighlighter` with a light theme from `KSyntaxHighlighting::Repository::defaultTheme(LightTheme)`.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(Skin, AppliesClassicPalette) {
    applyWin2000Skin(*qApp);
    EXPECT_EQ(qApp->palette().color(QPalette::Button), QColor("#d4d0c8"));
    EXPECT_EQ(qApp->palette().color(QPalette::Highlight), QColor("#0a246a"));
    EXPECT_EQ(qApp->style()->name().toLower(), "windows");
}
TEST(CodeEditor, HighlightsSmallJson) {
    CodeEditor e; e.setLanguage("JSON"); e.setContent(R"({"a":1})");
    EXPECT_TRUE(e.isHighlighting());
}
TEST(CodeEditor, DisablesHighlightingAboveLimit) {
    CodeEditor e; e.setLanguage("JSON");
    e.setContent(QString(3 * 1024 * 1024, 'a'));
    EXPECT_FALSE(e.isHighlighting());
    EXPECT_EQ(e.document()->characterCount() - 1, 3 * 1024 * 1024);
}
```

- [ ] **Step 2: Run** `ctest --preset dev -R "Skin|CodeEditor"` — Expected: build fails.
- [ ] **Step 3: Implement** `applyWin2000Skin` and `CodeEditor` per the Interfaces block (gutter via the standard `QPlainTextEdit` line-number-area pattern).
- [ ] **Step 4: Run** `ctest --preset dev -R "Skin|CodeEditor"` — Expected: 3 passed.
- [ ] **Step 5: Commit** `git commit -s -m "ui: Win2000 palette and highlighted code editor"`

---

### Task 6: Main window that sends a request

Layout follows mockup artboard "A · One window, panes" (https://claude.ai/artifact/GW2Pzba7qhQfEyhDywWNp8) minus the tree and tabs, which arrive in Plan 2.

**Files:**
- Create: `src/ui/include/mr/ui/request_controller.h`, `src/ui/request_controller.cpp`, `src/ui/include/mr/ui/main_window.h`, `src/ui/main_window.cpp`
- Modify: `src/app/main.cpp` (apply skin, show `MainWindow`)
- Test: `tests/ui/main_window_test.cpp`

**Interfaces:**
- Consumes: `core::resolveRequest`, `core::prettyPrintJson`, `http::send`, `http::CancelToken`, `TestServer`, `applyWin2000Skin`, `CodeEditor`.
- Produces (`mr::ui`):
  - `class RequestController : public QObject` — `void send(const core::Request& request, const core::VariableScopes& scopes);` (resolves; if unresolved names exist, emits `failed` with `"Unresolved variable: <name>[, <name>…]"` and does not send; otherwise runs `http::send` via `QtConcurrent::run` and emits on the UI thread); `void cancel();` `bool isBusy() const;` signals `started()`, `finished(mr::core::Response)`, `failed(QString message)`.
  - `class MainWindow : public QMainWindow` — object names (tests find widgets by these): `methodCombo` (GET, POST, PUT, PATCH, DELETE, HEAD, OPTIONS; editable), `urlEdit`, `sendButton` (text "Send"; "Cancel" while busy), `requestTabs` with tabs "Headers" (`headersTable`, 2 columns Name/Value, checkable rows) and "Body" (`bodyKindNone`/`bodyKindJson`/`bodyKindRaw` radio buttons + `bodyEditor` `CodeEditor`), `responseTabs` with "Response" (`responseEditor`, read-only `CodeEditor`) and "Headers" (`responseHeadersTable`), `statusLabel` (text `Status: 201 Created   Time: 142 ms   Size: 214 B`; status coloured `#006400` for 2xx, `#a31515` for 4xx/5xx), status bar sections `statusMessage` ("Ready"/"Sending…"/error) and `offlineLabel` ("Offline"). Menus: `&File` (E&xit), `&Edit`, `&View`, `&Request` (&Send, Ctrl+Return), `&Collection`, E&nvironment, `&Tools`, `&Help` (&About). Toolbar: Send. Window title `Millenium Requester`.
  - Response display: JSON bodies (Content-Type contains `json`) pretty-printed with `prettyPrintJson` when it returns a value; bodies that are not valid UTF-8 show `Binary body, <N> bytes`; size uses B / KB / MB with one decimal above 1 KB.

- [ ] **Step 1: Write the failing tests** (drive the window with `QTest`, wait with `QTRY_COMPARE_WITH_TIMEOUT(…, 5000)`)

```cpp
TEST(MainWindow, SendsGetAndShowsPrettyJson)       // route /pets → 200 {"id":1}, application/json
    // set urlEdit, click sendButton → statusLabel contains "200 OK"; responseEditor text == "{\n  \"id\": 1\n}"
TEST(MainWindow, ShowsErrorWhenServerUnreachable)  // url http://127.0.0.1:1/
    // statusMessage contains "127.0.0.1"; sendButton text back to "Send"
TEST(MainWindow, RefusesToSendWithUnresolvedVariable) // url "{{baseUrl}}/pets"
    // statusMessage == "Unresolved variable: baseUrl"; test server saw 0 requests
TEST(MainWindow, SendButtonTogglesToCancel)        // route sleeps 2 s; click Send → text "Cancel"; click again
    // → text "Send" within 1 s, statusMessage contains "Cancelled"
TEST(MainWindow, ShowsBinaryBodySummary)           // route returns bytes "\xff\xfe\x00\x01" as application/octet-stream
    // responseEditor text == "Binary body, 4 bytes"
TEST(MainWindow, PostsJsonBody)                    // method POST, bodyKindJson, bodyEditor {"a":1}; server echoes
    // server received body {"a":1} with Content-Type application/json
```

- [ ] **Step 2: Run** `ctest --preset dev -R MainWindow` — Expected: build fails.
- [ ] **Step 3: Implement** `RequestController`, then `MainWindow` (vertical `QSplitter` between request and response parts) and update `main.cpp`.
- [ ] **Step 4: Run** `ctest --preset dev -R MainWindow` — Expected: 6 passed. Then `ctest --preset dev` — Expected: all tests pass.
- [ ] **Step 5: Manual check.** `./build/dev/src/app/millenium_requester`, send `GET https://httpbin.org/json` (or any reachable URL) and compare against the mockup: grey bevelled controls, underlined menu mnemonics, highlighted JSON, status line.
- [ ] **Step 6: Commit** `git commit -s -m "ui: main window sends a request and shows the response"`

---

### Task 7: Contributor and agent documentation

Spec §11 and §11.1. Docs describe what exists after Tasks 1–6, plus where Plans 2–6 will add modules.

**Files:**
- Create: `README.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `AGENTS.md`, `CLAUDE.md`, `docs/architecture.md`, `src/{core,http,ui}/README.md`, `.github/pull_request_template.md`, `.github/ISSUE_TEMPLATE/bug.yml`, `.github/ISSUE_TEMPLATE/task.yml`

**Interfaces:**
- Content requirements:
  - `README.md`: one-paragraph pitch (free, open source, offline, Win2000 look), screenshot placeholder `docs/images/main-window.png` (taken in Task 6 Step 5), build steps for Debian/Ubuntu and Windows (Qt online installer + vcpkg + `-DMR_FETCH_KSYNTAXHIGHLIGHTING=ON`), licence line.
  - `CONTRIBUTING.md`: build/test commands (the three preset commands), code style (clang-format, naming rules from `.clang-tidy`), DCO with `git commit -s` and why (contributors keep copyright), PR flow, "good first issue" label, use of AI agents is welcome and AGENTS.md is the shared guide.
  - `CODE_OF_CONDUCT.md`: Contributor Covenant 2.1, contact = maintainer via GitHub.
  - `AGENTS.md`: build/test commands; module map table; rules that bite (copy Global Constraints: no Qt below `ui`, no network outside `http`, tests never touch the internet, `///` docs on public API, `git commit -s`); where each doc lives. `CLAUDE.md` contains only `See @AGENTS.md`.
  - `docs/architecture.md`: module table from spec §10, dependency direction diagram (text), request flow (UI → RequestController → resolveRequest → http::send on worker → signals back), threading rule, where to start reading.
  - Module READMEs: owns / must not / public entry points / how to test.
  - Issue `task.yml` fields: Scope, Module (dropdown core/http/ui/storage/scripting/openapi/docs), Done when, Size (small/medium/large).
- [ ] **Step 1: Write the documents** per the content requirements.
- [ ] **Step 2: Verify commands in docs.** From a clean clone: `rm -rf build && cmake --preset dev && cmake --build --preset dev && ctest --preset dev` — Expected: all tests pass, exactly as README/CONTRIBUTING/AGENTS state.
- [ ] **Step 3: Commit** `git commit -s -m "docs: README, contributing guide, AGENTS.md and architecture"`

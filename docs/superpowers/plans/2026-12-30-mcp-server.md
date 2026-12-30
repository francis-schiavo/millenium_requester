# Built-in MCP server Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `millenium_requester --mcp <collection-dir>` serves MCP over stdio so an AI agent can
build a collection through the app's own storage, validation and scripting code, and (only when
the user allows it) send requests.

**Architecture:** New module `mr_mcp` (`src/mcp`). Qt-free JSON-RPC framing (`protocol.h`) and a
tool registry; tool handlers use a headless `ui::CollectionSession` (autosave off, `flush()` after
each call), the send pipeline (`detail::runPipeline` in `pipelinePool`) and the run order
(`detail::runOrder`). A stdin reader thread hands each line to the main thread (queued), which
answers on stdout. `mr_app_cli` gains `CliAction::Mcp`.

**Tech Stack:** C++20, Qt 6 Core (no widgets in the `--mcp` path), nlohmann/json, GoogleTest.

**Spec:** `docs/superpowers/specs/2026-12-29-mcp-server-design.md`

## Global Constraints

- stdout carries only JSON-RPC lines (one JSON object per line, `\n`-terminated); logs to stderr.
- MCP methods: `initialize` (protocolVersion `2025-06-18`, serverInfo name `millenium-requester`,
  version `PROJECT_VERSION`, capabilities `{"tools":{}}`), `notifications/initialized` (no reply),
  `tools/list`, `tools/call`, `ping`. Unknown method: JSON-RPC error `-32601`; bad JSON: `-32700`;
  bad params: `-32602`. A tool failure is a normal result with `isError: true` and one text
  content item holding the app's one-line message.
- Never in any tool result: secret values, any current value, tokens, cookie values, client key
  passphrases, `PipelineResult::sent`. Read tools pass requests through
  `storage::redactRequestCredentials`.
- A credential field value is refused unless `redactRequestCredentials` would keep it; message:
  `Credentials are not stored by agents: declare a secret variable and use {{name}} in "<field>"`.
- Credential fields are patch-style: omitted or empty keeps what is on disk.
- No tool writes a current value or a `*.local.yaml`; globals are not touched.
- Send switch: `QSettings` key `mcp/allowSend` (bool, default false), read at each send call.
  Refusal text: `Sending is off. Ask the user to turn on Preferences › Let AI agents send requests`.
  Preference label `Let AI agents send requests`, warning line under it:
  `The agent sees responses and everything your scripts print, including any secret they print.`
- MCP sends: active environment from `QSettings` unless the call names `environment`; cookie jar
  read, never written; no history entry; script variable edits discarded; OAuth2 uses stored
  tokens, a fetched token is not saved, no listener, no browser; Authorization Code without a
  usable token fails with `No usable OAuth 2.0 token; press Get New Access Token in the app first`.
- Body cap in `send_request`: 256 KiB (`kMcpBodyCap`), then the note `[truncated: <N> bytes in all]`.
- Paths in tool arguments are item paths as slug arrays (`["pets","list-pets"]`); `[]` is the root.
- `import_openapi` and every file argument: resolved path must stay inside the collection
  directory, else `The file must be inside the collection folder`.
- AGENTS.md rules apply: `///` on every public item, docs quote the code's messages, no Qt in the
  Qt-free files, tests never touch the internet (`tests/support/test_server.h`).

## Review Focus

1. A `get_request` → `update_request` round trip on a request with a typed password keeps the
   password on disk. → Task 3 `UpdateKeepsTypedCredential`.
2. A tool result for a collection with secrets and current values contains none of them (scan
   every read tool's JSON for the planted values). → Task 2 `ReadToolsNeverLeakValues`.
3. Two lines arriving in one read, a line split over two reads, and a 1 MiB line all parse.
   → Task 1 `FramingSplitsAndJoins`.
4. An MCP send whose script calls `env.set` leaves every file (tracked and local) byte-identical.
   → Task 6 `McpSendDiscardsScriptEdits`.
5. The open app's session sees an MCP write (outside change) and reloads. → Task 3
   `OpenSessionSeesMcpWrite`.

---

### Task 1: Module, framing, CLI

**Files:** Create `src/mcp/{CMakeLists.txt,README.md}`, `src/mcp/include/mr/mcp/protocol.h`,
`src/mcp/src/protocol.cpp` (Qt-free), `src/mcp/include/mr/mcp/server.h`, `src/mcp/src/server.cpp`,
`src/mcp/src/stdio_loop.cpp`; modify `src/CMakeLists.txt`, `src/app/{cli.h,cli.cpp,main.cpp,CMakeLists.txt}`;
tests `tests/mcp/{CMakeLists.txt,protocol_test.cpp,server_test.cpp}`, `tests/app/cli_test.cpp`.

**Interfaces (produces):**
- `mr::mcp::LineBuffer { std::vector<std::string> feed(std::string_view bytes); }` (splits on `\n`,
  drops `\r`, no size limit besides 16 MiB per line → `-32700` "Line too long").
- `nlohmann::json mr::mcp::handleLine(Server&, std::string_view line)` → reply or `null` (notification).
- `class Server { using Tool = std::function<ToolResult(const nlohmann::json& args)>;
  void addTool(ToolSpec spec, Tool fn); nlohmann::json handle(const nlohmann::json& msg); }`,
  `struct ToolSpec { std::string name, description; nlohmann::json inputSchema; }`,
  `struct ToolResult { nlohmann::json structured; std::string text; bool isError=false; }`
  (`tools/call` returns `content:[{type:text,text}]` plus `structuredContent` when not null).
- `mr::mcp::ToolResult fail(std::string message)`.
- `int mr::mcp::runStdio(Server&)` (reader thread → `QMetaObject::invokeMethod` queued → write
  `reply.dump()+"\n"` and flush; returns 0 at EOF).
- `CliAction::Mcp` for `--mcp <dir>` (missing dir argument → Usage); `parseCli` returns the dir via
  a new `CliParse { CliAction action; QString dir; }` (`parseCliArgs`; keep `parseCli` as wrapper).
- `int mr::mcp::runMcp(const QString& dir)` (Task 2 adds tools; here only the server). `main()`
  builds a `QCoreApplication` for `--mcp` (before any `QApplication`), `attachConsole()` not called.

- [ ] Tests first: `Protocol.FramingSplitsAndJoins`, `Protocol.BadJsonIsParseError`,
  `Server.InitializeAnswersInfo` (name, version, protocolVersion, capabilities),
  `Server.NotificationHasNoReply`, `Server.UnknownMethod`, `Server.ToolsListAndCall`
  (a dummy tool; unknown tool → `isError` with `Unknown tool "<name>"`), `Server.PingIsEmpty`,
  `Cli.McpNeedsDir`, `Cli.McpWithDir`. Run: `ctest --preset dev -R 'Protocol|Server|Cli'` → FAIL
  (missing targets).
- [ ] Implement; `ctest --preset dev` green; clang-format, clang-tidy on new files.
- [ ] Commit `mcp: module, JSON-RPC framing and --mcp`.

### Task 2: Read tools

**Files:** `src/mcp/src/tools_read.cpp`, `src/mcp/src/tools.h` (internal: `struct McpContext {
std::unique_ptr<ui::CollectionSession> session; QSettings* settings; ... }`, `void
addReadTools(Server&, McpContext&)`), `src/mcp/src/run_mcp.cpp`; tests `tests/mcp/read_tools_test.cpp`.

**Interfaces:** `nlohmann::json requestJson(const core::RequestItem&)` / `folderJson` (model field
names of `core/model.h`; after `storage::redactRequestCredentials`); `core::ItemPath
pathArg(const json&, const char* key)` throwing `ToolError("…")` caught into `fail`.

- Tools: `get_collection` (tree: folders with `slug,name,children`; requests with
  `slug,name,method,url`; `auth` kind; `environments` `[{slug,name,variables:[names]}]`;
  `variables` collection names; folder variable names on each folder; secrets flagged
  `secret:true`, no values), `get_request {path}`, `get_folder {path}` (auth kind and non-secret
  fields, defaults, scripts, variables names+non-secret stored values), `get_file_format_help`,
  `get_scripting_help` (text of `:/manual-reference/file-format.md` / `scripting-api.md`, the
  resources `mr_ui` bundles; check the exact prefix in `src/ui/CMakeLists.txt`).
- `runMcp` opens the session with `CollectionSession::open`; failure → every tool answers
  `isError` with the open error (the server still starts so the agent can call
  `create_collection`).

- [ ] Tests first: `ReadTools.CollectionTree`, `ReadTools.RequestHasModelFields`,
  `ReadTools.ReadToolsNeverLeakValues` (collection with a secret current value `S3CRET`, a typed
  bearer `TYPED`, an environment current value `CURR`; dump every read result; none appears),
  `ReadTools.UnknownPath` (`No item at <path>`), `ReadTools.HelpTexts` (non-empty, start with `#`).
- [ ] Implement; full suite; commit `mcp: read tools`.

### Task 3: Write tools for items and scripts

**Files:** `src/mcp/src/tools_write.cpp`, `tests/mcp/write_tools_test.cpp`.

- Tools: `create_collection {name}` (on the server's dir; refuses a dir with a `collection.yaml`:
  `A collection already exists here`; on success opens the session), `create_folder {parent,name}`,
  `create_request {folder,name,request?}`, `update_request {path, fields...}` (patch: only named
  top-level fields `method,url,headers,body,auth,options`; credential rule above),
  `update_folder {path, auth?, defaults?}`, `update_collection {auth?, defaults?}`,
  `rename_item {path,name}`, `move_item {path,to_folder,index?}`, `delete_item {path}` (session
  `removeItem`; skipped files reported in the result text), `set_script {path, kind: "pre"|"tests",
  text}` (request: via `updateRequest`; folder/collection: `updateFolderScripts`).
- Every write ends with `session->flush()`; a false flush or a `problem` signal captured during the
  call → `isError` with that message.
- Credential check helper: `std::optional<std::string> credentialRefusal(const core::RequestItem&
  before, const core::RequestItem& after)` using `storage::redactRequestCredentials(after)`: any
  credential field that redaction empties and that differs from `before` → refusal naming the
  field.

- [ ] Tests first: `WriteTools.CreateFolderAndRequestFiles` (files on disk, slugs),
  `WriteTools.UpdateKeepsTypedCredential`, `WriteTools.RefusesTypedCredential`,
  `WriteTools.PlaceholderCredentialAllowed` (`Bearer {{token}}`), `WriteTools.RenameMoveDelete`,
  `WriteTools.SetScriptWritesFiles`, `WriteTools.OpenSessionSeesMcpWrite` (second session on the
  same dir reloads within `waitFor`), `WriteTools.CreateCollectionRefusesExisting`.
- [ ] Implement; full suite; commit `mcp: write tools for items and scripts`.

### Task 4: Variables, environments, New Resource, OpenAPI import

**Files:** `src/mcp/src/tools_vars.cpp`, `tests/mcp/vars_tools_test.cpp`.

- Tools: `set_variable {scope: "collection"|"environment"|"folder", environment?, folder?, name,
  value?, secret?}` (secret → stored value empty; name rule → `kVariableNameRule` message),
  `delete_variable`, `rename_variable`, `create_environment {name}`, `rename_environment`,
  `delete_environment`, `create_resource_folder {path, parent?, id_field?, use_version_folder?}`
  (`core::makeResource` + `ui::CollectionTree::newResource` logic: move the declaration logic out
  of `CollectionTree::newResource` into a widget-free `detail::addResource(CollectionSession&,
  parent, generated)` in `src/ui/src/resource_add.{h,cpp}` that the tree calls too),
  `import_openapi {file? | text?, parent?}` (same code as the import wizard's "into the open
  collection" path; find its non-widget entry in `import_wizard.cpp` and extract it the same way
  if it is inside the widget).

- [ ] Tests first: `VarsTools.SetCollectionAndEnvironmentVariable` (stored only; no
  `*.local.yaml` written), `VarsTools.SecretHasNoStoredValue`, `VarsTools.FolderVariable`,
  `VarsTools.BadNameRefused`, `VarsTools.EnvironmentCrud`, `VarsTools.ResourceFolder` (five
  requests, version folder variable), `VarsTools.ImportOpenApiFromText`,
  `VarsTools.ImportRefusesOutsideFile`.
- [ ] Implement; the tree's existing New Resource tests stay green; full suite; commit
  `mcp: variables, environments, New Resource and OpenAPI tools`.

### Task 5: check_script

**Files:** `src/mcp/src/tools_check.cpp`, `tests/mcp/check_tools_test.cpp`.

- `check_script {kind: "pre"|"tests", text, response?: {status, headers, body}, variables?:
  {name: value}}`: builds `scripting` inputs only from the call (no collection values), runs with
  the `scripts/timeLimitMs` / `scripts/memoryLimitMb` limits from `QSettings`; returns
  `{ok, error?: {message, line}, console: [...], tests: [{name, passed, message}]}`.
  Default sample response: status 200, `Content-Type: application/json`, body `{}`.

- [ ] Tests first: `CheckTools.SyntaxErrorHasLine`, `CheckTools.TestsRunAgainstSample`,
  `CheckTools.NoCollectionValuesVisible` (script `console.log(env.get('token'))` prints
  `undefined` although the collection has `token`), `CheckTools.RunawayStopsAtLimit`.
- [ ] Implement; full suite; commit `mcp: check_script`.

### Task 6: Send switch, send_request, run_folder

**Files:** `src/ui/src/preferences_dialog.cpp` / `.h` (checkbox `allowAgentSend`, warning label
`allowAgentSendWarning`), `src/mcp/src/tools_send.cpp`, `tests/mcp/send_tools_test.cpp`,
`tests/ui/preferences_test.cpp` (or the existing preferences tests).

- Build the `SendContext` with `detail::fillScopes` (session collection, local state, environment,
  no globals change: globals read from `AppPaths` file once per call), a `TokenBroker` copy whose
  saves are disabled (add `TokenBroker::setReadOnly(bool)` if it has no such switch: obtain may
  fetch, never writes `tokens.local.yaml`, never starts the listener), cookies read from the jar
  file, never saved. Run `detail::runPipeline` on `detail::pipelinePool()` and wait
  (`QFuture` + local `QEventLoop`, or `waitForFinished`). Discard `PipelineResult` variable edits.
- `send_request {path, environment?}` → `{status, headers, timings, body, bodyTruncated, tests,
  console, error?}`. `run_folder {path?, environment?}` → per request `{path, status, tests,
  error?}`, order from `detail::runOrder`.

- [ ] Tests first: `SendTools.OffByDefault` (refusal text), `SendTools.SendsToTestServer`,
  `SendTools.BodyIsCapped`, `SendTools.McpSendDiscardsScriptEdits` (all files byte-identical),
  `SendTools.NoHistoryNoCookieWrite`, `SendTools.RunFolderOrder`,
  `SendTools.AuthCodeWithoutTokenFails`, `Preferences.AgentSendSwitchSaves` (and the warning
  label text).
- [ ] Implement; full suite; commit `mcp: send switch, send_request and run_folder`.

### Task 7: End to end, docs, rules

**Files:** `tests/mcp/e2e_test.cpp` (spawns `$<TARGET_FILE:millenium_requester> --mcp <tmp>` with
`QProcess`, writes `initialize`, `create_collection`, `create_request`, reads replies, checks
files), `docs/mcp.md` (setup for Claude Code: `claude mcp add millenium -- millenium_requester
--mcp /path/to/collection`; tool list; send switch; what the agent sees, with the warning
sentence), new manual chapter `docs/manual/14-ai-agents.md` (listed in `src/ui/CMakeLists.txt`),
`AGENTS.md` (module map row `mr_mcp`; network rule reworded to the privacy rule; a rule for the
send switch and the never-returned list), `docs/architecture.md`, `src/mcp/README.md`,
`README.md` feature line.

- [ ] Tests first: `McpEndToEnd.CreatesRequestOnDisk`, `McpEndToEnd.StdoutIsOnlyJson` (every
  stdout line parses).
- [ ] Implement; full suite; packaging smoke unaffected (`--version`, `--smoke-test`); commit
  `mcp: end-to-end test and docs`.

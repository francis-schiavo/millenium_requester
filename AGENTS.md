# AGENTS.md

Guide for AI coding agents and people. `CLAUDE.md` points here.

## Build and test

```sh
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
```

The `ci` preset adds `MR_WARNINGS_AS_ERRORS=ON`. Format with `clang-format -i`. The app binary is
`build/dev/src/app/millenium_requester`.

## Module map

| Module | Path | Owns | Depends on |
|---|---|---|---|
| `mr_core` | `src/core` | Request/response model, `{{variable}}` resolution, JSON pretty printing, digests, HMAC and Base64 | std, nlohmann/json |
| `mr_storage` | `src/storage` | On-disk YAML format and collection directories; credential redaction; the collection zip | core, yaml-cpp, miniz |
| `mr_http` | `src/http` | Blocking libcurl client with timings, timeouts, cancellation; OAuth2 token requests and the 127.0.0.1 callback listener; the in-app mock server (`MockServer`, 127.0.0.1) | core, libcurl, cpp-httplib |
| `mr_scripting` | `src/scripting` | QuickJS-ng sandbox, `req`/`res`/`env`/`test`/`expect` API, limits | core, QuickJS-ng |
| `mr_openapi` | `src/openapi` | OpenAPI 3.0/3.1 load, `$ref`, example generation, import/export mapping | core, yaml-cpp, nlohmann/json |
| `mr_ui` | `src/ui` | Qt Widgets: skins (`skin.h`, built-ins in `src/ui/skins/`) and appearance preferences, code editor, request controller and editor, send pipeline (scripts around a send), Tools › Mock Server (`MockController`), runner window, response view, request tabs, collection tree, collection sessions (autosave, file watching), app state (restored collections and tabs), OpenAPI import wizard and export dialog, the bundled manual (library: pages, anchors, links, search; viewer window, F1 context help), main window | core, http, storage, scripting, openapi, Qt 6, KSyntaxHighlighting |
| `mr_mcp` | `src/mcp` | `--mcp <dir>`: MCP server over stdio (Qt-free JSON-RPC framing in `mr_mcp_protocol`), the agent tools on a headless `CollectionSession`, `check_script`, agent sends | ui, storage, openapi, scripting, http, core, Qt 6 Core |
| `mr_app_cli` | `src/app` | `--version`, `--smoke-test`, usage (exit codes 0/1/2) | ui |
| `millenium_requester` | `src/app` | `main()`: CLI (`--mcp` runs `mr::mcp::runMcp` on a `QCoreApplication`), then saved skin and font, then the main window | app_cli, mcp |

Headers: `src/<module>/include/mr/<module>/`; sources: `src/<module>/src/`. Tests:
`tests/<module>/`. Each module folder has a `README.md`.

## Rules that bite

- No Qt (header or library) in `mr_core`, `mr_storage`, `mr_http`, `mr_scripting` or `mr_openapi`;
  `mr_core` uses only std and nlohmann/json.
- No external sockets that threaten privacy: no accounts, metrics, telemetry or update checks.
  Network access lives only in `mr_http`: the user's own requests (also when an AI agent sends
  them, with the user's switch on), the token requests of the OAuth2 auth they configured, and the
  local listeners below that the user starts.
- The OAuth2 callback listener (`mr_http`) starts only when the user presses Get New Access Token
  for an Authorization Code auth, binds 127.0.0.1 only (before that, a probe socket binds
  `0.0.0.0:<port>` without `listen()` and closes at once, to detect a wildcard holder), serves only
  the reply page, and stops after the first reply that carries the expected `state`, on Cancel, or
  after 5 minutes. The OAuth2 login opens the browser only then, and only at the auth URL the user
  configured.
- The mock server (`mr_http`) is the only other listener the app may open:
  only when the user starts it (Tools › Mock Server), on 127.0.0.1 only (with the same bind-only
  `0.0.0.0` probe first, closed at once, never listening); it runs no scripts, touches no
  files and makes no outgoing connections.
- The MCP server (`--mcp`) talks only over stdin/stdout (stdout carries JSON-RPC lines only; logs
  go to stderr) and opens no socket. It sends requests only while the `QSettings` key
  `mcp/allowSend` (Preferences › Let AI agents send requests, default off) is on, read at each
  call; its sends save no script edits, cookies, history or fetched tokens, and open no OAuth2
  listener or browser. No tool result ever holds a secret or current value, a token, a stored cookie
  value, a client key passphrase or the request as sent (`PipelineResult::sent`; responses come back
  as received); read tools go
  through `redactCollectionCredentials`, and a typed credential is refused (`docs/mcp.md`).
- Tests never touch the internet; use `tests/support/test_server.h` (127.0.0.1).
- Network calls never block the UI: they run off the UI thread. Collection saves run on the UI
  thread. A save reads only what changed: the reload before it is skipped while the watcher
  reported nothing and every stamp (size, time) of the last load matches, and the write step reads
  only files the watcher reported or whose stamp changed. The watcher reports the app's own writes
  too: when the reported files hold exactly the bytes the save cache saw and the reported
  directories hold the expected names (their `*.local.yaml` files with unchanged, not racy stamps),
  no reload follows. A stamp less than 2 s old (by the client's clock or by the time of the
  session's last write), or newer, is racy and is trusted only after a look at the bytes or names.
  The first save after opening, and each reload (an outside change, or the app's own renames,
  moves, deletes and current-value writes), read the whole collection: about 0.1 s at 1,000
  requests, a known limit.
- Every public class and function has a `///` doc comment.
- Namespaces `mr::core`, `mr::storage`, `mr::http`, `mr::scripting`, `mr::openapi`, `mr::ui`; naming
  per `.clang-tidy`.
- Do not use `QTRY_*` in GoogleTest tests (failures are ignored); use the `waitFor` helper.
- The app never deletes or overwrites a file it did not write: files it cannot parse, stray scripts,
  plain directories and unknown files are kept. New slugs avoid every name in use on disk
  (`storage::namesInUse`); folders are renamed by renaming their directory.
- Files are written atomically (temp file in the same directory, then rename) and only when their
  meaning changes.
- UI tests use the helpers in `tests/support/qt_wait.h` (`waitFor`, `FIND`).
- Response bodies above the highlight limit (a preference, 1–8 MB, default 2 MB) are shown without
  highlighting or pretty printing until the user presses Highlight anyway; bodies above 200 MB
  (`http::kMaxResponseBytes`) are truncated.
- The System proxy mode means libcurl's environment variables (`http_proxy`, ...), never the OS
  settings.
- Send and Copy as curl share `detail::prepareRequest` (`send_prepare.h`); change request
  preparation there only.
- Current values and secret values live only in `*.local.yaml` (never `collection.yaml`,
  `folder.yaml` or `environments/<slug>.yaml`); a secret variable has no stored value. Sending, typing a current
  value and switching environments must leave every tracked file byte-identical.
- Scripts never run on open, import, edit or Copy as curl; only when the user sends a request or
  runs a folder or collection. Scripts have no host access: no file system, network, process,
  modules or timers (`docs/scripting-api.md`, `SandboxHasNoHostAccess`). Do not add a host function
  that reaches outside the script's own data.
- OpenAPI import never reads outside the spec's folder, never fetches a URL, never runs scripts and
  never stores a credential value for auth; export never writes secrets, auth values, URL userinfo
  or values of credential-looking names (including JSON body members; raw bodies go as typed)
  (`docs/openapi.md`).
- Variable names are snake_case with at most one namespace before a colon
  (`core::isValidVariableName`, e.g. `categories:last_id`); files with other names are refused on
  load, editors and scripts refuse them, import creates snake_case names.
- Variable precedence is script-local, folder (nearest first), environment, collection, global; a
  current value (even `""`)
  beats the stored one. Current values of names no scope declares (local-only values, e.g. set by
  a script) resolve too and show as italic rows with Declare; they are not unused leftovers. The
  active environment is per collection and lives in `QSettings`, not in the collection.
- App-level data (globals, history, cookie jars) lives in `AppPaths` directories, never in a
  collection. Cookie jars are per collection and environment; session cookies are not saved.
- History stores requests as typed, with typed credentials emptied (`docs/history.md`); do not add a
  field to it without deciding whether it can hold a secret.
- A user skin is untrusted input: a broken, huge or hostile one is skipped with a warning and the
  app still starts (limits and messages in `docs/skins.md`). The saved skin falling back to
  `win2000` must never crash. Skins are read only at start.
- The manual viewer loads only bundled pages and images; it opens http(s) links in the browser only
  when the user clicks them.
- Every limit or message quoted in the docs matches the code; change both together.
- The release tag `vX.Y.Z` must equal `project(VERSION)`. Packaging is in `packaging/`; a packaged
  build must pass `--version` and `--smoke-test` with Qt dev paths removed (`docs/releasing.md`).
- An include that only `#ifdef` code uses (Windows or macOS) stays: mark it
  `// IWYU pragma: keep (used under _WIN32)` or put it in a matching `#ifdef` include block. CI's
  include check (`misc-include-cleaner`) runs on Linux only and would flag it.
- Commit with `git commit -s` (DCO).

## Where things live

- [README.md](README.md): what it is, how to build.
- [CONTRIBUTING.md](CONTRIBUTING.md): style, DCO, PR flow.
- [docs/architecture.md](docs/architecture.md): layers, request flow, scripting, threading.
- [docs/manual/](docs/manual/index.md): the user manual (chapters bundled into the app with the
  reference pages; a new chapter is also listed in `src/ui/CMakeLists.txt`).
- [docs/openapi.md](docs/openapi.md): OpenAPI import and export rules, warnings, limits.
- [docs/oauth2.md](docs/oauth2.md): OAuth 2.0 auth: grants, the login listener, tokens, messages.
- [docs/scripting-api.md](docs/scripting-api.md): the `req`/`res`/`env`/`test`/`expect` reference,
  limits, sandbox.
- [docs/skins.md](docs/skins.md): skin folders, `skin.json`, limits and warnings.
- [docs/mcp.md](docs/mcp.md): the MCP server for AI agents: setup, tools, what is never returned,
  the send switch, messages.
- [docs/releasing.md](docs/releasing.md): version bump, tag, release workflow, checksums.
- [docs/backlog.md](docs/backlog.md): known bugs and deferred items, issue-ready.
- [docs/superpowers/specs/2026-12-22-millenium-requester-design.md](docs/superpowers/specs/2026-12-22-millenium-requester-design.md):
  the full design.
- `docs/superpowers/`: design and planning documents (`specs/`, `plans/`).
- `packaging/`: release packaging (`linux/build-appimage.sh`, `windows/build-zip.ps1`,
  `windows/installer.iss`), smoke tests, icon, licence texts; `THIRD_PARTY_NOTICES.txt` at the root;
  `.github/workflows/release.yml` builds and publishes on a `v*` tag.
- `.github/`: CI and release workflows, issue and PR templates.

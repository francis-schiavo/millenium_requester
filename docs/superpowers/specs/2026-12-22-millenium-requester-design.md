# Millenium Requester — Design

Date: 2026-12-22
Status: draft, awaiting approval (builder check done)

## 1. Intent

A free, open-source, fully offline desktop HTTP client: a complete alternative
to Postman and Insomnia that people can call their own and run locally. Both of
those drifted toward accounts, cloud sync and paywalls; this one never will.

Its identity is a Windows 2000 / 9x desktop look (grey bevels, square buttons,
simple and a bit ugly but intuitive), with modern touches where they matter,
above all good syntax highlighting. Because it aims to be a tool for everyone,
the look is a skin: Windows 2000 is the default, others ship alongside it.

It will be published and should welcome contributors, so code organisation and
documentation are first-class requirements, not afterthoughts.

## 2. Goals

- Send any HTTP/HTTPS request and inspect the response quickly and clearly.
- Organise requests in collections with folders, environments and variables.
- JavaScript scripting before requests and as tests after them.
- OpenAPI 3.0/3.1 import and export.
- Fast: native app, idle at 0% CPU, never freezes (see §9 for targets).
- Runs on Linux and Windows; macOS builds if it comes nearly free (untested).
- Clean module structure, documented code, easy for newcomers to build.

## 3. Non-goals (first version)

- GraphQL, WebSockets, gRPC, Server-Sent Events.
- Swagger 2.0 import.
- Mock servers, load testing, API monitoring.
- Team sharing, cloud sync, accounts (ever — see anti-goals).
- Postman/Insomnia collection import or script compatibility.

## 4. Anti-goals (failure even if it works)

- The app contacts anything other than the addresses in the user's requests:
  no telemetry, no update check, no account, no "sign in to unlock".
- Collections locked in an opaque database the user can't read, diff or move.
- The UI freezes while a request is in flight or a big response renders.
- A collection received from someone else can read the user's files or reach
  the network through its scripts.
- A codebase newcomers can't find their way around.

## 5. Constraints

- Language: C++20 (existing CMake project `millenium_requester`).
- Platforms: Linux and Windows supported and tested in CI; macOS best effort,
  not tested.
- Licence: **MIT** (chosen by the maintainer). Every dependency must be
  MIT-compatible for distribution; Qt is used under LGPLv3 with dynamic
  linking.
- Contributions: Developer Certificate of Origin sign-off (`Signed-off-by:`),
  no CLA; contributors keep their copyright.
- Fully offline: no network access except the user's own requests.

## 6. Approaches considered

| Approach | Trade-offs | Verdict |
|---|---|---|
| **Qt 6 Widgets** | Ships a classic "Windows" style drawing Win9x/2000 controls identically on all platforms; full widget set (menus with mnemonics, toolbars, splitters, tree, tabs, status bar); accessibility and keyboard nav built in; stylesheets and palettes make skins easy; KSyntaxHighlighting for editors. Cost: large dependency (~30 MB shipped), contributors must install Qt. | **Chosen** |
| Dear ImGui | Tiny, full pixel control. But text editing, forms, accessibility, IME, clipboard all become our job, and it redraws constantly instead of idling. | Rejected |
| FLTK | Small, already Win9x-ish. Basic editor and tree; highlighting and polished editors would be heavy custom work; smaller contributor pool. | Rejected |
| wxWidgets | Uses native controls: on Linux it would look like modern GTK, not Win2000. | Ruled out |
| Electron / web UI | Leaves C++, ships a browser, heavy — the thing users are escaping. | Ruled out |

The maintainer chose Qt after learning it supports multiple looks and is fast.

## 7. User interface

The approved mockup is **Option A, single window with panes**:
https://claude.ai/artifact/GW2Pzba7qhQfEyhDywWNp8 (artboard "A · One window,
panes"). Keep everything shown there.

Main window, top to bottom:

1. Title bar: the operating system's own window frame (decided by the
   maintainer), titled `Millenium Requester - [<collection name>]`. The navy
   gradient appears only on in-app headers (pane headers, dock titles). A
   self-drawn Win2000 frame is a possible later option, not in v1.
2. Menu bar with underlined mnemonics: File, Edit, View, Request, Collection,
   Environment, Tools, Help.
3. Toolbar: New request, Open, Save, | Send, | Import OpenAPI…, Export…;
   right-aligned "Environment:" combo box.
4. Left pane (resizable splitter): "Collections" header and a tree of
   collections → folders → requests. Requests show their method then name
   (`GET  List pets`). Context menu: new request/folder, rename, duplicate,
   delete, run folder, export.
5. Right pane: a **tab strip of open requests** (decided by the maintainer),
   classic tabs styled like the mockup's, each tab showing method + name,
   a modified marker and a close box; middle-click closes; Ctrl+Tab cycles.
   Each tab owns its own request editor, response, in-flight state and
   cancel. Opening a request from the tree focuses its tab if already open.
   Toolbar Send and the status bar refer to the active tab. Open tabs are
   restored on restart. Below the tab strip, a vertical splitter:
   - Request line: method combo, URL field (monospace, `{{var}}` highlighted),
     Send button.
   - Request tabs: Params, Headers (n), Body, Auth, Pre-request Script, Tests.
     Body has None / JSON / Form / Multipart / Raw choices and an editor.
   - Response tabs: Response, Headers (n), Test Results (passed/total),
     Console; on the right of the tab row: Status (coloured), Time, Size.
6. Status bar, sunken sections: message ("Ready"/"Sending…"), active
   environment, open file, "Offline".

Additional windows (classic dialogs): Environment editor, Preferences, Import
OpenAPI wizard, Export dialog, History (dockable list), About.

Editors (body, scripts, response) use KSyntaxHighlighting with line numbers;
JSON responses are pretty-printed by default with a Raw toggle.

### Skins

- Shipped: **Windows 2000** (default: Qt "Windows" style + palette #d4d0c8
  greys, navy gradient title bars where drawable), **Modern Light**,
  **Modern Dark** (Qt "Fusion" style + palettes), **High Contrast**.
- A skin = a folder with a manifest (name, base Qt style, palette) plus an
  optional Qt stylesheet (`.qss`) and an editor colour theme. Users drop
  skins into the skins folder in their config directory.
- Switch from View › Skin, applied live without restart.
- Editor syntax colours follow the skin (KSyntaxHighlighting themes).
- Font family and size are user preferences independent of the skin.

## 8. Features

### 8.1 Requests

- HTTP/1.1 and HTTP/2 over HTTP and HTTPS, any method (including custom).
- Query params (table synced with the URL), headers (table, enable/disable
  per row), bodies: JSON, URL-encoded form, multipart (text and file parts),
  raw text with chosen content type, binary file.
- Auth: none, Basic, Bearer token, API key (header or query); inheritable from
  folder/collection.
- Options per request (with collection defaults): follow redirects, timeout,
  verify TLS on/off, client certificate, proxy (none/system/manual).
- Cookies: a cookie jar per environment, viewable and clearable.
- Response: status, timing breakdown (DNS, connect, TLS, first byte, total),
  size, headers, body (pretty / raw / hex for binary; images previewed).
- Cancel an in-flight request.
- "Copy as curl" for any request.

### 8.2 Variables and environments

- Syntax `{{name}}` anywhere: URL, params, headers, body, auth fields.
- Scopes, highest precedence first: script-local → environment → collection
  → global.
- Environments belong to a collection. Each open collection remembers its own
  active environment; the toolbar combo shows and changes the active
  environment of the collection that owns the current request.
  *(Designer's call.)*
- Every variable has a **stored value** (in the git-tracked YAML, the shared
  default) and an optional **current value** (local only). Values set by
  scripts (`env.set`, `collection.set`, `globals.set`) and values typed as
  "current" in the editor go to the local file, never the tracked one, so
  fetched tokens never end up in git and sending never creates diffs.
  Resolution uses the current value when present, else the stored value.
  *(Designer's call.)*
- Variables can be marked **secret**: they have no stored value at all; the
  value lives only in the local file and is masked in the UI.
- Unresolved variables are highlighted in red in the URL and editors.

### 8.3 Scripting (JavaScript)

- Engine: QuickJS-ng, embedded. Each script run gets a fresh context.
- Hooks: pre-request script and tests (post-response) at collection, folder
  and request level. Run order: collection → folder(s) → request.
- API (our own; no Postman compatibility):
  - `req` — method, url, headers (get/set/remove), body (get/set); writable
    in pre-request, read-only in tests.
  - `res` — status, headers, body text, `json()`, timings (tests only).
  - `env` — `get`, `set`, `unset` on the active environment; `vars` for
    script-local; `collection` and `globals` with the same methods.
  - `test(name, fn)` and `expect(value)` with common matchers
    (`toBe`, `toEqual`, `toContain`, `toMatch`, `toBeTruthy`, …).
  - `console.log/info/warn/error` → Console tab.
  - Utilities: `crypto` (hashes, HMAC, random UUID), `base64`, `Date`.
- Sandbox: no file system, no network, no process access. Default limits:
  5 s wall time and 64 MB memory per script, configurable in Preferences.
- Scripts never run on import; they run only when the user sends a request or
  runs a folder.

### 8.4 Collections and storage

- A collection is a folder on disk the user chooses. Layout:

  ```
  petstore/
    collection.yaml          # name, variables, auth, defaults, scripts refs
    environments/
      local.yaml             # stored values (shared, git-tracked)
      local.local.yaml       # current + secret values; .gitignore'd automatically
    collection.local.yaml    # current values for collection variables
    pets/
      folder.yaml
      list-pets.request.yaml
      create-pet.request.yaml
      create-pet.pre.js      # pre-request script (if any)
      create-pet.test.js     # tests (if any)
  ```

- One human-readable YAML file per request; scripts live in separate `.js`
  files so they diff cleanly and open in any editor. Order within a folder is
  stored in `folder.yaml`.
- A `.gitignore` covering `*.local.yaml` is written into new collections.
- Several collections can be open at once, each a root in the tree. The title
  bar, environment combo and status-bar file follow the collection of the
  current request. "Run" and the cookie jar are per collection + environment.
  *(Designer's call.)*
- Changes save automatically (debounced); no "save?" prompts. Files changed on
  disk by another program reload automatically.
- The app remembers open collections; app-level data (history, preferences,
  globals, recent files) lives in the platform config/data directories.
- History: last N (default 500) sent requests with their responses, browsable
  and re-openable; can be cleared; size-capped.
- Run folder/collection: sends requests in order, shows a results list with
  pass/fail per test.

### 8.5 OpenAPI

- Import 3.0 and 3.1, YAML or JSON, from a file (no URL fetching unless the
  user explicitly asks for a URL — still a user-initiated request).
- Mapping: one folder per tag (untagged → root); one request per operation
  named from `summary` or `operationId`; path/query/header params become
  params/headers with `{{var}}` placeholders; request bodies get example JSON
  generated from schemas (`example` → `examples` → generated from types);
  `servers[0]` becomes collection variable `baseUrl`, all servers become
  environments; security schemes map to auth.
- `$ref` resolution for local references (same file and relative files).
- Export a collection to OpenAPI 3.1 (YAML or JSON): paths, methods, params,
  headers, example bodies, tags from folders. Valid, but simpler than a
  hand-written spec. Re-import of an export should round-trip the structure.

## 9. Performance targets

- Cold start to usable window: < 1 s on a mid-range machine.
- Idle CPU: 0% (no polling, no animations).
- Network I/O and script execution off the UI thread; UI never blocks.
- Responses up to 50 MB open without hanging; syntax highlighting and pretty
  printing are disabled above a configurable size (default 2 MB) with a
  button to force them.
- A 1,000-request collection loads and its tree renders in < 300 ms.

## 10. Architecture

Modules (each a CMake library with its own tests), lower layers know nothing
of higher ones:

| Module | Responsibility | Depends on |
|---|---|---|
| `core` | Data model: Collection, Folder, Request, Environment, Variable, Response; variable resolution | std, nlohmann/json (header-only) |
| `storage` | Read/write collections as YAML + JS files; watch for external changes; history and settings persistence | core, yaml-cpp |
| `http` | Execute requests with libcurl on worker threads; timings, cookies, TLS, proxies; cancel | core, libcurl |
| `scripting` | QuickJS-ng sandbox, the `req`/`res`/`env`/`test`/`expect` API, limits | core, QuickJS-ng |
| `openapi` | Import/export, `$ref` resolution, example generation | core, yaml-cpp, nlohmann/json |
| `ui` | Qt Widgets: main window, dialogs, editors, skins | all above, Qt 6, KSyntaxHighlighting |
| `app` | `main()`, wiring, command-line args | ui |

`core` through `openapi` contain no Qt (core uses nlohmann/json for order-preserving JSON formatting) so they stay testable and reusable
(e.g. a future CLI runner). The UI talks to them through a thin controller
layer and Qt signals.

Dependencies: Qt 6 (≥ 6.5 LTS, LGPLv3, Widgets), KSyntaxHighlighting (MIT),
libcurl (curl licence), QuickJS-ng (MIT), yaml-cpp (MIT), nlohmann/json (MIT),
GoogleTest (BSD-3). All MIT-compatible.

## 11. Project and contributor setup

- `LICENSE` (MIT), `README.md` (what it is, screenshots, install, build on
  Linux and Windows), `CONTRIBUTING.md` (build, test, code style, DCO
  sign-off, PR process), `CODE_OF_CONDUCT.md` (Contributor Covenant),
  `docs/architecture.md` (module map, data flow, where to start).
- Doc comments on every public class and function (Doxygen-style).
- `.clang-format` and `.clang-tidy` enforced in CI.
- Hosting: **GitHub** (decided by the maintainer; public repo).
  GitHub Actions builds and tests on Linux (ubuntu-latest) and Windows
  (windows-latest, MSVC) for every pull request, including those from forks,
  plus format/tidy checks; a macOS job is allowed to fail. Release builds
  (AppImage, Windows zip/installer) are produced by a tag-triggered workflow.
- Tests: unit tests per non-UI module with GoogleTest; storage and OpenAPI
  round-trip tests with fixture files; HTTP tests against a local test server
  started by the test suite (never the internet).
- Releases: Linux AppImage, Windows installer/zip.

### 11.1 Friendly to people and AI agents alike

Requested by the maintainer: anyone should be able to contribute with or
without an AI coding agent. The same docs serve both; nothing is AI-only.

- `AGENTS.md` at the root (with `CLAUDE.md` pointing to it): build and test
  commands, module map, rules that bite (no Qt below `ui`, no network outside
  `http`, DCO sign-off, formatting), and where to find each doc.
- Every module folder has a short `README.md`: what it owns, what it must
  not do, its public entry points, how to test it.
- One-command build and test (`cmake --preset dev && cmake --build --preset
  dev && ctest --preset dev`) via `CMakePresets.json`.
- Small, focused files and public headers that read as the module's contract.
- `docs/file-format.md`, `docs/scripting-api.md` (the `req`/`res`/`env`
  reference users and contributors share), `docs/architecture.md`.
- Issue and PR templates; issues labelled by module and by size
  (`good first issue`), each describing scope and done-criteria so a person
  or an agent can pick it up cold.

## 12. Left to the builder

- How dependencies are fetched (system packages, vcpkg, or CMake
  FetchContent) as long as a newcomer can build with documented steps.
- Exact YAML schema of request/collection files (document it in
  `docs/file-format.md`).
- Internal class design, threading primitives, controller layer shape.
- Exact styling details of the shipped skins beyond the mockup.
- Order of implementation (the plan decides).

# Plan 8: learnability — design

Status: approved by the maintainer 2026-12-23 (order, approach and the parts below). Sub-designs 8b–8d
are outlines; each gets its own short design pass before its plan.

## Intent

v0.1.0 is public. A newcomer who downloads it should be able to learn the app — variables and
scripting above all — without leaving it and without a network connection. Plan 8 adds the help that
makes the existing features discoverable. It adds no new request features.

## Goals

1. **8a Variable autocomplete** — everywhere a `{{var}}` placeholder is resolved, typing `{{` offers
   the variables in scope; every such field colours placeholders and explains them in a tooltip.
2. **8b Manual and in-app help** — a user manual (getting started, requests, variables, scripting
   tutorial, OpenAPI, skins, reference) written once in Markdown, bundled in the app, readable
   offline from the Help menu.
3. **8c Sample requests** — a sample collection the user can open, and a small mock server inside the
   app that the samples send to, so every sample works offline and gives the same answers.
4. **8d GitHub Pages** — the same manual published as a website on each release.

5. **OAuth2 auth (Postman-style)** — added by the maintainer 2026-12-23: a new auth type with its own
   design pass and plan (grant types, Get New Access Token, stored tokens, refresh, inheritance).

Order (maintainer, 2026-12-23): 8a autocomplete + snake_case names, then OAuth2, then 8b manual, 8c
samples and mock server, 8d Pages — one plan, one branch, one PR each. The manual teaches OAuth2;
the mock server serves a fake token endpoint so OAuth2 samples work offline.

## Non-goals

- New request, scripting or import features.
- Autocomplete inside scripts (scripts use `env.get(...)`, not `{{var}}`), or of script-local
  variables (they exist only while a script runs).
- Online help, analytics, update checks, or any network access the user did not ask for.
- A wiki (Pages from the repo's Markdown keeps one source of truth, reviewed in PRs).

## Anti-goals

- Help that goes stale: the manual lives beside the code and states only what the code does; limits
  and messages quoted in it are checked against the code (as AGENTS.md already requires for docs).
- Autocomplete that leaks secrets: a secret's value is never shown in the list or a tooltip.
- A mock server that starts by itself, listens beyond 127.0.0.1, or runs scripts or reads files.

## Constraints (from AGENTS.md and the existing design)

- Qt only in `mr_ui`; the variable list comes from `mr_core` (std only).
- The UI never blocks; the completion list is built from data already in memory.
- Current and secret values live only in `*.local.yaml`; showing the list must not write anything.
- Tests never touch the internet; UI tests use `waitFor` / `FIND`, never `QTRY_*`.
- `///` on every public symbol.

## Approaches considered

- **Samples' target.** Public test sites (cheap, needs internet, third-party dependency); a mock
  server inside the app (offline, deterministic, more code); both via `{{baseUrl}}`. **Chosen by the
  maintainer: the mock server.**
- **Manual source.** One Markdown source bundled in the app and published to Pages (chosen); separate
  in-app text and website (two sources drift); a wiki (outside review, can't ship in the app).
- **Autocomplete widget.** `QCompleter` on each field (simple for line edits, awkward inside
  `{{…}}` in a larger text and in table cells); one shared popup driven by the text before the cursor
  (chosen — the same behaviour in line edits, the body editor and table cell editors).

## 8a Variable autocomplete — design

### Variable names are snake_case (maintainer, 2026-12-23)

- A variable name matches `^[a-z][a-z0-9_]*$` (for example `base_url`, `api_key_2`). There are no
  users yet, so there is no migration.
- **Refused on load:** a collection whose files (stored or local) declare or hold a name outside the
  rule does not open; the error names each bad name and its file. Globals with a bad name are not
  loaded and the Globals dialog will not overwrite the file. Nothing is written. *(Maintainer chose
  "refuse"; controller's call: refuse to open rather than a read-only mode, which the app does not
  have.)*
- **Refused on entry:** the environment, collection and globals editors reject a bad name inline
  (`Use snake_case: lowercase letters, digits and _, starting with a letter`) and keep the row
  unsaved until it is fixed.
- **Scripts:** `env.set`, `env.unset` (and any other API that names a variable) with a bad name
  throw `Variable name "<name>" is not snake_case`; the test fails like any script error.
- **OpenAPI import** creates `base_url`, `bearer_token`, `api_key`, `username`, `password`, and
  converts server-variable names to snake_case (camelCase split into words, every other character
  becomes `_`, repeats collapsed, a leading digit gets `v_`; a clash gets `_2`, `_3`, …). The
  credential-looking-name list in export follows the new names.
- A placeholder whose name is not snake_case (`{{baseUrl}}`) is never resolvable: it is reported as
  an unresolved variable at send and coloured as unresolved.
- `docs/file-format.md`, `docs/scripting-api.md` and `docs/openapi.md` state the rule.

### Where

Every field whose text `core::resolveRequest`, `resolveAuth` or `prepareRequest` resolves:

- URL; Params (name, value); Headers (name, value);
- Body: raw text editor, file path, form and multipart fields (name, value);
- Auth: username, password, token, API key name and value;
- Options: proxy URL, client certificate, client key, key passphrase.

The URL field and the body editor already colour placeholders and show tooltips
(`variable_highlight.h`). 8a adds the same colouring and tooltips to every other field above (table
cells while displayed and while edited), and the completion popup to all of them.

### What the user sees

```
URL  [ https://{{ba|                                 ]
              ┌───────────────────────────────────────────┐
              │ baseUrl     Environment: Local   http://… │
              │ basePath    Collection           /v1      │
              │ bearer      Globals              ••••••   │
              └───────────────────────────────────────────┘
```

- Typing `{{` opens the popup at the cursor; Ctrl+Space opens it when the cursor is inside an
  unclosed `{{…`.
- Each row: name, scope (the same wording as the tooltip: `Environment: <name>`, `Collection`,
  `Globals`, `… (local only)`), value preview (first line, cut to fit). Secrets show `••••••`; a
  declared secret with no value on this machine shows `no value on this machine`, greyed.
- The list holds every name that resolves now (precedence: active environment, collection, globals;
  current values beat stored ones; local-only current values included) plus declared secrets without
  a value (greyed). Each name appears once, with the scope that wins.
- Typing narrows the list: names starting with the typed text first, then names containing it, each
  group in alphabetical order, case-insensitive.
- Enter or Tab inserts the name and `}}` (no second `}}` if the text after the cursor already starts
  with `}}`); Esc closes; typing a character that can't be in a snake_case name closes it. Arrow keys move; the mouse works.
- With no variables, the popup shows one greyed row: `No variables defined — add some in
  Environments`.
- The list reflects the active environment at the moment it opens.

### Rules

- Showing or using the popup never writes a file and never changes a current value.
- Secret values never appear (not in the list, not in tooltips, not in accessibility text).
- The popup appears only on user input in that field — never on open, paste or programmatic text
  changes.
- **Masked fields** (Auth password, token and API key value while hidden; the Options key
  passphrase, always masked): colouring, tooltips and the popup work, but every value preview and
  tooltip value shows `••••••`, as for a secret. Pressing Show on an Auth field lifts this for that
  field only. *(Builder's call, adopted: the safe default.)*
- **Properties dialogs** (folder and collection auth and options) count: they reuse the same auth and
  options editors and their values are resolved at send through inheritance, so they get the same
  colouring, tooltips and popup, with the lookup of the collection being edited (active environment,
  collection, globals). *(Controller's call.)*
- Bodies above the highlight limit are not coloured (existing rule); completion still works there,
  looking only at the text before the cursor on the current line.

### Left to the builder

- The `mr_core` function that lists name → `VariableSource` for all names in scope (sits next to
  `describeVariable`, same precedence; tested in core).
- How the popup attaches to line edits, the code editor and table cell editors (one helper class).
- The table-cell colouring mechanism (an item delegate is the expected route).

## 8b Manual and in-app help — design (maintainer approved 2026-12-23)

### What gets written

- **Chapters** in `docs/manual/`, Markdown, one file each, numbered for order:
  `01-getting-started.md`, `02-requests-and-responses.md`, `03-collections-and-files.md`,
  `04-variables-and-environments.md` (including the `{{` completion list and the snake_case rule),
  `05-auth.md` (including OAuth 2.0), `06-scripting-tutorial.md` (step by step, every example
  copyable and correct against the real API), `07-run-folder.md`, `08-openapi.md`,
  `09-history-and-cookies.md`, `10-skins-and-preferences.md`, `11-keyboard-shortcuts.md`,
  `12-limits-and-troubleshooting.md`, plus `index.md` (the table of contents a reader sees first).
- **Reference section**: the existing `docs/scripting-api.md`, `docs/oauth2.md`, `docs/file-format.md`,
  `docs/openapi.md`, `docs/skins.md` and `docs/history.md` are bundled as they are and linked from the
  chapters, never copied into them (one source for each fact).
- Every limit, message and shortcut a chapter quotes matches the code (AGENTS.md rule). No screenshots
  at first (maintainer's call: they go stale with every skin); diagrams in text where they help.

### The viewer

- **Help › User Manual** (F1) and **Help › Scripting Reference** open one non-modal window
  (`manualWindow`): a contents tree on the left (chapters, then their `##` headings), the page on the
  right, Back and Forward buttons, and a search box.
- Pages are rendered from Markdown with Qt's own Markdown support (`QTextDocument::setMarkdown`,
  CommonMark + GitHub tables). Links between chapters (`other.md`, `other.md#heading`, `#heading`)
  move inside the viewer.
- **Search** covers every bundled page: case-insensitive, plain text (no regex), results list the
  page, the nearest heading and a short snippet; choosing one opens the page at that spot with the
  match selected. Results appear as you type (debounced).
- **F1 is context help**: in the Pre-request Script or Tests tab, or a Properties dialog's script
  editors, it opens the scripting tutorial; in the Auth tab, the auth chapter; elsewhere the index.
- **Safety**: the viewer never loads anything from outside the app. Images come only from the bundled
  resources; a page that names any other image shows its alt text. An `http(s)` link opens in the
  system browser only when clicked; any other scheme (file:, UNC, custom handlers) is refused with
  `This link cannot be opened from the manual`. Same rule in AGENTS.md: "The manual viewer loads only
  bundled pages and images; it opens http(s) links in the browser only when the user clicks them."

### Insert example

- Each script editor (request Pre-request Script and Tests, the Properties dialog's two) gets an
  **Insert example** button with a menu of snippets for that kind of script: check the status, read a
  JSON field, save a value from the response into a variable, chain a token to the next request,
  check the response time (tests); set a header, set a variable, sign a request with HMAC
  (pre-request). Chosen text goes in at the cursor as one undo step; nothing runs.
- The snippets live in one place and the tests run each one against the real scripting engine
  (on a canned request and response) so they can't rot.

### Checks

- A test walks every bundled page: every link to another page or heading resolves, every image is a
  bundled resource, every page is reachable from `index.md`.
- 8d later publishes the same Markdown on GitHub Pages; chapter links are relative so both work.

## 8c Sample requests and mock server — design (maintainer approved 2026-12-24)

### Sample collection

- **File › Open Sample Collection...** asks for an empty or new folder, copies the bundled sample
  collection there (bundled as Qt resources; the bundled copy is never edited) and opens it. A folder
  that is not empty is refused with `Choose an empty folder for the samples`.
- Folders: 1 Basics (GET, POST, PUT, PATCH, DELETE), 2 Query params and headers, 3 Bodies (JSON,
  form, multipart, raw), 4 Auth (Basic, Bearer, API key, OAuth 2.0 Client Credentials and
  Authorization Code), 5 Variables and scripts (tests, chaining a value into the next request),
  6 Cookies and redirects.
- Every sample sends to `{{base_url}}` (snake_case, per 8a). A sample environment `Mock server` sets
  `base_url` to `http://127.0.0.1:8086` and is active after the copy. Fake credentials for the mock
  (e.g. its OAuth client secret) are plain values: they open nothing outside the mock.
- A test sends every sample request against the mock server and every sample's tests pass.

### Mock server

- **Tools › Mock Server** starts and stops it (a checkable action); the status bar shows
  `Mock server: http://127.0.0.1:<port>` while it runs. Off by default; never starts by itself; binds
  127.0.0.1 only; stops when the app quits. Port: default 8086, `Mock server port` in Preferences
  (1024–65535). A busy port: `Port <port> is in use; change it in Preferences`.
- Lives in `mr_http` (Qt-free), built on cpp-httplib (already used by the tests; becomes a shipped
  dependency, listed in `THIRD_PARTY_NOTICES.txt`). Runs on its own threads; the UI never blocks.
- Routes, deterministic:
  - `/anything` and `/anything/...` (every method): echo method, URL, query, headers, body, and the
    parsed JSON or form fields as JSON.
  - `/status/{code}` (100–599), `/delay/{s}` (0–10 s, cancelled when the server stops),
    `/bytes/{n}` (0–1 MB, deterministic bytes), `/json`, `/xml`, `/html`.
  - Auth: `/basic-auth/{user}/{pass}` (401 + `WWW-Authenticate` otherwise), `/bearer` (any bearer
    token; 401 without), `/api-key` (header `X-API-Key: mock-key`).
  - Cookies: `/cookies` (echo), `/cookies/set?name=value` (sets, then 302 to `/cookies`),
    `/cookies/delete?name`.
  - Redirects: `/redirect/{n}` (n ≤ 10), `/redirect-to?url=` only to a path on the mock (anything
    else 400).
  - OAuth 2.0: `/oauth/token` (client_credentials, authorization_code with PKCE S256 check,
    refresh_token; client `mock-client` / `mock-secret`, Basic or body), `/oauth/authorize` (validates
    the parameters and 302s straight back to `redirect_uri` with `code` and `state`; only a loopback
    `redirect_uri`). Tokens expire in 3600 s.
  - `/pets`: in-memory store reset on every start (GET list, POST create returns the id, GET/PUT/
    DELETE `/pets/{id}`), at most 1,000 pets, bodies at most 1 MB.
  - Anything else: 404 with a JSON body listing the routes.
- It runs no scripts, reads and writes no files, and makes no outgoing connections.
- AGENTS.md rule: "The mock server (`mr_http`) is the only other listener the app may open: only
  when the user starts it (Tools › Mock Server), on 127.0.0.1 only; it runs no scripts, touches no
  files and makes no outgoing connections."

### Docs

- A manual chapter `13-samples-and-mock-server.md` (route table, the sample folders, the port), listed
  in `index.md`; README and AGENTS updated.

## 8d GitHub Pages — outline (deferred by the maintainer 2026-12-24; not part of Plan 8)

- A workflow builds a static site from `docs/manual/` (plus the scripting reference) and publishes
  it to GitHub Pages on each `v*` tag; PRs that touch the manual build it without publishing.
- Short design pass before the plan: site generator, theme, versioning (latest only is the default).

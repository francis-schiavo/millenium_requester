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

Order: 8a, 8b, 8c, 8d — one plan, one branch, one PR each.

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
  with `}}`); Esc closes; typing a character that can't be in a name (anything but letters, digits,
  `_`, `-`, `.`) closes it. Arrow keys move; the mouse works.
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
- Names that contain characters outside letters, digits, `_`, `-` and `.` (names are not validated)
  are still listed and inserted as they are; typing such a character closes the popup, so they are
  reached by the arrow keys or the mouse. *(Controller's call.)*
- Bodies above the highlight limit are not coloured (existing rule); completion still works there,
  looking only at the text before the cursor on the current line.

### Left to the builder

- The `mr_core` function that lists name → `VariableSource` for all names in scope (sits next to
  `describeVariable`, same precedence; tested in core).
- How the popup attaches to line edits, the code editor and table cell editors (one helper class).
- The table-cell colouring mechanism (an item delegate is the expected route).

## 8b Manual and in-app help — outline

- Markdown chapters under `docs/manual/`, the scripting chapter a step-by-step tutorial with copyable
  examples; `docs/scripting-api.md` stays the reference and is linked.
- Bundled as Qt resources; Help › User Manual opens a viewer (table of contents, search, links between
  chapters, images); Help › Scripting Reference opens the reference. Scripts get an Insert example
  button.
- The viewer never loads remote content (images and links to `http(s)` open in the system browser
  only when clicked).
- Short design pass before the plan: viewer widget, search scope, how chapters map to Pages.

## 8c Sample requests and mock server — outline

- File › Open Sample Collection copies the bundled sample collection to a folder the user picks
  (never edits the bundled copy) and opens it. Covers basics, query params, headers, JSON and form
  bodies, auth, variables and environments, and scripts with tests.
- Samples send to `{{baseUrl}}`, which a sample environment sets to the mock server's address.
- The mock server: in-app, 127.0.0.1 only, off by default, started and stopped by the user (Tools ›
  Mock Server, status in the status bar), fixed routes with deterministic answers (echo, status codes,
  delays, auth checks, JSON and form handling, cookies, redirects). It runs no scripts and reads no
  user files.
- This needs a new AGENTS.md rule: the mock server is the one listener the app may open, and only
  when the user starts it. Short design pass before the plan: route list, port choice, library.

## 8d GitHub Pages — outline

- A workflow builds a static site from `docs/manual/` (plus the scripting reference) and publishes
  it to GitHub Pages on each `v*` tag; PRs that touch the manual build it without publishing.
- Short design pass before the plan: site generator, theme, versioning (latest only is the default).

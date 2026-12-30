# Folder variables: design

Date: 2026-12-30. Status: written by Claude under the maintainer's standing approval (they chose
the two key rules below and allowed the rest to be Claude's calls). Release: 0.5.0, branch
`rest-resources`, with New Resource and the namespaced variable names.

## Intent

Let a folder hold its own variables, so a value like `categories:last_id` can belong to a version
folder (`v1`) and a duplicated `v2` gets its own. Today the only scopes are script-local,
environment, collection and global, so `v1` and `v2` share every id.

## Decisions by the maintainer

- **Precedence:** script-local › folders (nearest first) › environment › collection › global. The
  most specific place wins, so an environment never hides a folder's value.
- **`folder.set(name, value)`** writes to the nearest folder above the request that declares
  `name`; if none does, to the request's own folder as a local-only value (italic row with
  Declare, as for other scopes).

## Goals

- A folder declares variables (stored values in `folder.yaml`, tracked) and has current values
  (`folder.local.yaml` in its directory, git-ignored by the existing `*.local.yaml` rule).
- Every place that resolves or shows variables for a request (send, Copy as curl, highlight, hover,
  autocomplete, missing-secret checks, Run Folder) uses the folders above that request.
- Scripts get a `folder` store with `get`, `set`, `unset`.
- A folder's Properties dialog gets a **Variables** tab.
- New Resource declares its variable on the version folder when there is one.

## Non-goals

- Variables on requests.
- Folder variables in OpenAPI export (folders export no variables; the doc says so).
- Changing the environment editor (it keeps environment and collection variables).

## Anti-goals

- A current value or a secret's value in a tracked file. Sending, typing a current value or a
  script's `folder.set` must leave every tracked file byte-identical.
- Deleting or overwriting a `folder.local.yaml` the app cannot parse.
- Scripts running anywhere they do not run today.

## Approaches

| | Approach | Trade-offs |
|---|---|---|
| **A (picked)** | Folder scopes as a list in `ScopeValues` (outermost to innermost), built from the request's folder path; current values in `LocalState::folders` keyed by folder path. | One model for every caller; the request path is the only new input. Every scope function gains a folder-path parameter. |
| B | Treat each folder as an extra "environment". | Reuses the environment code, but environments are chosen, not nested; precedence and `folder.set` rules do not fit. |
| C | Flatten folder values into the collection scope per send. | Small change, but nothing could show where a value comes from, and `folder.set` could not find its folder. |

## Design

### Model (`mr_core`)

- `Folder::variables` (`std::vector<Variable>`); the root folder's stays empty (collection
  variables remain `Collection::variables`).
- `LocalState::folders`: `std::map<std::string, LocalValues>` keyed by the folder's slug path
  joined with `/` (`v1`, `v1/categories`).
- `ScopeValues::folders`: `std::vector<FolderScope>` from the outermost folder to the innermost,
  `FolderScope{ItemPath path; std::string name; VariableMap values; std::vector<std::string>
  declared}`. Values follow the existing rule (current beats stored, even `""`; a secret without a
  current value is absent; local-only current values are kept).
- The scope functions (`scopeValues`, `buildScopes`, `missingSecrets`, `describeVariable`,
  `listVariables`, `applyEdit`) take the path of the folder holding the request
  (`const ItemPath& folder`, `{}` for a request at the collection root or a scratch tab).
  `toScopes` pushes globals, collection, environment, then folders outer to inner, then local.
- `describeVariable` / `listVariables` scope text for a folder: `Folder: <name>` (plus
  `" (local only)"` as for the others).
- `EditScope::Folder`; `VariableEdit` gains `ItemPath folder` (used only for `Folder`).

### Storage (`mr_storage`)

- `folder.yaml` gains `variables:` with the same shape as in `collection.yaml`; written only when
  not empty, so existing files stay byte-identical.
- `<folder>/folder.local.yaml` holds current values, same shape as `collection.local.yaml`.
  `loadCollection` reads them into `LocalState::folders`; `saveLocal` writes only the ones that
  changed and never writes into a folder directory that does not exist. Unparseable or bad-name
  files are treated like the other local files (kept, never overwritten; bad names refuse the load
  with the existing message naming `<folder>/folder.local.yaml`).
- Rename and move of a folder move the file with the directory; the session re-keys
  `LocalState::folders` (the folder and everything below it). Delete removes it with the
  directory (the app wrote it). Duplicate copies the stored variables (part of `Folder`) and not
  the current values.
- The watcher and save cache treat `folder.local.yaml` like the other local files.

### Scripting (`mr_scripting`)

- New store `folder` with `get`, `set`, `unset`. `get` returns the effective value from the folder
  scopes (nearest first). `set`/`unset` pick the target per the maintainer's rule above. With no
  folder above the request (root or scratch tab), `set` and `unset` throw
  `Error: no folder holds this request`; `get` returns `undefined`.
- The edits come back as `VariableEdit{Folder, name, value, folder}` and are saved to that
  folder's `folder.local.yaml` when the send ends, like other current values.
- `docs/scripting-api.md` lists `folder` in the stores table and the precedence line.

### UI (`mr_ui`)

- Properties of a folder: a **Variables** tab with the variable table used for the collection
  (name, value, current value, secret, italic local-only rows with Declare). Apply writes
  `folder.yaml` (stored) and `folder.local.yaml` (current) through the session.
- Highlight, hover, autocomplete, send, Copy as curl and the runner pass the request's folder
  path to the scope functions.

### New Resource

- With a version folder: the variable is declared on the version folder (not the collection) and
  the create script uses `folder.set('<base>:last_id', ...)`. `v1` and a duplicated `v2` then keep
  separate ids. The environment-clash note no longer applies there (folders beat environments).
- Without a version folder: unchanged (collection variable, `collection.set`).

### Rules and docs

- `AGENTS.md`: precedence line becomes script-local, folders (nearest first), environment,
  collection, global; current values live only in `*.local.yaml` including `folder.local.yaml`.
- `docs/file-format.md` (folder.yaml `variables:`, `folder.local.yaml`), `docs/scripting-api.md`,
  manual chapters 04 (scopes, precedence, folder Variables tab) and 03 (New Resource uses
  `folder.set` with a version folder), `docs/openapi.md` (export ignores folder variables),
  `docs/architecture.md` (scope stack).

## Testing

- core: precedence (folder beats environment, inner folder beats outer), local-only folder
  values, describe/list wording, `applyEdit` for Folder.
- storage: round trip of folder variables and `folder.local.yaml`; `folder.yaml` without
  variables unchanged; bad names refuse; unparseable local file kept.
- scripting: `folder.get/set/unset` target rules; root request throws.
- ui: Properties Variables tab saves both files; send resolves `{{x}}` from a folder; rename and
  move keep current values; duplicate copies stored, not current; New Resource with a version
  declares on `v1` and the script uses `folder.set`; a send leaves tracked files byte-identical.

## Left to the builder

- Exact names of new helpers and the order of parameters (keep them consistent across the scope
  functions).
- How the Properties dialog reuses the variable table widget.

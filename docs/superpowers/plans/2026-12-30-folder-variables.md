# Folder Variables Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Folders hold variables (stored in `folder.yaml`, current values in `folder.local.yaml`)
that beat environments, with a `folder` script store, a Variables tab in folder Properties, and
New Resource declaring its id on the version folder.

**Architecture:** `mr_core`'s scope functions gain a trailing `const ItemPath& folder = {}` (the
folder holding the request); folder scopes are views placed before the environment in the existing
`scopeViews` list. Storage reads and writes the new fields and files; scripting adds store 4;
the UI passes the request's folder path everywhere it resolves variables.

**Tech Stack:** C++20, Qt 6, yaml-cpp, QuickJS-ng, GoogleTest.

**Spec:** `docs/superpowers/specs/2026-12-30-folder-variables-design.md`

## Global Constraints

- Precedence: script-local › folders (nearest first) › environment › collection › global.
- `folder.set/unset` target: nearest folder declaring the name, else nearest folder holding a
  local-only value for it, else the request's own folder; `unset` with no folder holding it does
  nothing. No folder above the request: `set`/`unset` throw `Error: no folder holds this request`,
  `get` returns `undefined`.
- Scope label `Folder: <name>`; local-only adds ` (local only)`.
- `folder.yaml` writes `variables:` only when non-empty (existing files byte-identical).
- Current values only in `*.local.yaml`; sending and `folder.set` leave tracked files byte-identical.
- No Qt below `mr_ui`; `///` on every public item; `git commit -s`; UI tests use `waitFor`/`FIND`.
- Missing folder secret message: `Secret variable "<name>" has no value on this machine; set its
  current value in the folder's Properties › Variables`.
- Dropped folder edit message: `Not saved: the folder of "<name>" changed during the send`.

## Review Focus

1. A request two folders deep where both folders declare the same name: the inner one wins in
   send, hover and autocomplete. → Task 1 `InnerFolderBeatsOuter`, Task 4 `SendUsesFolderValue`.
2. Rename or move a folder that has current values: they follow (file moves with the directory and
   the in-memory key is updated). → Task 4 `RenameKeepsFolderCurrentValues`.
3. Duplicate a folder with current values: stored values copied, current values not. → Task 4
   `DuplicateCopiesStoredNotCurrent`.
4. An unparseable `folder.local.yaml`: the collection opens (warning), the file is never
   overwritten. → Task 2 `BrokenFolderLocalIsKept`.
5. A `folder.set` during a send leaves `folder.yaml` and every tracked file byte-identical. →
   Task 4 `FolderSetKeepsTrackedFiles`.

---

### Task 1: Core model and scope functions

**Files:** Modify `src/core/include/mr/core/collection.h`, `src/core/include/mr/core/environment.h`,
`src/core/src/environment.cpp`, `src/core/src/collection.cpp` (if a helper fits there). Test:
`tests/core/environment_test.cpp`.

**Interfaces (produces):**
- `Folder::variables` (`std::vector<Variable>`).
- `LocalState::folders` (`std::map<std::string, LocalValues, std::less<>>`), key = `folderKey(path)`.
- `std::string folderKey(const ItemPath& path)` — slugs joined with `/`.
- `struct FolderScope { ItemPath path; std::string name; VariableMap values; std::vector<std::string> declared; std::vector<std::string> localOnly; };`
- `ScopeValues::folders` (`std::vector<FolderScope>`, outermost first).
- `EditScope::Folder`; `VariableEdit::folder` (`ItemPath`, only for Folder; keep `operator==`).
- Every scope function (`scopeValues`, `buildScopes`, `missingSecrets`, `describeVariable`,
  `listVariables`, `applyEdit`) gains a trailing `const ItemPath& folder = {}` (for
  `buildScopes`, after `scriptLocal`), so existing calls compile unchanged.
- `toScopes` pushes globals, collection, environment, folders (outer → inner), local.

- [ ] **Step 1: Failing tests:** `FolderBeatsEnvironment`, `InnerFolderBeatsOuter`,
  `FolderLocalOnlyValue` (current value without declaration resolves, label
  `Folder: v1 (local only)`), `DescribeFolderLabel` (`Folder: v1`), `ListIncludesFolder`,
  `MissingFolderSecret`, `ApplyEditFolder` (set and unset falling back to the stored value),
  `NoFolderPathIgnoresFolders`.
- [ ] **Step 2:** build → fails to compile.
- [ ] **Step 3:** implement: folder views (innermost first) come first in `scopeViews`; use the
  folder display names; `scopeValues` fills `folders` outer → inner with `declared`/`localOnly`.
- [ ] **Step 4:** `ctest --preset dev -R "Environment|Variables"` → pass; full suite green.
- [ ] **Step 5:** commit `core: folder variables in the scope model`.

### Task 2: Storage

**Files:** `src/storage/src/format.cpp` (folder yaml), `src/storage/src/store.cpp` (load, save,
`planRemoval`), `src/storage/src/store_env.cpp` (local files per folder, `.gitignore`),
`src/storage/src/variable_names.*` (name check covers folder variables and
`<folder>/folder.local.yaml`), `store.h` docs. Tests: `tests/storage/format_test.cpp` (or the file
holding folder yaml tests), `tests/storage/store_test.cpp`.

**Interfaces:** consumes Task 1. `loadCollection` fills `Folder::variables` and
`LoadResult::local.folders`; `saveLocal` writes `folder.local.yaml` per key that changed and only
into an existing folder directory; `saveCollection` writes `variables:` in `folder.yaml`.

- [ ] **Step 1: Failing tests:** `FolderVariablesRoundTrip` (stored + secret + current values),
  `FolderYamlWithoutVariablesUnchanged` (bytes equal to before), `BadFolderVariableNameRefusesLoad`
  (message names `pets/folder.yaml` / `pets/folder.local.yaml`), `BrokenFolderLocalIsKept`
  (warning, bytes unchanged after a save), `DeleteFolderRemovesItsLocalFile`.
- [ ] **Step 2:** run → fail. **Step 3:** implement. **Step 4:** full suite green.
- [ ] **Step 5:** commit `storage: folder variables and folder.local.yaml`.

### Task 3: Scripting `folder` store

**Files:** `src/scripting/src/api_vars.cpp`, `src/scripting/src/api_internal.h`,
`src/scripting/include/mr/scripting/api.h` (doc comments), `docs/scripting-api.md`. Test:
`tests/scripting/api_test.cpp`.

**Interfaces:** consumes `ScopeValues::folders`, `VariableEdit::folder`. Store index 4 in the glue
(`globalThis.folder = makeVars(4, false)`); edit keys include the folder key.

- [ ] **Step 1: Failing tests:** `FolderGetNearest`, `FolderSetDeclaredTarget` (inner request,
  outer declares → edit on outer), `FolderSetLocalOnlyTarget`, `FolderSetFallsBackToOwnFolder`,
  `FolderUnsetNoHolderDoesNothing`, `FolderAtRootThrows` (`Error: no folder holds this request`),
  `FolderSetVisibleToLaterScript` (same send).
- [ ] **Step 2–4:** run red, implement, run green + full suite.
- [ ] **Step 5:** docs: stores table row `folder`, precedence line, the error. Commit
  `scripting: folder store`.

### Task 4: Session and wiring

**Files:** `src/ui/src/collection_session_env.cpp` (`applyVariableEdits` Folder edits; drop with
the message when the folder is gone), `src/ui/include/mr/ui/collection_session.h` (new
`bool updateFolderVariables(const core::ItemPath& folder, std::vector<core::Variable> variables)`
and `bool setFolderCurrentValue(const core::ItemPath& folder, const std::string& name, const
std::optional<std::string>& value)`), `src/ui/src/collection_session.cpp` (rename/move re-key
`local_.folders` for the folder and below; duplicate never copies current values),
`src/ui/src/collection_session_watch.cpp` (`folder.local.yaml` accepted and taken in),
`src/ui/src/collection_wiring.cpp` (`fillScopes`, `lookupFor`, `listerFor` take the request's
folder path; secrets of folders counted), `src/ui/src/collection_wiring_run.cpp` (runner),
`src/ui/src/collection_wiring_scripts.cpp`, `src/ui/src/send_prepare.cpp` (folder secret
message). Tests: `tests/ui/session_environment_test.cpp`, `tests/ui/script_send_test.cpp`,
`tests/ui/environment_send_test.cpp`.

- [ ] **Step 1: Failing tests:** `SendUsesFolderValue`, `FolderSetSavesFolderLocal`,
  `FolderSetKeepsTrackedFiles`, `RenameKeepsFolderCurrentValues`, `MoveKeepsFolderCurrentValues`,
  `DuplicateCopiesStoredNotCurrent`, `FolderEditDroppedWhenFolderGone`, `MissingFolderSecretMessage`,
  `RunnerUsesEachRequestsFolder`, `OutsideEditOfFolderLocalReloads`.
- [ ] **Step 2–4:** red, implement, green + full suite.
- [ ] **Step 5:** commit `ui: folder variables in sessions, sends and runs`.

### Task 5: Properties Variables tab, New Resource, docs

**Files:** `src/ui/src/properties_dialog.cpp` / `.h` (Variables tab for folders, hidden for the
collection; reuses the variable table; Apply calls the Task 4 session functions),
`src/core/src/resource.cpp` / `.h` (`GeneratedResource::variableOnFolder` true with a version
folder; create script uses `folder.set` then), `src/ui/src/collection_tree.cpp` (`newResource`
declares on the version folder: new folder → `Folder::variables`; existing → 
`updateFolderVariables` appending; environment note only without a version), manual 03, 04,
`docs/file-format.md`, `docs/openapi.md`, `docs/architecture.md`, `AGENTS.md` precedence line,
`src/core/README.md`. Tests: `tests/ui/properties_dialog_test.cpp` or the existing properties
tests, `tests/core/resource_test.cpp`, `tests/ui/collection_tree_test.cpp`.

- [ ] **Step 1: Failing tests:** `FolderPropertiesHasVariablesTab` (and none for the collection),
  `FolderVariablesTabSaves` (stored to `folder.yaml`, current to `folder.local.yaml`),
  `VersionResourceUsesFolderSet`, `NewResourceDeclaresOnVersionFolder` (new and existing `v1`;
  `collection.yaml` unchanged), `NoVersionKeepsCollection`.
- [ ] **Step 2–4:** red, implement, green + full suite + manual tests.
- [ ] **Step 5:** commit `ui: folder Variables tab; New Resource uses folder variables; docs`.

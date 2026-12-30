# New Resource Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A tree command **New Resource...** that turns one REST path (`/api/v1/categories`) into a
folder of five wired requests (list, create, show, update, delete), with an optional version folder
(`v1`) whose name the URLs read through `{{ParentDir(1)}}`.

**Architecture:** First the variable name rule gains one optional namespace (`categories:last_id`).
Then a pure, Qt-free generator in `mr_core` (`resource.h`) reads the path and builds the
`core::Folder` plus the variable to declare. A private dialog in `mr_ui` edits the suggestions and
shows refusals. `CollectionTree` adds the action and saves through the existing
`CollectionSession::importFolder` (one save, slugs from `namesInUse`, rollback on failure).

**Tech Stack:** C++20, Qt 6 Widgets, GoogleTest, nlohmann/json (for quoting the id field into JS).

**Spec:** `docs/superpowers/specs/2026-12-30-resource-folder-design.md`

## Global Constraints

- No Qt in `mr_core`; `resource.h` uses only std and nlohmann/json. Namespace `mr::core`.
- Every public class and function has a `///` doc comment; naming per `.clang-tidy`.
- No script runs when the folder is made (scripts run only on send or run).
- Variable names pass `core::isValidVariableName`, which after Task 0 is
  `^[a-z][a-z0-9_]*(:[a-z][a-z0-9_]*)?$` (one namespace at most). Breaking older app versions is
  accepted by the maintainer.
- Version segment: the first segment matching `^v[0-9]+$` that is not the last segment.
- Variable: `<base>:last_id`, declared at collection scope with an empty stored value.
- Every message quoted in the manual matches the code.
- UI tests use `tests/support/qt_wait.h` (`waitFor`, `FIND`); never `QTRY_*`.
- Commit with `git commit -s`; branch `new-resource`, one PR for the plan.

## Review Focus

1. A full URL (`https://api.example.com/v2/users`) or `{{base_url}}/api/v1/categories`: base name
   from the last real segment, scheme and host untouched, version still found. → Task 1 test
   `FullUrlAndPlaceholderPrefix`.
2. A trailing slash (`/api/v1/categories/`) must not give an empty base name or `//{{id}}` URLs. →
   Task 1 test `TrailingSlashIsIgnored`.
3. An environment that already declares the variable: environment beats collection, so
   `collection.set` would never win. The variable is then not declared again and the dialog says
   so in its note. → Task 3 test `EnvironmentDeclaredVariableIsNotRedeclared`.
4. An id field with quotes or spaces (`"my id"`) must not break the script: it is quoted as a JSON
   string. → Task 1 test `IdFieldIsQuotedIntoScript`.
5. Right-clicking a folder that already has a `v1` child: the resource goes into that `v1`, no
   `v1-2` folder. → Task 3 test `ReusesExistingVersionFolder`.

---

### Task 0: Variable names may have one namespace

**Files:**
- Modify: `src/core/src/variables.cpp`, `src/core/include/mr/core/variables.h`,
  `src/ui/src/variable_completer.cpp` (and `.h` doc comment), `AGENTS.md`, `src/core/README.md`,
  `docs/file-format.md`, `docs/scripting-api.md`, `docs/manual/04-variables-and-environments.md`,
  `docs/manual/12-limits-and-troubleshooting.md`, and any other file `grep -rn "snake_case\|a-z0-9_"
  src docs tests` shows quoting the rule (not old specs and plans under `docs/superpowers/`)
- Test: `tests/core/variables_test.cpp`, `tests/storage/store_test.cpp`,
  `tests/scripting/api_test.cpp`, `tests/ui/variable_completer_test.cpp`

**Interfaces:**
- Produces: `bool isValidVariableName(std::string_view)` matching
  `^[a-z][a-z0-9_]*(:[a-z][a-z0-9_]*)?$`; `kVariableNameRule` =
  `Use snake_case: lowercase letters, digits and _, starting with a letter, with at most one
  namespace before a colon (categories:last_id)`. Refusal messages keep their wording
  (`Variable name "<name>" is not snake_case`); the docs define snake_case names as including the
  optional namespace.

- [ ] **Step 1: Write failing tests:**
  - `variables_test` `NamespacedNames`: valid `categories:last_id`, `a:b`, `a1_x:y2`; invalid
    `:x`, `x:`, `a:b:c`, `A:b`, `a:B`, `a::b`, `1a:b`, `a:1b`. Resolution: `{{categories:last_id}}`
    resolves from a scope holding that name.
  - `store_test` `NamespacedVariableRoundTrips`: a collection variable, an environment variable
    and a current value named `categories:last_id` save and load unchanged (YAML quoting of `:`).
  - `api_test` `NamespacedSetAndGet`: `collection.set('categories:last_id','7')` then
    `collection.get(...)` gives `'7'`; `collection.set('a:b:c','1')` throws `Error: Variable name
    "a:b:c" is not snake_case`.
  - `variable_completer_test`: typing `{{categories:` keeps the popup open and offers
    `categories:last_id`.
- [ ] **Step 2: Run** `cmake --build --preset dev && ctest --preset dev -R
  "Namespaced|VariableCompleter"` → fail.
- [ ] **Step 3: Implement:** the rule in `isValidVariableName`, the rule text, `:` as a name
  character in the completer's typed-name scan.
- [ ] **Step 4: Run** → pass; then the full suite (`ctest --preset dev`) to catch tests that
  assert the old rule text, and update them to the new text.
- [ ] **Step 5: Docs:** replace each quoted rule (`^[a-z][a-z0-9_]*$` and the rule sentence) with
  the new one; `AGENTS.md` line becomes `Variable names are snake_case with at most one namespace
  (core::isValidVariableName, e.g. categories:last_id); ...` keeping the rest of that bullet.
  Run `ctest --preset dev -R Manual`.
- [ ] **Step 6: Commit** `core: variable names may have one namespace (categories:last_id)`.

### Task 1: Generator in `mr_core`

**Files:**
- Create: `src/core/include/mr/core/resource.h`, `src/core/src/resource.cpp`
- Modify: `src/core/CMakeLists.txt` (add `src/resource.cpp`), `tests/CMakeLists.txt` (add
  `core/resource_test.cpp` to `mr_core_tests`), `src/core/README.md` (one line under entry points)
- Test: `tests/core/resource_test.cpp`

**Interfaces:**
- Produces (namespace `mr::core`):

```cpp
/// What New Resource suggests for a typed path.
struct ResourceGuess {
    std::string folderName;              // last real segment as typed, e.g. "blog-posts"
    std::string variable;                // "blog_posts:last_id"; "" when no base name
    std::optional<std::string> version;  // "v1" when found
};
/// The choices of the New Resource dialog.
struct ResourceOptions {
    std::string path;
    std::string folderName;
    std::string variable;
    std::string idField = "id";
    bool useVersionFolder = true;  // ignored when the path has no version
};
/// What to add: the resource folder, the version folder to hold it (nullopt: add it directly),
/// and the variable to declare.
struct GeneratedResource {
    Folder resource;
    std::optional<std::string> versionFolder;
    Variable variable;
};
ResourceGuess guessResource(std::string_view path);
/// One-line reason the options cannot be used; "" when they can.
std::string resourceRefusal(const ResourceOptions& options);
/// Requires resourceRefusal(options).empty().
GeneratedResource makeResource(const ResourceOptions& options);
```

Rules (from the spec, exact):
- Segments: split the path on `/`; trailing `/` dropped. A segment containing `{{` is a placeholder.
  The base segment is the last non-empty, non-placeholder segment.
- Base name: base segment lowercased (ASCII), `-` and `.` → `_`, other chars outside `[a-z0-9_]`
  dropped. `variable = base + ":last_id"`, or `""` when base is empty or the result fails
  `isValidVariableName`. (So the base needs a leading letter: `/2fa` gives `""`.)
- With a version and `useVersionFolder`, that one segment becomes `{{ParentDir(1)}}` in every URL
  and `versionFolder` is the segment as typed.
- Requests in order, `slug == name`: `list` GET `<p>`, `create` POST `<p>` (Json body `{}`), `show`
  GET `<p>/{{<var>}}`, `update` PATCH `<p>/{{<var>}}` (Json body `{}`), `delete` DELETE
  `<p>/{{<var>}}`; `<p>` is the path (trailing `/` dropped, version replaced). Auth and options
  default (Inherit). `resource.order` lists the five slugs; `resource.slug = slugify(folderName)`.
- Every tests script starts with:

```js
test('status is 2xx', () => {
  expect(res.status).toBeGreaterThanOrEqual(200);
  expect(res.status).toBeLessThan(300);
});
```

  and `create` adds (`<f>` = id field as a JSON string via `nlohmann::json(idField).dump()`,
  `<v>` = variable):

```js
if (res.status >= 200 && res.status < 300) {
  test('create returned ' + <f>, () => {
    const id = res.json()[<f>];
    expect(id === undefined || id === null).toBe(false);
    collection.set('<v>', String(id));
  });
}
```

- Refusals, in this order: path empty after trim → `Type the resource path, for example
  /api/v1/categories`; path has `?` or `#` → `The path must not have a query or fragment`; no base
  segment → `The path needs a resource name, for example /categories`; folder name empty after
  trim → `Type a folder name`; variable invalid → `Variable name "<v>" is not snake_case`; id field
  empty → `Type the ID field, for example id`.

- [ ] **Step 1: Write failing tests** in `tests/core/resource_test.cpp`:
  - `GuessFromPlainPath`: `/api/v1/categories` → folderName `categories`, variable
    `categories:last_id`, version `v1`.
  - `GuessNormalisesBaseName`: `/blog-posts` → `blog-posts`, `blog_posts:last_id`, no version;
    `/api/v1.2/x.y` → version nullopt (not `^v[0-9]+$`), variable `x_y:last_id`.
  - `LastSegmentIsNeverTheVersion`: `/api/v1` → version nullopt, variable `v1:last_id`.
  - `FullUrlAndPlaceholderPrefix`: `https://api.example.com/v2/users` → version `v2`, list URL
    `https://api.example.com/{{ParentDir(1)}}/users`; `{{base_url}}/api/v1/categories` → show URL
    `{{base_url}}/api/{{ParentDir(1)}}/categories/{{categories:last_id}}`.
  - `TrailingSlashIsIgnored`: `/api/v1/categories/` → folderName `categories`, show URL ends
    `/categories/{{categories:last_id}}`.
  - `NestedPlaceholderPath`: `/users/{{users:last_id}}/posts` → folderName `posts`, list URL as
    typed.
  - `FiveRequestsInOrder`: names, methods, bodies (`Json`, text `{}` for create and update, `None`
    otherwise), `order == {"list","create","show","update","delete"}`.
  - `VersionFolderOffKeepsPath`: `useVersionFolder=false` → `versionFolder` nullopt, URLs contain
    `/v1/`.
  - `ScriptsMatchSpec`: every `testScript` starts with the 2xx block; only create contains
    `collection.set('categories:last_id', String(id));`.
  - `IdFieldIsQuotedIntoScript`: idField `my "id"` → create script contains
    `res.json()["my \"id\""]`.
  - `VariableIsDeclaredEmpty`: `variable == Variable{"categories:last_id", "", false}`.
  - `Refusals`: each message above for its input, and `""` for valid options.
- [ ] **Step 2: Run** `cmake --build --preset dev && ctest --preset dev -R Resource` → fails to
  compile (`resource.h` missing).
- [ ] **Step 3: Implement** `guessResource`, `resourceRefusal`, `makeResource` in
  `src/core/src/resource.cpp`, with `///` comments in the header.
- [ ] **Step 4: Run** the same command → all `Resource*` tests pass.
- [ ] **Step 5: Commit** `core: generator for New Resource folders` (`git commit -s`).

### Task 2: New Resource dialog

**Files:**
- Create: `src/ui/src/new_resource_dialog.h`, `src/ui/src/new_resource_dialog.cpp`
- Modify: `src/ui/CMakeLists.txt` (list both), `tests/CMakeLists.txt` (add
  `ui/new_resource_test.cpp` to `mr_ui_tests`)
- Test: `tests/ui/new_resource_test.cpp`

**Interfaces:**
- Consumes: Task 0 rule; Task 1 `guessResource`, `resourceRefusal`, `ResourceOptions`.
- Produces: `mr::ui::detail::NewResourceDialog : QDialog` (title `New Resource`, object name
  `newResourceDialog`), constructor `NewResourceDialog(QWidget* parent = nullptr)`, accessor
  `[[nodiscard]] core::ResourceOptions options() const`, and
  `void setVariableNote(const QString& note)` (shown under the fields, empty hides it).

Widgets (object names): `resourcePath`, `resourceVersion` (checkbox, text `Version folder: <v>
(URLs use {{ParentDir(1)}})`, hidden when no version), `resourceFolderName`, `resourceVariable`,
`resourceIdField` (default `id`), `resourcePreview` (label `Will create: GET list · POST create ·
GET show · PATCH update · DELETE delete`), `resourceReason` (refusal text, hidden when empty),
`resourceCreateButton` (`Create`, default button, enabled only when `resourceRefusal` is empty),
and a Cancel button.

Behaviour: on each path edit, folder name and variable take the guess **unless the user has edited
that field** since (track per field; typing it back to the guess makes it follow again is not
needed). The version checkbox is checked whenever a new version text appears.

- [ ] **Step 1: Write failing tests** (`waitFor`, `FIND`):
  - `FillsFromPath`: type `/api/v1/categories` → folder `categories`, variable
    `categories:last_id`, version box visible and checked, Create enabled.
  - `EditedFieldsStayPut`: edit variable to `cat_id`, then change the path to `/api/v1/tags` →
    variable stays `cat_id`, folder becomes `tags`.
  - `RefusalDisablesCreate`: empty path → reason `Type the resource path, for example
    /api/v1/categories`, Create disabled; variable `Cat` → `Variable name "Cat" is not
    snake_case`.
  - `NoVersionHidesBox`: `/categories` → box hidden; `options().useVersionFolder` irrelevant.
  - `OptionsReflectFields`: `options()` returns the typed values.
- [ ] **Step 2: Run** `ctest --preset dev -R NewResource` → fails to compile.
- [ ] **Step 3: Implement** the dialog (form layout like the sketch in the spec).
- [ ] **Step 4: Run** → pass.
- [ ] **Step 5: Commit** `ui: New Resource dialog`.

### Task 3: Tree command, save, manual

**Files:**
- Modify: `src/ui/include/mr/ui/collection_tree.h`, `src/ui/src/collection_tree_menu.cpp`,
  `src/ui/src/collection_tree.cpp`, `docs/manual/03-collections-and-files.md`, `src/ui/README.md`
- Test: `tests/ui/collection_tree_test.cpp`

**Interfaces:**
- Consumes: Task 1 `makeResource`, `GeneratedResource`; Task 2 `NewResourceDialog`;
  `CollectionSession::importFolder(parent, folder, variables)`.
- Produces: action `newResourceAction_` (text `New Re&source...`, object name
  `newResourceAction`), and public
  `std::optional<core::ItemPath> CollectionTree::newResource(CollectionSession* session, const
  core::ItemPath& parent, const core::GeneratedResource& generated)` returning the resource
  folder's path.

`newResource`:
- If `generated.versionFolder` is set and `parent` has a child folder whose **name** equals it
  exactly, import `generated.resource` into that child. Else, with a version, import a new folder
  `{name = version, slug = slugify(version), folders = {resource}, order = {resource.slug}}` into
  `parent`; without one, import the resource into `parent`.
- Variables passed to `importFolder`: `{generated.variable}`, or `{}` when any environment of the
  collection declares that name (the dialog's note then reads `"<v>" is declared by an environment,
  which wins over the collection; the requests use that one`; set it via `setVariableNote` before
  exec when the guess already clashes — re-check at save time).
- On failure: status `Could not add the resource: its folder no longer exists`.
- On success: select the resource folder, expand it and its parent, scroll to it.

Menu: the action sits right after New Folder in `addCollectionActions` and in `showMenu`, enabled
like New Folder; handler copies the path first (`onCurrent`), opens the dialog, guards the session
with `QPointer`, then calls `newResource`.

- [ ] **Step 1: Write failing tests** in `tests/ui/collection_tree_test.cpp`:
  - `NewResourceCreatesVersionAndFiles`: on an empty collection, `newResource(root,
    makeResource({"/api/v1/categories", "categories", "categories:last_id"}))` → on disk
    `v1/categories/{list,create,show,update,delete}.request.yaml`, `create.test.js` contains
    `collection.set('categories:last_id'`, `collection.yaml` declares `categories:last_id`; the
    returned path is `{"v1","categories"}` and is the current item.
  - `ReusesExistingVersionFolder`: a folder named `v1` exists → returned path `{"v1",
    "categories"}`, no `v1-2` directory.
  - `EnvironmentDeclaredVariableIsNotRedeclared`: environment `dev` declares
    `categories:last_id` → `collection.yaml` does not declare it.
  - `NewResourceActionInMenus`: `FIND(a, QAction, *tree, "newResourceAction")`, enabled with a
    collection selected, listed right after New Folder in the Collection menu.
- [ ] **Step 2: Run** `ctest --preset dev -R CollectionTree` → fails.
- [ ] **Step 3: Implement** the action, handler and `newResource`.
- [ ] **Step 4: Manual:** add a row after **New Folder...** in the table of
  `03-collections-and-files.md`: `| **New Resource...** | Adds a folder of five REST requests
  (list, create, show, update, delete) for a path such as /api/v1/categories; see below. |`, and a
  section `## New Resource` after the table: what it makes, the version folder and
  `{{ParentDir(1)}}`, that create saves the id into `<name>:last_id`, that tests accept any 2xx,
  and the refusal messages verbatim. Run the manual tests (`ctest --preset dev -R Manual`).
- [ ] **Step 5: Run** the full suite `cmake --build --preset dev && ctest --preset dev` and
  `clang-format -i` on touched files → all pass.
- [ ] **Step 6: Commit** `ui: New Resource in the collection tree; manual`.

# Collections & Storage Implementation Plan (Plan 2 of 6)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Requests live in collections saved as readable files on disk: a collection tree on the left, requests opened in tabs on the right, every edit saved automatically, changes made by other programs picked up live, and open collections and tabs restored on restart.

**Architecture:** A Qt-free collection model and tree operations in `mr_core`; a new Qt-free `mr_storage` library (yaml-cpp) that reads and writes the on-disk format; in `mr_ui` a `CollectionSession` (one per open collection: owns the model, debounced autosave, file watching), a `CollectionTree` widget, a `RequestEditor` widget extracted from today's `MainWindow` and hosted in `RequestTabs`, and `AppState` persisting open collections and tabs in `QSettings`.

**Tech Stack:** C++20, Qt 6 Widgets, yaml-cpp 0.8.0 (MIT, FetchContent), GoogleTest; existing mr_core / mr_http / KSyntaxHighlighting.

**Spec:** `docs/superpowers/specs/2026-12-22-millenium-requester-design.md` (§7 tree and tabs, §8.4 collections and storage, §9 performance, §10 architecture). Previous plan: `docs/superpowers/plans/2026-12-22-01-walking-skeleton.md` (merged; PR #1 lists deferred items, the Plan 2 ones are Task 1 here).

**Not in this plan:** environments and variables UI, `*.local.yaml` contents, history, run folder (Plan 3); running scripts (Plan 4: here scripts are only stored as text); OpenAPI (Plan 5); skins (Plan 6).

## Global Constraints

- Everything in Plan 1's Global Constraints still holds (C++20, CMake ≥ 3.28, Linux + Windows CI, MIT-compatible deps, no Qt in `mr_core`/`mr_http`, `mr::<module>` namespaces, headers in `src/<module>/include/mr/<module>/`, sources in `src/<module>/src/`, `///` on every public symbol, clang-format, tests only touch 127.0.0.1, `git commit -s`).
- New library `mr_storage` (namespace `mr::storage`) is Qt-free and links only `mr_core` and `yaml-cpp::yaml-cpp` (FetchContent tag `0.8.0`, `YAML_CPP_BUILD_TESTS OFF`, `YAML_CPP_BUILD_TOOLS OFF`, `YAML_CPP_BUILD_CONTRIB OFF`, static).
- UI tests use the shared `waitFor`/`FIND` helpers from `tests/support/qt_wait.h` (Task 1); never `QTRY_*`.
- On-disk layout (spec §8.4): a collection is a folder holding `collection.yaml`; each sub-folder holds `folder.yaml`; each request is `<slug>.request.yaml` with optional `<slug>.pre.js` and `<slug>.test.js`; new collections get a `.gitignore` containing `*.local.yaml`.
- Files are UTF-8 with `\n` line endings, written atomically (write a temp file in the same directory, then rename over the target).
- Format version: `collection.yaml` carries `version: 1`; a higher version is refused, never rewritten.
- Autosave: an edit is saved 500 ms after the last change (`kAutosaveDelay`); closing a tab, closing a collection and quitting flush immediately. No "save?" prompts.
- The app never deletes a file it did not write the pattern for: only `collection.yaml`, `folder.yaml`, `*.request.yaml`, `*.pre.js`, `*.test.js`, and a folder directory that contains `folder.yaml` (on an explicit Delete).
- Performance (spec §9): a 1,000-request collection loads and its tree renders in < 300 ms (asserted in optimised builds; Debug asserts < 1500 ms).

## Review Focus

1. **A hand-edited request file with a YAML syntax error or a wrong field type** → the collection still opens, the broken file is skipped and named in a warning, and the app never overwrites or deletes it. Pinned in Task 4 (`LoadSkipsMalformedRequestAndWarns`, `SaveNeverTouchesUnreadableFile`).
2. **Request names that collide or are not file-safe** (two "Create pet", `a/b`, `con`, `Créer`, `***`, 200 characters) → distinct, valid file names on Linux and Windows. Pinned in Task 2 (`SlugifyMakesFileSafeNames`, `UniqueSlugAppendsCounter`).
3. **Our own autosave writing a file the watcher sees** → no reload loop and no lost keystrokes. Pinned in Task 6 (`OwnSaveDoesNotTriggerReload`).
4. **A collection folder deleted or renamed by another program while open** → a status-bar message, open tabs keep their content, nothing crashes. Pinned in Task 6 (`ReportsCollectionRemovedOnDisk`).
5. **A collection written by a newer app (`version: 2`)** → refused with "This collection was saved by a newer version of Millenium Requester", files untouched. Pinned in Task 4 (`RefusesNewerFormatVersion`).

---

## File Structure

```
src/core/include/mr/core/collection.h   src/core/src/collection.cpp      # model + tree ops + slugs
src/storage/CMakeLists.txt  README.md
src/storage/include/mr/storage/format.h  src/storage/src/format.cpp      # YAML text <-> structs
src/storage/include/mr/storage/store.h   src/storage/src/store.cpp       # directory load/save/create/remove
src/ui/include/mr/ui/request_editor.h    src/ui/src/request_editor.cpp   # one request: editor + response + controller
src/ui/include/mr/ui/request_tabs.h      src/ui/src/request_tabs.cpp
src/ui/include/mr/ui/collection_session.h src/ui/src/collection_session.cpp
src/ui/include/mr/ui/collection_tree.h   src/ui/src/collection_tree.cpp
src/ui/include/mr/ui/app_state.h         src/ui/src/app_state.cpp
src/ui/src/main_window.cpp (slimmed: menus, toolbar, splitter, wiring)
tests/support/qt_wait.h  tests/core/collection_test.cpp  tests/storage/*  tests/ui/*_test.cpp
docs/file-format.md
```

---

### Task 1: Plan-2 kickoff housekeeping

Items deferred from Plan 1 that later tasks build on.

**Files:**
- Modify: `.clang-tidy`, `CMakeLists.txt` (`mr_target_defaults`), `.github/workflows/ci.yml`, `src/ui/src/request_controller.cpp`, `src/ui/src/main_window.cpp`, `tests/ui/main_window_test.cpp`, `tests/support/test_server.h`, `README.md`, `AGENTS.md`
- Create: `tests/support/qt_wait.h`

**Interfaces:**
- Produces: `tests/support/qt_wait.h` with `template <class Pred, class Describe> ::testing::AssertionResult waitFor(Pred pred, Describe describe, int timeoutMs = 5000);`, `::testing::AssertionResult waitForContains(std::function<QString()> text, const QString& needle, int timeoutMs = 5000);` and the `FIND(var, Type, window, name)` macro (moved verbatim in behaviour from `tests/ui/main_window_test.cpp`).

- [ ] **Step 1:** Add `HeaderFilterRegex: 'src/.*/include/.*'` to `.clang-tidy`; run clang-tidy over `src/**/*.cpp` with `-p build/dev --warnings-as-errors='*'` and fix every header finding it now reports.
- [ ] **Step 2:** In `mr_target_defaults`, add `if(MSVC) target_compile_options(${target} PRIVATE /W4) endif()`. (Windows warnings are fixed in Step 8 from CI output.)
- [ ] **Step 3:** CI `format` job runs in `container: debian:trixie` with `clang-format` from apt (same 19.x contributors use).
- [ ] **Step 4:** Move `waitFor`, `waitForContains` and `FIND` into `tests/support/qt_wait.h`; `main_window_test.cpp` includes it. Add `ASSERT`/abort on `bind_to_any_port` returning -1 in `TestServer`.
- [ ] **Step 5:** Delete `Q_DECLARE_METATYPE(mr::core::Response)` (Qt 6 needs none). The Send action (menu, toolbar, Return in URL field) shows "&Cancel" while busy and "&Send" otherwise.
- [ ] **Step 6: Test** `SendActionTextFollowsBusyState` in `tests/ui/main_window_test.cpp`: slow route; after Send, the action whose shortcut is Ctrl+Return has text "&Cancel"; after cancel, "&Send".
- [ ] **Step 7:** README: replace "Plan 1, the walking skeleton" wording with "early development"; AGENTS.md: say `docs/superpowers/` holds design and planning documents.
- [ ] **Step 8: Verify** `ctest --preset dev` all pass; push the branch; CI green on all jobs (fix MSVC `/W4` warnings it reports in project code only).
- [ ] **Step 9: Commit** `git commit -s -m "chore: plan 2 kickoff (tidy headers, MSVC /W4, shared Qt test helpers)"`

---

### Task 2: Collection model and tree operations

**Files:**
- Create: `src/core/include/mr/core/collection.h`, `src/core/src/collection.cpp`
- Modify: `src/core/include/mr/core/model.h` (add `bool operator==(const X&) const = default;` to `Header`, `Body`, `Request`)
- Test: `tests/core/collection_test.cpp`

**Interfaces:**
- Produces (`mr::core`):
  - `struct RequestItem { std::string slug; std::string name; Request request; std::string preRequestScript; std::string testScript; bool operator==(const RequestItem&) const = default; };`
  - `struct Folder { std::string slug; std::string name; std::vector<Folder> folders; std::vector<RequestItem> requests; std::vector<std::string> order; bool operator==(const Folder&) const = default; };` — `order` lists child slugs (folders and requests mixed) in display order.
  - `struct Collection { std::string name; Folder root; bool operator==(const Collection&) const = default; };` (root `slug` is empty, root `name` unused)
  - `using ItemPath = std::vector<std::string>;` — child slugs from the root; empty = root.
  - `std::string slugify(std::string_view name);` — ASCII letters lower-cased, digits kept, every other run of characters becomes one `-`, leading/trailing `-` trimmed, cut to 60 characters (then trailing `-` trimmed again); empty result → `"untitled"`; Windows reserved names (`con prn aux nul com1`–`com9` `lpt1`–`lpt9`) get `-item` appended.
  - `std::string uniqueSlug(const Folder& parent, std::string_view name);` — `slugify(name)`, then `-2`, `-3`, … until no folder or request in `parent` has that slug.
  - `std::vector<std::string> displayOrder(const Folder& folder);` — slugs from `order` that exist, then children missing from `order` sorted by name (case-insensitive), folders before requests among those.
  - `Folder* findFolder(Collection& c, const ItemPath& folderPath);` / `const Folder* findFolder(const Collection&, const ItemPath&);` — `nullptr` if absent.
  - `RequestItem* findRequest(Collection& c, const ItemPath& path);` (+ const overload)
  - `std::optional<ItemPath> addRequest(Collection& c, const ItemPath& folderPath, std::string name, Request request);`
  - `std::optional<ItemPath> addFolder(Collection& c, const ItemPath& parentPath, std::string name);`
  - `std::optional<ItemPath> renameItem(Collection& c, const ItemPath& path, std::string newName);` — new slug from `uniqueSlug` (ignoring the item itself), `order` entry replaced in place.
  - `std::optional<ItemPath> duplicateRequest(Collection& c, const ItemPath& path);` — name + `" copy"`, inserted right after the original in `order`.
  - `bool removeItem(Collection& c, const ItemPath& path);`
  - All return `nullopt`/`false` when a path does not exist; `add*`/`rename` update `order`.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(Collection, SlugifyMakesFileSafeNames) {
    EXPECT_EQ(slugify("Create pet"), "create-pet");
    EXPECT_EQ(slugify("a/b\\c:d*e?"), "a-b-c-d-e");
    EXPECT_EQ(slugify("  --Hello__World--  "), "hello-world");
    EXPECT_EQ(slugify("Créer"), "cr-er");
    EXPECT_EQ(slugify("***"), "untitled");
    EXPECT_EQ(slugify("CON"), "con-item");
    EXPECT_EQ(slugify("lpt9"), "lpt9-item");
    EXPECT_EQ(slugify(std::string(200, 'a')).size(), 60u);
}
TEST(Collection, UniqueSlugAppendsCounter)            // folder has requests "create-pet", "create-pet-2" → "create-pet-3"; a folder slug also counts
TEST(Collection, DisplayOrderFollowsOrderThenNames)    // order {"b","ghost"}, children a(folder) b(request) c(request) → {"b","a","c"}
TEST(Collection, AddRequestAppendsToOrder)             // addRequest(c, {"pets"}, "List pets", {}) → {"pets","list-pets"}; order ends with "list-pets"
TEST(Collection, AddToMissingFolderFails)              // addRequest(c, {"nope"}, ...) == nullopt
TEST(Collection, RenameKeepsPositionAndChangesSlug)    // order {"a","b","c"}, rename b → "Zed" → order {"a","zed","c"}, findRequest(c,{"zed"})->name == "Zed"
TEST(Collection, RenameToSameNameKeepsSlug)            // rename "create-pet" to "Create pet" → path unchanged
TEST(Collection, DuplicatePlacesCopyAfterOriginal)     // duplicate {"a"} → name "A copy", slug "a-copy", order {"a","a-copy","b"}, request equal to original
TEST(Collection, RemoveDeletesItemAndOrderEntry)
```

- [ ] **Step 2: Run** `ctest --preset dev -R Collection` — Expected: build fails (`collection.h` missing).
- [ ] **Step 3: Implement** per the Interfaces block.
- [ ] **Step 4: Run** `ctest --preset dev -R Collection` — Expected: 9 passed.
- [ ] **Step 5: Commit** `git commit -s -m "core: collection model, slugs and tree operations"`

---

### Task 3: YAML format for requests, folders and collections

**Files:**
- Modify: `cmake/Dependencies.cmake` (yaml-cpp), `CMakeLists.txt` (`add_subdirectory(src/storage)`), `tests/CMakeLists.txt` (`mr_storage_tests`)
- Create: `src/storage/CMakeLists.txt`, `src/storage/README.md`, `src/storage/include/mr/storage/format.h`, `src/storage/src/format.cpp`, `docs/file-format.md`
- Test: `tests/storage/format_test.cpp`

**Interfaces:**
- Consumes: `RequestItem`, `Folder`, `Collection`, `Request`, `Header`, `Body`, `BodyKind` (Task 2 / Plan 1).
- Produces (`mr::storage`):
  - `inline constexpr int kFormatVersion = 1;`
  - `template <class T> struct Parsed { std::optional<T> value; std::string error; };`
  - `std::string writeRequestYaml(const core::RequestItem& item);` — keys in this order: `name`, `method`, `url`, `headers` (list of `{name, value, enabled}`; omitted when empty), `body` (`{kind: none|json|raw, contentType, text}`; omitted when kind is none and text empty). Scripts are not written here.
  - `Parsed<core::RequestItem> parseRequestYaml(std::string_view yaml, std::string slug);` — missing `name` → slug; missing `method` → `GET`; unknown keys ignored; wrong types (e.g. `headers: 5`) or YAML syntax errors → `error` set to a one-line message including the line number when yaml-cpp gives one.
  - `std::string writeFolderYaml(const core::Folder& folder);` → `name`, `order`.
  - `Parsed<core::Folder> parseFolderYaml(std::string_view yaml, std::string slug);` (children empty; only name and order)
  - `std::string writeCollectionYaml(const core::Collection& c);` → `version: 1`, `name`, `order` (root order).
  - `Parsed<core::Collection> parseCollectionYaml(std::string_view yaml);` — `version` missing → 1; `version` > `kFormatVersion` → error `"This collection was saved by a newer version of Millenium Requester"`.
- Output is deterministic (same input → byte-identical text), ends with `\n`, uses `\n` only.
- `docs/file-format.md` documents the layout, every key, defaults, the version rule, script files and `.gitignore`, with one complete example of each file.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(Format, RequestRoundTripsExactly)          // item with 2 headers (one disabled), Json body; parse(write(x)) == x
TEST(Format, BodyTextRoundTripsVerbatim) {
    for (std::string text : {"line1\nline2", "no newline at end", "ends\n", "  leading spaces\n\ttab",
                             "---\n# not a comment\n...", "unicode ✓ é", "", "\r\nwindows"}) {
        // RequestItem with Raw body `text` → parse(write(item)).value->request.body.text == text
    }
}
TEST(Format, WriteIsDeterministicAndKeyOrdered)  // write(x) == write(x); "name:" appears before "method:" before "url:"
TEST(Format, OmitsEmptyHeadersAndNoneBody)       // GET with no headers/body → text has no "headers" and no "body"
TEST(Format, ParseDefaultsNameAndMethod)         // "url: http://x\n", slug "s" → name "s", method "GET"
TEST(Format, ParseReportsSyntaxErrorWithLine)    // "name: [unclosed\n" → !value, error contains "line"
TEST(Format, ParseRejectsWrongTypes)             // "headers: 5\n" → !value, error non-empty
TEST(Format, FolderAndCollectionRoundTrip)       // name + order survive
TEST(Format, RefusesNewerCollectionVersion)      // "version: 2\nname: x\n" → error == the exact message above
```

- [ ] **Step 2: Run** `ctest --preset dev -R Format` — Expected: build fails.
- [ ] **Step 3: Implement** with `YAML::Emitter` (literal block scalars where the text needs them, quoted scalars otherwise — the round-trip test decides) and `YAML::Load` inside try/catch.
- [ ] **Step 4: Run** `ctest --preset dev -R Format` — Expected: 9 passed. Then `cmake --preset ci && cmake --build --preset ci` (warnings as errors).
- [ ] **Step 5: Write** `docs/file-format.md` and `src/storage/README.md` (owns / must not / entry points / how to test).
- [ ] **Step 6: Commit** `git commit -s -m "storage: YAML format for requests, folders and collections"`

---

### Task 4: Collection directories: load, save, create, remove

**Files:**
- Create: `src/storage/include/mr/storage/store.h`, `src/storage/src/store.cpp`
- Test: `tests/storage/store_test.cpp`

**Interfaces:**
- Consumes: Task 2 model and ops, Task 3 `write*/parse*`.
- Produces (`mr::storage`):
  - `struct LoadResult { std::optional<core::Collection> collection; std::string error; std::vector<std::string> warnings; std::vector<std::filesystem::path> unreadable; };` — `unreadable` holds files that failed to parse (relative to the collection dir).
  - `LoadResult loadCollection(const std::filesystem::path& dir);` — no `collection.yaml` → error `"Not a collection: <dir> has no collection.yaml"`. Sub-directories without `folder.yaml` are ignored. A `<slug>.pre.js`/`<slug>.test.js` next to a request is read into its scripts. A bad request or folder file → skipped, added to `unreadable` and a warning `"Skipped <relative path>: <parse error>"`.
  - `struct SaveResult { bool ok = true; std::string error; std::vector<std::filesystem::path> written; };`
  - `SaveResult saveCollection(const std::filesystem::path& dir, const core::Collection& c);` — writes every file of the model whose current content differs (unchanged files untouched, so their mtime stays); writes a script file only when the script is non-empty and deletes `<slug>.pre.js`/`.test.js` when the script is empty; creates folder directories as needed; **never deletes anything else**.
  - `SaveResult createCollection(const std::filesystem::path& dir, const std::string& name);` — `dir` must not exist or be empty (else error `"Folder is not empty: <dir>"`); writes `collection.yaml` and `.gitignore` (`*.local.yaml\n`).
  - `SaveResult removeItemFiles(const std::filesystem::path& dir, const core::ItemPath& path, bool isFolder);` — request: deletes its `.request.yaml`, `.pre.js`, `.test.js`; folder: deletes the directory recursively only if it contains `folder.yaml`, else error.
  - `bool writeFileAtomically(const std::filesystem::path& file, std::string_view contents, std::string& error);` — temp file `.<name>.tmp-<random>` in the same directory, then `std::filesystem::rename`; the temp file is removed on failure.

- [ ] **Step 1: Write the failing tests** (each in a fresh temp directory under `std::filesystem::temp_directory_path()`, removed afterwards)

```cpp
TEST(Store, CreateThenLoadEmptyCollection)          // createCollection(d,"Petstore") → load → name "Petstore", no children; .gitignore == "*.local.yaml\n"
TEST(Store, CreateRefusesNonEmptyFolder)
TEST(Store, SaveThenLoadRoundTripsTree)              // root: folder "pets" {List pets (with test script), Create pet (with pre script)}, request "Health" → save → load == model
TEST(Store, SaveWritesOnlyChangedFiles)              // save twice; second SaveResult.written empty; change one request → written == {that file}
TEST(Store, EmptyScriptRemovesScriptFile)            // pre script set → saved → cleared → saved → .pre.js gone
TEST(Store, LoadSkipsMalformedRequestAndWarns)       // write "name: [oops\n" to pets/bad.request.yaml → load ok, bad absent, warnings[0] starts "Skipped pets/bad.request.yaml", unreadable == {"pets/bad.request.yaml"}
TEST(Store, SaveNeverTouchesUnreadableFile)          // after the above, saveCollection → bad.request.yaml bytes and mtime unchanged
TEST(Store, SaveNeverDeletesUnknownFiles)            // notes.txt and a request removed from the model stay on disk after save
TEST(Store, RefusesNewerFormatVersion)               // collection.yaml "version: 2" → !collection, error == "This collection was saved by a newer version of Millenium Requester"
TEST(Store, NotACollectionError)                     // empty dir → error starts "Not a collection:"
TEST(Store, RemoveItemFilesDeletesRequestAndScripts)
TEST(Store, RemoveFolderRequiresFolderYaml)          // dir without folder.yaml → error, dir still exists
TEST(Store, WritesAtomicallyLeavingNoTempFiles)      // after many saves no file in the tree matches ".*.tmp-*"
TEST(Store, LoadsThousandRequestsQuickly)            // 10 folders × 100 requests saved; time loadCollection; < 300 ms if NDEBUG defined else < 1500 ms
```

- [ ] **Step 2: Run** `ctest --preset dev -R Store` — Expected: build fails.
- [ ] **Step 3: Implement** per the Interfaces block (directory walk with `std::filesystem::directory_iterator`, sorted for determinism).
- [ ] **Step 4: Run** `ctest --preset dev -R Store` — Expected: 14 passed; `ctest --preset ci -R Store` also passes (optimised timing).
- [ ] **Step 5: Commit** `git commit -s -m "storage: load, save and create collection directories"`

---

### Task 5: Request tabs (extract RequestEditor)

Splits today's `MainWindow` request/response UI into a reusable `RequestEditor`, hosted in `RequestTabs`. Tabs work for unsaved scratch requests now; Task 7 connects them to collections.

**Files:**
- Create: `src/ui/include/mr/ui/request_editor.h`, `src/ui/src/request_editor.cpp`, `src/ui/include/mr/ui/request_tabs.h`, `src/ui/src/request_tabs.cpp`
- Modify: `src/ui/src/main_window.cpp`, `src/ui/include/mr/ui/main_window.h`
- Test: `tests/ui/request_tabs_test.cpp`; existing `tests/ui/main_window_test.cpp` keeps passing unchanged in behaviour (the window starts with one "Untitled" tab, so `FIND` still finds its widgets).

**Interfaces:**
- Consumes: `RequestController`, `CodeEditor`, `core::RequestItem`, `core::ItemPath`.
- Produces (`mr::ui`):
  - `class RequestEditor : public QWidget` — contains everything the Plan 1 window had below the toolbar (same object names: `methodCombo`, `urlEdit`, `sendButton`, `requestTabs`→ rename to `requestPartTabs`, `headersTable`, `bodyKind*`, `bodyEditor`, `responseTabs`, `responseEditor`, `responseHeadersTable`, `statusLabel`) plus its own `RequestController`. API: `void setItem(const core::RequestItem& item);` `core::RequestItem item() const;` `void sendOrCancel();` `bool isBusy() const;` signals `edited()` (any user change to method, URL, headers, body kind or body text), `busyChanged(bool)`, `statusMessage(QString)`. Programmatic `setItem` does not emit `edited`.
  - `class RequestTabs : public QTabWidget` (object name `requestTabs`) — tabs are closable and movable; middle-click closes; Ctrl+Tab / Ctrl+Shift+Tab cycle; tab text `"<METHOD> <name>"` with a leading `"• "` while `setModified(editor, true)`. API: `RequestEditor* openScratch();` (name "Untitled"), `RequestEditor* openItem(const QString& collectionDir, const core::ItemPath& path, const core::RequestItem& item);` (focuses and returns an existing tab for the same dir+path instead of opening a second), `RequestEditor* currentEditor() const;` `RequestEditor* editorFor(const QString& collectionDir, const core::ItemPath& path) const;` `void retarget(const QString& collectionDir, const core::ItemPath& from, const core::ItemPath& to);` `void setModified(RequestEditor*, bool);` `void refreshTitle(RequestEditor*);` signals `currentEditorChanged(RequestEditor*)`, `aboutToClose(RequestEditor*)` (emitted before a tab is destroyed). Closing a tab whose request is in flight cancels it first. Closing the last tab opens a fresh scratch tab.
  - `MainWindow`: menus, toolbar Send (acts on `currentEditor()`), status bar; the central widget becomes a horizontal `QSplitter` (left: empty placeholder until Task 7; right: `RequestTabs`).

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(RequestTabs, StartsWithOneUntitledTab)               // MainWindow → requestTabs count 1, text "GET Untitled"
TEST(RequestTabs, OpenItemFocusesExistingTab)             // openItem(dir,{"a"},x) twice → count stays, currentIndex is that tab
TEST(RequestTabs, ModifiedMarkerAndTitle)                 // setModified(e,true) → text "• POST Create pet"; false → "POST Create pet"
TEST(RequestTabs, MiddleClickCloses)                      // QTest::mouseClick(tabBar, Qt::MiddleButton, {}, tabRect.center()) → count decremented
TEST(RequestTabs, CtrlTabCycles)                          // 3 tabs, current 0, Ctrl+Tab → 1, Ctrl+Shift+Tab → 0
TEST(RequestTabs, ClosingLastTabOpensScratch)
TEST(RequestTabs, ClosingTabMidRequestCancelsWithoutCrash) // slow route; send; close tab; waitFor tab gone; server handler returns; no crash; ASSERT window still responsive (count == 1)
TEST(RequestTabs, ClosingWindowMidRequestDoesNotCrash)    // slow route; send; delete window; returns within 2 s
TEST(RequestTabs, ToolbarSendActsOnCurrentTab)            // two tabs with different URLs to TestServer routes; switch to tab 2; trigger Send action → server saw tab 2's path
TEST(RequestTabs, EditedFiresOnUserEditOnly)              // setItem → no edited; QTest::keyClicks(urlEdit,"x") → edited emitted
```

- [ ] **Step 2: Run** `ctest --preset dev -R "RequestTabs|MainWindow"` — Expected: build fails.
- [ ] **Step 3: Implement** `RequestEditor` (move code out of `main_window.cpp`; keep `main_window.cpp` under ~200 lines) and `RequestTabs`.
- [ ] **Step 4: Run** `ctest --preset dev -R "RequestTabs|MainWindow" --repeat until-fail:3` — Expected: all pass, including the Plan 1 MainWindow tests.
- [ ] **Step 5: Commit** `git commit -s -m "ui: request tabs with a reusable request editor"`

---

### Task 6: CollectionSession (autosave and file watching)

**Files:**
- Create: `src/ui/include/mr/ui/collection_session.h`, `src/ui/src/collection_session.cpp`
- Test: `tests/ui/collection_session_test.cpp`

**Interfaces:**
- Consumes: Task 2 ops, Task 4 `loadCollection`, `saveCollection`, `createCollection`, `removeItemFiles`.
- Produces (`mr::ui`):
  - `inline constexpr std::chrono::milliseconds kAutosaveDelay{500};`
  - `class CollectionSession : public QObject`:
    - `static std::unique_ptr<CollectionSession> open(const QString& dir, QString& error);` / `static std::unique_ptr<CollectionSession> create(const QString& dir, const QString& name, QString& error);` — load warnings are kept in `warnings()`.
    - `const core::Collection& collection() const;` `QString directory() const;` `QStringList warnings() const;` `bool hasPendingSave() const;`
    - `void updateRequest(const core::ItemPath& path, const core::RequestItem& item);` — replaces content (slug and name of `item` are ignored; rename is separate), restarts the autosave timer.
    - `std::optional<core::ItemPath> addRequest(const core::ItemPath& folder, const QString& name);` `addFolder(...)`, `renameItem(path, newName)`, `duplicateRequest(path)`, `bool removeItem(path)` — structural changes save immediately (rename = save new files, then `removeItemFiles` for the old path; remove = `removeItemFiles`).
    - `bool flush();` — saves now if pending; returns false and emits `problem` on error.
    - signals: `structureChanged()`, `itemMoved(mr::core::ItemPath from, mr::core::ItemPath to)`, `itemRemoved(mr::core::ItemPath path)`, `requestChangedOnDisk(mr::core::ItemPath path)`, `saved()`, `problem(QString message)`.
  - File watching: `QFileSystemWatcher` on the collection dir, every folder dir and every file of the model; changes are coalesced for 200 ms, then the collection is reloaded. If the reloaded model equals the in-memory one (our own write), nothing happens. Otherwise: unsaved local edits are flushed first only if the changed files are not the edited ones; for a request that changed on disk while it has a pending local edit, the local edit wins and `problem("<name> changed on disk; your edits were kept")` is emitted; else the model is replaced and `structureChanged()` plus `requestChangedOnDisk(path)` per changed request are emitted. If `collection.yaml` disappears: `problem("Collection folder <dir> is no longer available")`, autosave stops, the in-memory model is kept.

- [ ] **Step 1: Write the failing tests** (temp dirs; wait with `waitFor`)

```cpp
TEST(CollectionSession, CreateOpenAndWarnings)              // create → open → name; a malformed file → warnings() non-empty
TEST(CollectionSession, AutosaveAfterDelay)                 // updateRequest → file unchanged at once; waitFor(file contains new URL) within 2 s; hasPendingSave false after
TEST(CollectionSession, EditsCoalesceIntoOneSave)           // 5 updates 50 ms apart → saved() emitted once
TEST(CollectionSession, FlushSavesImmediately)
TEST(CollectionSession, RenameMovesFilesAndEmitsItemMoved)  // old .request.yaml gone, new exists, itemMoved(from,to)
TEST(CollectionSession, RemoveDeletesFilesAndEmits)
TEST(CollectionSession, OwnSaveDoesNotTriggerReload)        // count structureChanged/requestChangedOnDisk after an autosave + 500 ms → 0
TEST(CollectionSession, ExternalEditReloads)                // overwrite a request file from the test → waitFor requestChangedOnDisk(path); collection() shows new URL
TEST(CollectionSession, ExternalNewFileAppearsInTree)       // write new x.request.yaml → structureChanged; findRequest(x) non-null
TEST(CollectionSession, LocalEditWinsOverConcurrentExternalChange) // updateRequest then immediately external write of same file → problem contains "your edits were kept"; after autosave file has local URL
TEST(CollectionSession, ReportsCollectionRemovedOnDisk)     // remove the directory → problem contains "no longer available"; collection() still has its requests
```

- [ ] **Step 2: Run** `ctest --preset dev -R CollectionSession` — Expected: build fails.
- [ ] **Step 3: Implement** per the Interfaces block (`QTimer` single-shot for autosave and for change coalescing; re-arm the watcher after each reload because editors replace files by rename).
- [ ] **Step 4: Run** `ctest --preset dev -R CollectionSession --repeat until-fail:3` — Expected: 11 passed each time.
- [ ] **Step 5: Commit** `git commit -s -m "ui: collection session with autosave and file watching"`

---

### Task 7: Collection tree and window integration

**Files:**
- Create: `src/ui/include/mr/ui/collection_tree.h`, `src/ui/src/collection_tree.cpp`
- Modify: `src/ui/src/main_window.cpp`, `src/ui/include/mr/ui/main_window.h`
- Test: `tests/ui/collection_tree_test.cpp`

**Interfaces:**
- Consumes: `CollectionSession` (Task 6), `RequestTabs`/`RequestEditor` (Task 5), `displayOrder` (Task 2).
- Produces (`mr::ui`):
  - `class CollectionTree : public QTreeWidget` (object name `collectionTree`, header hidden, header label "Collections" shown above it as in the mockup) — `void addSession(CollectionSession*)`, `void removeSession(CollectionSession*)`; one root item per session (collection name), folders then requests in `displayOrder`; request text `"<METHOD> <name>"` with `DELETE`→`DEL`, `OPTIONS`→`OPT`; rebuilds a session's subtree on `structureChanged`, keeping expansion state by path. Signals `requestActivated(CollectionSession*, mr::core::ItemPath)` (single click or Enter on a request). Context menu: New Request, New Folder, Rename…, Duplicate, Delete… (QInputDialog / QMessageBox confirmation), plus Close Collection on a root item — each calls the session.
  - `MainWindow` additions: `explicit MainWindow(QSettings* settings = nullptr, QWidget* parent = nullptr);` (settings used in Task 8), `CollectionSession* openCollection(const QString& dir);` `CollectionSession* createCollection(const QString& dir, const QString& name);` `void closeCollection(CollectionSession*);` (flushes, closes its tabs). File menu: &New Collection…, &Open Collection…, &Close Collection, separator, E&xit. Wiring: tree activation → `RequestTabs::openItem`; `RequestEditor::edited` → `session->updateRequest` + `setModified(true)`; `saved()` → `setModified(false)` for that session's tabs; `itemMoved` → `retarget` + `refreshTitle`; `itemRemoved` → close that tab; `requestChangedOnDisk` → `setItem` on its tab if not modified; `problem` and load warnings → status bar `statusMessage`. Title bar `Millenium Requester - [<collection name>]` for the current tab's collection (plain `Millenium Requester` for scratch); status bar section `fileLabel` shows `<collection folder name>/<item path joined by "/">`. Quitting flushes all sessions.

- [ ] **Step 1: Write the failing tests** (sessions created in temp dirs through `MainWindow::createCollection`)

```cpp
TEST(CollectionTree, ShowsCollectionInDisplayOrder)       // root "Petstore" > "pets" > "GET List pets", "POST Create pet"; DELETE shows "DEL Delete pet"
TEST(CollectionTree, ClickingRequestOpensTab)             // click item → requestTabs has tab "GET List pets", urlEdit shows its URL
TEST(CollectionTree, ClickingAgainFocusesSameTab)
TEST(CollectionTree, EditingInTabAutosavesToDisk)         // type into urlEdit → waitFor file contains it; tab text loses "• " after save
TEST(CollectionTree, RenameUpdatesTreeAndTab)             // session->renameItem → tree text and tab text updated, tab still edits the renamed file
TEST(CollectionTree, DeleteClosesTab)
TEST(CollectionTree, ExternalChangeUpdatesUnmodifiedTab)  // overwrite file → urlEdit shows new URL
TEST(CollectionTree, TitleAndFileLabelFollowCurrentTab)   // "Millenium Requester - [Petstore]", fileLabel "petstore/pets/list-pets"
TEST(CollectionTree, ThousandRequestTreeBuildsQuickly)    // session with 1000 requests; time addSession → < 300 ms if NDEBUG else < 1500 ms
```

- [ ] **Step 2: Run** `ctest --preset dev -R CollectionTree` — Expected: build fails.
- [ ] **Step 3: Implement** `CollectionTree` and the `MainWindow` wiring.
- [ ] **Step 4: Run** `ctest --preset dev -R "CollectionTree|RequestTabs|MainWindow" --repeat until-fail:3` — Expected: all pass.
- [ ] **Step 5: Manual check (maintainer, optional):** create a collection, add folders and requests, edit, rename, watch the files change in a terminal.
- [ ] **Step 6: Commit** `git commit -s -m "ui: collection tree, file menu and tab wiring"`

---

### Task 8: Restore open collections and tabs; docs

**Files:**
- Create: `src/ui/include/mr/ui/app_state.h`, `src/ui/src/app_state.cpp`
- Modify: `src/ui/src/main_window.cpp`, `src/app/main.cpp` (organisation `MilleniumRequester`, application `Millenium Requester`, default `QSettings`), `docs/architecture.md`, `AGENTS.md`, `README.md`, `src/ui/README.md`
- Test: `tests/ui/app_state_test.cpp`

**Interfaces:**
- Produces (`mr::ui`):
  - `struct OpenTab { QString collectionDir; QString itemPath; };` (`itemPath` = slugs joined by `/`)
  - `struct SavedState { QStringList collections; QList<OpenTab> tabs; int activeTab = -1; };`
  - `class AppState { public: explicit AppState(QSettings& settings); void save(const SavedState& s); SavedState load() const; };` — keys `collections/open`, `tabs/open` (as `dir|path` strings), `tabs/active`.
  - `MainWindow` with non-null settings: on close saves state (scratch tabs are not saved); on construction restores it: collections whose folder is missing or unloadable are skipped with status message `"Could not reopen <dir>: <error>"`; tabs whose request no longer exists are skipped; `activeTab` restored when valid.

- [ ] **Step 1: Write the failing tests** (settings in a temp INI file: `QSettings(path, QSettings::IniFormat)`)

```cpp
TEST(AppState, SaveLoadRoundTrip)
TEST(AppState, RestoresCollectionsAndTabs)       // window 1: create collection, open 2 requests, select 2nd, close → window 2 with same settings: tree has collection, 2 tabs, current is 2nd
TEST(AppState, SkipsMissingCollection)           // delete the folder between windows → no crash, status message starts "Could not reopen"
TEST(AppState, SkipsMissingRequestTab)
TEST(AppState, ScratchTabsAreNotRestored)
```

- [ ] **Step 2: Run** `ctest --preset dev -R AppState` — Expected: build fails.
- [ ] **Step 3: Implement** `AppState` and the save/restore in `MainWindow`.
- [ ] **Step 4: Run** `ctest --preset dev` — Expected: all tests pass. Then `cmake --preset ci && cmake --build --preset ci && ctest --preset ci`.
- [ ] **Step 5: Docs:** architecture module table and request flow gain `storage` and the session/tree/tabs flow; AGENTS.md module map and rules (storage Qt-free; never delete unknown files; atomic writes; UI tests use `tests/support/qt_wait.h`); README "What works" list gains collections; `src/ui/README.md` entry points updated; screenshot `docs/images/main-window.png` re-rendered offscreen with a small sample collection open (throwaway program, not committed) if it still looks right.
- [ ] **Step 6: Commit** `git commit -s -m "ui: restore open collections and tabs; docs for storage"`

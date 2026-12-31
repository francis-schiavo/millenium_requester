# Status Bar and Dialog Buttons Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Remove the status bar's `Offline` label and give every dialog a title bar with only the
close button.

**Architecture:** Task 1 deletes the label from `MainWindow` and the manual. Task 2 adds one detail
helper that sets a dialog's window flags, and each dialog constructor calls it.

**Tech Stack:** C++20, Qt 6 Widgets, GoogleTest (`mr_ui_tests`).

**Spec:** `docs/superpowers/specs/2026-12-31-status-bar-and-dialog-buttons-design.md`

## Global Constraints

- Every public class and function has a `///` doc comment.
- Namespace `mr::ui::detail` for the helper; naming per `.clang-tidy`.
- Do not use `QTRY_*` in tests; use `waitFor` / `FIND` from `tests/support/qt_wait.h`.
- Runner (`runner_window.cpp`) and Manual (`manual_window.cpp`) windows keep their flags.
- `QMessageBox` and `QInputDialog` are left as they are.
- Commit with `git commit -s`; format changed files with `clang-format -i`.
- Build and test: `cmake --build --preset dev && ctest --preset dev`.

## Review Focus

1. A later `setWindowFlags` in a dialog would undo the fix: the helper call is the last statement of
   each constructor; the per-dialog test catches a regression.
2. `QWizard` (Import OpenAPI) sets its own flags in its base constructor: the helper runs in the
   `ImportWizard` body, after the base; its test covers it.
3. Resizing: `CustomizeWindowHint` must not drop the size grip or fixed size; the test asserts the
   dialog is not `Qt::MSWindowsFixedSizeDialogHint` and has no fixed size
   (`minimumSize() != maximumSize()`).
4. Modality and stacking: the window type must stay `Qt::Dialog` (stays on top of its parent, no
   taskbar entry): the test asserts `windowType() == Qt::Dialog`.
5. The status bar after removal: the file label stays the right-most widget and the other labels
   still show; the Task 1 test checks `fileLabel` and `statusEnvironment` still exist.

---

### Task 1: Remove the Offline label

**Files:**
- Modify: `src/ui/src/main_window.cpp` (lines 184-185, 207)
- Modify: `src/ui/include/mr/ui/main_window.h` (`offlineLabel_`, line 249)
- Modify: `docs/manual/01-getting-started.md` (line 19)
- Test: `tests/ui/main_window_test.cpp`

**Interfaces:** none produced.

- [ ] **Step 1: Write the failing test**

```cpp
TEST(MainWindow, StatusBarHasNoOfflineLabel) {
    MainWindow window;
    EXPECT_EQ(window.findChild<QLabel*>("offlineLabel"), nullptr);
    EXPECT_NE(window.findChild<QLabel*>("fileLabel"), nullptr);
    EXPECT_NE(window.findChild<QLabel*>("statusEnvironment"), nullptr);
}
```

- [ ] **Step 2: Run it to see it fail**

Run: `cmake --build --preset dev && build/dev/tests/mr_ui_tests --gtest_filter=MainWindow.StatusBarHasNoOfflineLabel`
Expected: FAIL on the first `EXPECT_EQ`.

- [ ] **Step 3: Delete the label**

Remove the `offlineLabel_` creation, its `addPermanentWidget` call and the member. In the manual,
the Status bar bullet ends "…the active environment (`Env: none` when there is none), and the file
of the current request."

- [ ] **Step 4: Run the test and the whole UI suite**

Run: `cmake --build --preset dev && ctest --preset dev -R MainWindow`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/ui/src/main_window.cpp src/ui/include/mr/ui/main_window.h docs/manual/01-getting-started.md tests/ui/main_window_test.cpp
git commit -s -m "ui: drop the Offline status bar label"
```

### Task 2: Dialogs show only the close button

**Dropped (2026-12-31):** KWin (KDE, Wayland and X11) shows minimize and maximize on dialogs
whatever the window flags say (the X11 Motif hints were sent correctly and ignored); Windows and
GNOME show none on dialogs already. Nothing below was merged.

**Files:**
- Create: `src/ui/src/dialog_buttons.h`, `src/ui/src/dialog_buttons.cpp` (add both to `mr_ui` in
  `src/ui/CMakeLists.txt`)
- Modify (one call at the end of each constructor body): `properties_dialog.cpp`,
  `preferences_dialog.cpp`, `environment_editor.cpp` (`EnvironmentEditor`), `globals_dialog.cpp`,
  `cookies_dialog.cpp`, `export_dialog.cpp`, `import_wizard.cpp`, `new_resource_dialog.cpp`,
  `move_to_folder_dialog.cpp`, `oauth2_login.cpp` (`LoginDialog`), all in `src/ui/src/`
- Create test: `tests/ui/dialog_buttons_test.cpp` (add to `mr_ui_tests` in `tests/CMakeLists.txt`)

**Interfaces:**
- Produces: `namespace mr::ui::detail { void useDialogButtons(QWidget* dialog); }`: sets
  `Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint`, nothing
  else.

- [ ] **Step 1: Write the failing tests**

One helper and one test per dialog, each building the dialog the way existing tests do:
a session from `CollectionSession::create(tmp.path() + "/c", "C", error)`, `CookieJars jars(tmp
path / "cookies")`.

```cpp
void expectCloseOnly(const QWidget& d) {
    const Qt::WindowFlags f = d.windowFlags();
    EXPECT_EQ(d.windowType(), Qt::Dialog);
    EXPECT_TRUE(f.testFlag(Qt::WindowCloseButtonHint));
    EXPECT_TRUE(f.testFlag(Qt::WindowTitleHint));
    EXPECT_FALSE(f.testFlag(Qt::WindowMinimizeButtonHint));
    EXPECT_FALSE(f.testFlag(Qt::WindowMaximizeButtonHint));
    EXPECT_FALSE(f.testFlag(Qt::WindowContextHelpButtonHint));
    EXPECT_FALSE(f.testFlag(Qt::MSWindowsFixedSizeDialogHint));
    EXPECT_NE(d.minimumSize(), d.maximumSize());
}
```

Tests (suite `DialogButtons`): `Properties` (`PropertiesDialog(session, {})`), `FolderProperties`
(a folder `{"f"}` created first), `Preferences` (`PreferencesDialog(&settings)` on a temp
`QSettings` ini), `Environments` (`EnvironmentEditor(session)`), `Globals`
(`GlobalsDialog({}, tmp/"globals.yaml")`), `Cookies` (`CookiesDialog(&jars, {}, {}, "scratch")`),
`Export` (`ExportDialog(session, {})`), `ImportWizard` (`ImportWizard(nullptr)`), `NewResource`
(`NewResourceDialog()`), `MoveToFolder` (`MoveToFolderDialog(*session, {"r"})` after adding request
`r`), `OAuth2Login` (`detail::LoginDialog()`). Each calls `expectCloseOnly(dialog)` without showing
it.

- [ ] **Step 2: Run them to see them fail**

Run: `cmake --build --preset dev && build/dev/tests/mr_ui_tests --gtest_filter='DialogButtons.*'`
Expected: every test fails on `Qt::WindowCloseButtonHint` or the min/max checks (the build fails
first only if a constructor argument is wrong: fix the test, not the dialog).

- [ ] **Step 3: Add `useDialogButtons` and call it**

Write the helper with a `///` comment that says why (the window manager draws minimize and maximize
buttons that do nothing on a dialog). Call `detail::useDialogButtons(this);` as the last statement
of each listed constructor.

- [ ] **Step 4: Run the tests and the whole suite**

Run: `cmake --build --preset dev && ctest --preset dev`
Expected: all pass.

- [ ] **Step 5: Look at one dialog**

Run the app (`build/dev/src/app/millenium_requester`), open a collection's Properties: title bar
shows only close; the dialog resizes by its edge.

- [ ] **Step 6: Commit**

```bash
git add src/ui/src/dialog_buttons.h src/ui/src/dialog_buttons.cpp src/ui/CMakeLists.txt src/ui/src/*_dialog.cpp src/ui/src/environment_editor.cpp src/ui/src/import_wizard.cpp src/ui/src/oauth2_login.cpp tests/ui/dialog_buttons_test.cpp tests/CMakeLists.txt
git commit -s -m "ui: dialogs show only the close button"
```

### Task 3: New Resource folders follow the full path

**Spec:** `docs/superpowers/specs/2026-12-31-new-resource-full-path-design.md`

**Files:**
- Modify: `src/core/include/mr/core/resource.h`, `src/core/src/resource.cpp`
- Modify: `src/ui/src/resource_add.h`, `src/ui/src/resource_add.cpp`
- Modify: `src/ui/include/mr/ui/collection_tree.h`, `src/ui/src/collection_tree.cpp`,
  `src/ui/src/collection_tree_menu.cpp`
- Modify: `docs/manual/03-collections-and-files.md` (New Resource), `docs/mcp.md`
  (`create_resource_folder` row: the path's folders are made under `parent`, default the root),
  the tool description in `src/mcp/src/tools_vars.cpp`
- Test: `tests/core/resource_test.cpp`, `tests/ui/collection_tree_test.cpp`,
  `tests/mcp/vars_tools_test.cpp`

**Interfaces:**
- `core::GeneratedResource`: replace `versionFolder` with
  `std::vector<std::string> parents;` (folder names from the start folder down, not including the
  resource folder) and `std::optional<std::size_t> versionIndex;` (index into `parents` of the
  version folder, set only when the version folder is used).
- `detail::addResource(CollectionSession&, const core::ItemPath& start, const GeneratedResource&)`:
  unchanged signature; `start` is where `parents` begin.
- `CollectionTree::newResource(CollectionSession*, const core::GeneratedResource&)` and
  `CollectionTree::askNewResource(CollectionSession*)`: the folder argument is gone; they pass `{}`.

- [ ] **Step 1: Write the failing core tests** (`tests/core/resource_test.cpp`)

  - `ParentsFollowPath`: `/api/v1/users` → `parents == {"api","v1"}`, `versionIndex == 1`, list URL
    `/api/{{ParentDir(1)}}/users`.
  - `ParentDirCountsFoldersBetween`: `https://h/api/v1/admin/users` → `parents == {"api","v1","admin"}`,
    list URL `https://h/api/{{ParentDir(2)}}/admin/users`.
  - `PlaceholdersAreNotFolders`: `{{base_url}}/users/{{user_id}}/posts` → `parents == {"users"}`,
    no `versionIndex`, URL as typed.
  - `NoParentsForTopResource`: `/users` → `parents` empty.
  - `VersionOffKeepsFolderPlain`: `/api/v1/tags`, `useVersionFolder = false` → `parents ==
    {"api","v1"}`, no `versionIndex`, URL `/api/v1/tags`, create script uses `collection.set`.
  - Update existing tests that read `versionFolder`.

- [ ] **Step 2: Run them to see them fail**

Run: `cmake --build --preset dev && ctest --preset dev -R Resource`
Expected: build errors on `parents` / `versionIndex`.

- [ ] **Step 3: Implement in `resource.cpp`**

`parents` = non-empty, non-placeholder segments after the scheme and host and before the base.
`n` for `ParentDir(n)` = `parents.size() - versionIndex`. The create script uses `folder` when
`versionIndex` is set.

- [ ] **Step 4: Write the failing UI and MCP tests** (`tests/ui/collection_tree_test.cpp`)

  - Update `NewResourceCreatesVersionAndFiles` / `ReusesExistingVersionFolder`: path
    `{"api","v1","categories"}`, files under `api/v1/categories/`, variable on `api › v1`.
  - `NewResourceReusesExistingFolders`: add `api` then `api › v1`, select `api › v1`, call
    `newResource` → path `{"api","v1","categories"}`; `api` has one child folder `v1`
    (no `v1 › v1`); `v1` declares `categories:last_id` once.
  - `NewResourceCreatesMissingLevels`: add only `api` → `api › v1 › categories`, `v1` created
    with the variable.
  - `NewResourceTwiceAddsSecondFolder`: run twice → two resource folders under `api › v1`
    (second slug differs), variable declared once.
  - `tests/mcp/vars_tools_test.cpp`: `create_resource_folder` with `{{base_url}}/api/v1/categories`
    returns `path == ["api","v1","categories"]`.

- [ ] **Step 5: Implement `addResource` and drop the tree's folder argument**

Walk `parents` from `start`: reuse the first child folder with the same name, else
`session.addFolder`. Declare the variable on the version level (unless it declares it), or on the
collection when there is no version level (the current "declared" rules stay). Then
`importFolder` the resource under the last level. Update the doc comments.

- [ ] **Step 6: Update the manual and `docs/mcp.md`**

New Resource section: folders follow the path from the collection root, existing folders of the
same name are reused, `ParentDir(n)` counts the folders up to the version folder, placeholders are
not folders. Remove "the folder goes directly where you clicked".

- [ ] **Step 7: Run the whole suite**

Run: `cmake --build --preset dev && ctest --preset dev`
Expected: all pass.

- [ ] **Step 8: Commit**

```bash
git commit -s -m "New Resource: folders follow the full path from the root" -- <changed files>
```

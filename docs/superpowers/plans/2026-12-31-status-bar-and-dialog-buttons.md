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

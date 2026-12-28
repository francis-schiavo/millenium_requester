# Italic Unsaved Tabs Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Tab titles are italic (with a "Not saved: …" tooltip) only when the request is really not
saved; the `• ` prefix goes away.

**Architecture:** `RequestTabs` owns an "unsaved reason" per tab (set by the wiring for collection
tabs, derived from `typed` for scratch tabs) and marks the title with a leading U+200B; the
`RequestTabBar` proxy style draws marked titles in italic and sizes them for it. `CollectionWiring`
computes each collection tab's reason from orphan state and the session's failed-save state.

**Tech Stack:** C++20, Qt 6 Widgets, GoogleTest.

**Spec:** `docs/superpowers/specs/2026-12-28-italic-unsaved-tabs-design.md`

## Global Constraints

- Tooltip copy exactly: `Not saved: typed in a new tab`, `Not saved: <save error>`
  (`CollectionSession::lastSaveError()`), `Not saved: the file was removed`.
- No mark while an edit only waits for autosave (`kAutosaveDelay`, 500 ms).
- Qt floor is 6.5 (`find_package(Qt6 6.5 …)`): do not use `QStyleOptionTab::tabIndex`.
- `///` doc on every public function; UI tests use `waitFor`/`FIND` (`tests/support/qt_wait.h`),
  never `QTRY_*`; `clang-format -i`; `git commit -s`.
- `setModified`/`isModified` keep their meaning ("edits not on disk yet") for the quit and save
  logic and existing tests, but no longer change the title.

## Review Focus

- A failed save that later succeeds (folder writable again, no new edit): italic clears. Task 2.
- Typing right after a failure, while retries keep failing: italic stays, no flicker. Task 2.
- An orphaned tab that the user edits and that is recreated: italic clears. Task 2.
- A long italic title in a crowded bar: elided, never drawn past its tab. Task 1 (size hint test).
- Skin switch while a tab is italic: still italic (proxy style re-created). Task 1.

---

### Task 1: Italic titles and reasons in `RequestTabs` / `RequestTabBar`

**Files:**
- Modify: `src/ui/include/mr/ui/request_tabs.h`, `src/ui/src/request_tabs.cpp`,
  `src/ui/src/request_tab_bar.h`, `src/ui/src/request_tab_bar.cpp`
- Test: `tests/ui/request_tabs_test.cpp`

**Interfaces:**
- Produces (in `RequestTabs`):
  - `void setUnsavedReason(RequestEditor* editor, const QString& reason);` — "Sets why the request
    in `editor` is not saved (empty: it is, or only waits for autosave); the title turns italic
    and the tooltip says `Not saved: <reason>`."
  - `[[nodiscard]] QString unsavedReason(RequestEditor* editor) const;` — the reason set, else
    `"typed in a new tab"` for a typed scratch tab (`isTypedScratch`), else empty.
- Produces (in `detail`, `request_tab_bar.h`): `inline constexpr QChar kUnsavedMark{0x200B};` and
  `RequestTabBar::tabSizeHint(int index) const override`.

- [ ] **Step 1: Replace `ModifiedMarkerAndTitle` with failing tests**

```cpp
TEST(RequestTabs, ModifiedNoLongerChangesTitle) {
    RequestTabs tabs;
    RequestEditor* e = tabs.openItem("/c", {"p"}, makeItem("Create pet", "POST"));
    tabs.setModified(e, true);
    EXPECT_EQ(tabs.tabText(tabs.indexOf(e)), "POST Create pet");
    EXPECT_TRUE(tabs.isModified(e));
}

TEST(RequestTabs, UnsavedReasonMarksTitleAndTooltip) {
    RequestTabs tabs;
    RequestEditor* e = tabs.openItem("/c", {"p"}, makeItem("Create pet", "POST"));
    const int i = tabs.indexOf(e);
    tabs.setUnsavedReason(e, "the file was removed");
    EXPECT_EQ(tabs.unsavedReason(e), "the file was removed");
    EXPECT_EQ(tabs.tabText(i), QString(QChar(0x200B)) + "POST Create pet");
    EXPECT_EQ(tabs.tabToolTip(i), "Not saved: the file was removed");
    tabs.setUnsavedReason(e, {});
    EXPECT_EQ(tabs.tabText(i), "POST Create pet");
    EXPECT_TRUE(tabs.tabToolTip(i).isEmpty());
}

TEST(RequestTabs, TypedScratchIsUnsaved) {
    RequestTabs tabs;
    RequestEditor* e = tabs.openScratch();
    EXPECT_TRUE(tabs.unsavedReason(e).isEmpty());
    QTest::keyClicks(e->findChild<QLineEdit*>("urlEdit"), "x");
    EXPECT_EQ(tabs.unsavedReason(e), "typed in a new tab");
    EXPECT_EQ(tabs.tabToolTip(tabs.indexOf(e)), "Not saved: typed in a new tab");
}

TEST(RequestTabs, HistoryTabUntypedIsNotUnsaved) {
    RequestTabs tabs;
    core::HistoryEntry entry; // fill the minimum the file's other history tests use
    RequestEditor* e = tabs.openFromHistory(entry);
    EXPECT_TRUE(tabs.unsavedReason(e).isEmpty());
}

TEST(RequestTabs, ItalicTitleIsDrawnAndSizedForIt) {
    RequestTabs tabs;
    RequestEditor* a = tabs.openItem("/c", {"a"}, makeItem("Same title", "GET"));
    RequestEditor* b = tabs.openItem("/c", {"b"}, makeItem("Same title", "GET"));
    tabs.resize(800, 300);
    tabs.show();
    const QImage plain = tabs.tabBar()->grab(tabs.tabBar()->tabRect(tabs.indexOf(b))).toImage();
    tabs.setUnsavedReason(b, "x");
    const QImage italic = tabs.tabBar()->grab(tabs.tabBar()->tabRect(tabs.indexOf(b))).toImage();
    EXPECT_NE(plain, italic);
    EXPECT_GE(tabs.tabBar()->tabSizeHint(tabs.indexOf(b)).width(),
              tabs.tabBar()->tabSizeHint(tabs.indexOf(a)).width());
}
```

Add a skin-switch check to the last test if the file already has a helper that applies a skin;
otherwise leave it to the existing appearance tests.

- [ ] **Step 2: Run** `cmake --build --preset dev` — compile fails (no `setUnsavedReason`).
- [ ] **Step 3: Implement.**
  - `TabInfo` gets `QString unsavedReason`. `refreshTitle` drops the `• ` prefix and prefixes
    `kUnsavedMark` when `unsavedReason(editor)` is non-empty; it also sets the tab tooltip
    (`"Not saved: " + reason`, or empty). The `edited` lambda already calls `refreshTitle`, so a
    first keystroke in a scratch tab marks it.
  - `TitleStyle::drawItemText`: when the (de-`&&`-ed) text starts with `kUnsavedMark`, draw with
    `painter->font()` made italic (save/restore the painter); `titleMethodSpan` skips the mark
    instead of `• `. Update the header comment of `RequestTabBar` (no more `• `).
  - `RequestTabBar::tabSizeHint`: base hint, plus, for a marked title, the extra width of the
    title in the italic font over the regular font (`QFontMetrics::horizontalAdvance`, rounded up).
  - Update the `///` docs of `setModified`/`isModified` (no visual effect).
- [ ] **Step 4: Run** `ctest --preset dev -R "RequestTabs\."` — PASS.
- [ ] **Step 5: Commit** `ui: italic titles for unsaved tabs`.

### Task 2: Collection tabs: failed saves and removed files

**Files:**
- Modify: `src/ui/include/mr/ui/collection_session.h`, `src/ui/src/collection_session.cpp`,
  `src/ui/src/collection_wiring.h`, `src/ui/src/collection_wiring.cpp`,
  `docs/manual/02-requests-and-responses.md`
- Test: `tests/ui/collection_tree_test.cpp`

**Interfaces:**
- Consumes: `RequestTabs::setUnsavedReason`, `unsavedReason` (Task 1).
- Produces: `[[nodiscard]] bool CollectionSession::hasPendingEdits(const core::ItemPath& path) const;`
  — "True while edits of the request at `path` are not on disk yet (`dirty_` and in `pending_`)."
  And private `void CollectionWiring::refreshUnsaved(CollectionSession* session);`.

- [ ] **Step 1: Change and add tests**
  - `EditingInTabAutosavesToDisk` (line ~168): replace the `"• "` check with
    `EXPECT_TRUE(tabs->unsavedReason(tabs->currentEditor()).isEmpty()); // no mark while waiting`.
  - Line ~230: replace the `"• "` check with `EXPECT_TRUE(tabs->unsavedReason(...).isEmpty())`.
  - `RequestRemovedOnDiskKeepsTabOpen`: after each `isModified(editor)` that is true, also
    `EXPECT_EQ(tabs->unsavedReason(editor), "the file was removed");`; after the edit that
    recreates the file, `waitFor` the reason to be empty.
  - New `FailedSaveShowsItalicUntilSaved` (skip when `geteuid() == 0`, as in
    `collection_session_test.cpp:900`): open `listPets`, make `file("pets")` read-only
    (`ReadOwner | ExeOwner`), type `/x` in the URL; `waitFor` the reason to start with
    `"Collection folder"` or be non-empty and equal to `session->lastSaveError()`, and the
    tooltip to equal `"Not saved: " + session->lastSaveError()`; type `/y` and
    `EXPECT_FALSE(reason.isEmpty())` at once; restore the permissions; `waitFor` the reason to
    be empty with no new edit.
- [ ] **Step 2: Run** `ctest --preset dev -R "CollectionTree\."` — the changed and new tests FAIL.
- [ ] **Step 3: Implement.**
  - `refreshUnsaved(session)`: for each editor of the session, reason =
    `"the file was removed"` if in `orphans_`; else `session->lastSaveError()` if
    `session->hasPendingEdits(tabs_->pathOf(editor))` and that error is non-empty; else empty.
  - Call it from `onEdited` (every branch, after its existing `setModified`), `onSaved`, the
    orphan/back-on-disk handling, and on the session's `problem` signal (connect next to the
    existing `problem` → `statusMessage` connection). Keep the existing `setModified` calls.
- [ ] **Step 4: Manual:** in chapter 2, in the tabs section, add: "An italic tab title means its
  request is not saved: an `Untitled` or History tab you typed in, a request whose file was
  removed, or edits the app could not save. Point at the tab to see why."
- [ ] **Step 5: Run** full `ctest --preset dev -j8` — PASS (manual tests included).
- [ ] **Step 6: Commit** `ui: italic tabs for failed saves and removed files`.

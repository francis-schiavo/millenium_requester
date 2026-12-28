# Duplicate a Folder Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Duplicate in the collection tree copies a whole folder tree, not only a request.

**Architecture:** A deep copy of `core::Folder` in `mr_core` (new top slug, placed after the
original), wrapped by `CollectionSession` like `duplicateRequest` (reserved on-disk names, then the
normal structural save), dispatched by `CollectionTree::duplicateItem` by item kind.

**Tech Stack:** C++20, Qt 6 Widgets, GoogleTest.

**Spec:** `docs/superpowers/specs/2026-12-28-duplicate-folder-design.md`

## Global Constraints

- No Qt in `mr_core`; `///` doc comment on every public function; namespaces `mr::core`, `mr::ui`.
- New slugs avoid every name in use on disk (`withReservedSlugs`); never copy, touch or delete files
  the app did not write.
- UI tests use `waitFor`/`FIND` from `tests/support/qt_wait.h`, never `QTRY_*`.
- Build/test: `cmake --build --preset dev && ctest --preset dev`; format with `clang-format -i`;
  commit with `git commit -s`.

## Review Focus

- Copy name collides with a sibling ("Pets copy" already exists): slug gets `-2`, name stays
  "Pets copy" (as requests do). Test in Task 1.
- A stray file or directory named `pets-copy` in the parent on disk: the copy takes another slug and
  the stray stays untouched. Test in Task 2.
- Stray files inside the original folder directory are not copied. Test in Task 2.
- Nested folders three levels deep keep order, scripts and auth. Test in Task 1 (two levels) and
  Task 2 (on disk).
- Root selected: Duplicate disabled, `duplicateFolder({})` returns nullopt. Tests in Tasks 1 and 3.

---

### Task 1: `core::duplicateFolder`

**Files:**
- Modify: `src/core/include/mr/core/collection.h`, `src/core/src/collection.cpp`
- Test: `tests/core/collection_test.cpp`

**Interfaces:**
- Produces: `std::optional<ItemPath> duplicateFolder(Collection& c, const ItemPath& path);`
  in `mr::core`. Doc: "Copies a folder and everything in it (name + " copy") right after the
  original; only the copy's own slug is new. Returns the copy's path; nullopt for the root or a
  missing folder."

- [ ] **Step 1: Write failing tests** (use the file's `folder`/`req` helpers)

```cpp
TEST(Collection, DuplicateFolderCopiesTreeAfterOriginal) {
    Collection c;
    Folder pets = folder("pets", "Pets");
    pets.preRequestScript = "pre();";
    pets.testScript = "test();";
    pets.auth.kind = AuthKind::Bearer;
    Folder inner = folder("inner", "Inner");
    inner.requests = {req("a", "A")};
    inner.order = {"a"};
    pets.folders = {inner};
    pets.requests = {req("b", "B")};
    pets.order = {"b", "inner"};
    c.root.folders = {pets, folder("z", "Z")};
    c.root.order = {"pets", "z"};
    auto p = duplicateFolder(c, {"pets"});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"pets-copy"}));
    EXPECT_EQ(c.root.order, (Slugs{"pets", "pets-copy", "z"}));
    const Folder* copy = findFolder(c, *p);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(copy->name, "Pets copy");
    Folder expected = *findFolder(c, {"pets"});
    expected.slug = "pets-copy";
    expected.name = "Pets copy";
    EXPECT_EQ(*copy, expected);
    EXPECT_NE(findRequest(c, {"pets-copy", "inner", "a"}), nullptr);
}

TEST(Collection, DuplicateFolderAvoidsSiblingSlug) {
    Collection c;
    c.root.folders = {folder("pets", "Pets"), folder("pets-copy", "Pets copy")};
    c.root.order = {"pets", "pets-copy"};
    auto p = duplicateFolder(c, {"pets"});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (ItemPath{"pets-copy-2"}));
    EXPECT_EQ(c.root.order, (Slugs{"pets", "pets-copy-2", "pets-copy"}));
}

TEST(Collection, DuplicateFolderRefusesRootAndMissing) {
    Collection c;
    c.root.requests = {req("a", "A")};
    EXPECT_FALSE(duplicateFolder(c, {}).has_value());
    EXPECT_FALSE(duplicateFolder(c, {"nope"}).has_value());
    EXPECT_FALSE(duplicateFolder(c, {"a"}).has_value()); // a request, not a folder
}
```

Also add a missing-from-order case mirroring `DuplicateMissingFromOrderIsAppended`.

- [ ] **Step 2: Run, expect compile failure** — `cmake --build --preset dev` (no `duplicateFolder`).
- [ ] **Step 3: Implement** next to `duplicateRequest`, same shape: `splitPath`, copy the folder,
  `copy.name += " copy"`, `copy.slug = uniqueSlug(*parent, copy.name)`, insert after the original
  in `order` (append when absent), push into `parent->folders`. Copy before `push_back` (reallocation).
- [ ] **Step 4: Run** `ctest --preset dev -R Collection` — PASS.
- [ ] **Step 5: Commit** `core: duplicateFolder copies a folder tree`.

### Task 2: `CollectionSession::duplicateFolder`

**Files:**
- Modify: `src/ui/include/mr/ui/collection_session.h`, `src/ui/src/collection_session.cpp`
- Test: `tests/ui/collection_session_test.cpp`

**Interfaces:**
- Consumes: `core::duplicateFolder` (Task 1).
- Produces: `std::optional<core::ItemPath> CollectionSession::duplicateFolder(const core::ItemPath& path);`
  Doc: "Duplicates the folder at `path` with everything in it and saves; nullopt for the root or a
  missing folder. The copy's slug avoids every name in use on disk."

- [ ] **Step 1: Write failing tests** in the existing fixture (collection "Pets", request
  `list-pets` at root). Build a folder with `session->addFolder({}, "Dogs")`, a request in it via
  `addRequest`, folder scripts set through the same path the Properties dialog uses
  (`updateFolder`, or whatever the session exposes for folder settings), then `flush()`.
  - `DuplicateFolderWritesTree`: `duplicateFolder({"dogs"})` returns `{"dogs-copy"}`;
    `file("dogs-copy/folder.yaml")` contains `Dogs copy`; the request file and `_folder.pre.js`
    exist under `dogs-copy/` with the original's content; the original's files are byte-identical.
  - `DuplicateFolderSkipsStrayFilesAndNames`: write `file("dogs/notes.txt")` and
    `QDir(dir).mkpath("dogs-copy")` (plain directory) before duplicating. The copy's slug is not
    `dogs-copy`; `notes.txt` does not exist in the copy; `dogs-copy/` is still empty; `notes.txt`
    in `dogs/` is unchanged.
  - `DuplicateFolderRootRefused`: `duplicateFolder({})` returns nullopt and writes nothing.
- [ ] **Step 2: Run, expect compile failure.**
- [ ] **Step 3: Implement** like `duplicateRequest` (`syncWithDisk`, `withReservedSlugs(parent, {}, …)`,
  `afterStructuralChange`). Insert every request path under the copy into `pending_` so
  `unsavedRequestNames` lists them if the save fails.
- [ ] **Step 4: Run** `ctest --preset dev -R CollectionSession` — PASS.
- [ ] **Step 5: Commit** `ui: session duplicates folders`.

### Task 3: Tree menu, docs

**Files:**
- Modify: `src/ui/src/collection_tree_menu.cpp` (line ~229), `src/ui/src/collection_tree.cpp`
  (`duplicateItem`), `src/ui/include/mr/ui/collection_tree.h` (doc of `duplicateItem`),
  `docs/manual/03-collections-and-files.md` (Duplicate row)
- Test: `tests/ui/collection_tree_test.cpp`

**Interfaces:**
- Consumes: `CollectionSession::duplicateFolder` (Task 2), `duplicateRequest` (existing).

- [ ] **Step 1: Change the existing menu test** (around line 462): with `{"pets"}` selected,
  `D&uplicate` is enabled; root stays disabled. Add `DuplicateFolderSelectsCopy`: trigger
  Duplicate on `{"pets"}`; the root item's children contain the copy's text, the copy is
  `currentItem()` and its children match the original's.
- [ ] **Step 2: Run, expect FAIL.**
- [ ] **Step 3: Implement:** enable when `kind == Kind::Request || kind == Kind::Folder`;
  `duplicateItem` calls `duplicateFolder` when `core::findFolder(session->collection(), path)` is
  non-null, else `duplicateRequest`; on success select and scroll to the copy (as `moveItem` does).
  Selecting the copy applies to requests too (planner's call: one behavior for both). Header doc:
  "Duplicates the request or folder at `path` and selects the copy; reports failure on the status
  bar."
- [ ] **Step 4: Manual row:** `| **Duplicate** | Makes a copy next to it; a folder is copied with
  everything in it. |`
- [ ] **Step 5: Run** full `ctest --preset dev` (includes manual tests) — PASS; `clang-format -i`
  on changed files.
- [ ] **Step 6: Commit** `ui: Duplicate on folders`.

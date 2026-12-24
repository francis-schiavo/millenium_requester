# Method Colours and Tab Closing Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Colour the HTTP method word in the collection tree, the request tab titles and the
History list (colours per skin), and add Close / Close Others / Close to the Left / Close to the
Right / Close All to a right-click menu on the request tabs.

**Architecture:** Skins gain an optional `"methods"` object; `applySkin` publishes the active
colours as an application property, read at paint time by a small private helper
(`methodColor`). A shared item delegate paints the tree and History rows with only the method word
coloured; a `QTabBar` subclass paints the tab titles the same way. The tab menu and bulk close live
in `RequestTabs`.

**Tech Stack:** C++20, Qt 6 Widgets (6.5 minimum), GoogleTest with `tests/support/qt_wait.h`.

**Spec:** `docs/superpowers/specs/2026-12-24-method-colours-and-tab-closing-design.md`

## Global Constraints

- Coloured places: collection tree, request tab titles, History list. Not the Runner, not the editor's method box.
- Only the method word is coloured; names, URLs, times and statuses keep the normal text colour.
- A selected tree/History row paints the method in the palette's `HighlightedText` (never the method colour).
- Methods are matched without case (`get` uses the GET colour). The tree's `DEL`/`OPT` use the DELETE/OPTIONS colours.
- A method with no colour (custom methods, or the `high-contrast` skin) is painted in the normal text colour.
- Colours follow a skin switch at run time (View › Skin) without restarting.
- Built-in colours, `win2000`: GET `#0f5c24`, POST `#7f3d00`, PUT `#0a4f9c`, PATCH `#6a2fa8`, DELETE `#9e0f16`, HEAD `#474e57`, OPTIONS `#474e57`.
- Built-in colours, `modern-light` and the light default: GET `#17702f`, POST `#9a4a00`, PUT `#0a4f9c`, PATCH `#6a2fa8`, DELETE `#b0151d`, HEAD `#4f5761`, OPTIONS `#4f5761`.
- Built-in colours, `modern-dark` and the dark default: GET `#6cd38a`, POST `#ffad5c`, PUT `#7cb8ff`, PATCH `#c99cff`, DELETE `#ff7b7b`, HEAD `#b0b8c0`, OPTIONS `#b0b8c0`.
- `high-contrast` has `"methods": {}` (an empty object means: no method colours).
- A skin without `"methods"` gets the light default when its palette `Base` has `lightnessF() >= 0.5`, else the dark default.
- `"methods"` keys: 1–32 characters of `A–Z a–z 0–9 - _`, stored upper-case; at most 32 entries.
- Skin warnings (shown as `Skin "<id>": <message>`, the skin still loads):
  `"methods" must be an object` (whole entry ignored, defaults used);
  `"<key>" is not a method name` (that entry ignored);
  `"<value>" is not a colour for method <KEY>` (that entry ignored);
  `Only the first 32 methods are used` (the rest ignored).
- Tab menu entries, in order: `Close`, `Close Others`, `Close to the Left`, `Close to the Right`, `Close All`. Disabled when they would close nothing.
- Every close goes through `RequestTabs::closeTabAt` (cancels a running send, removes the tab); closing every tab leaves one `Untitled` tab.
- Only a bulk close (all entries but `Close`) that would drop scratch tabs the user typed in asks first: title `Close tabs`, text `Close 1 Untitled tab you typed in? It is not saved.` or `Close <n> Untitled tabs you typed in? They are not saved.`, buttons `Close anyway` and `Cancel`. Cancel closes nothing.
- AGENTS.md: `///` on every public symbol; UI tests use `waitFor`/`FIND`, never `QTRY_*`; docs quote the code's exact texts; `git commit -s`, commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

1. A user skin with a hostile `"methods"` (an array, 2,000 keys, a 60 KB key, `"GET": 5`) must load with warnings, never crash or stall.
2. Switching skins while the tree, tabs and History are visible must repaint with the new colours (no stale colours until restart).
3. Long tab titles elide as before, and the `• ` modified marker stays uncoloured in front of the method.
4. Bulk close while a request in a closed tab is sending must cancel it without a crash (the editor is deleted later).
5. A History tab opened from a history entry and not typed in must not trigger the scratch question.

Each is pinned by a test in the owning task below.

---

### Task 1: Method colours in skins

**Files:**
- Modify: `src/ui/include/mr/ui/skin.h`, `src/ui/src/skin.cpp`
- Create: `src/ui/src/method_colors.h`, `src/ui/src/method_colors.cpp` (private to mr_ui; add to `src/ui/CMakeLists.txt`)
- Modify: `src/ui/skins/{win2000,modern-light,modern-dark,high-contrast}/skin.json`
- Modify: `docs/skins.md` (field table row, warnings table rows), `docs/manual/10-skins-and-preferences.md` (a short "Method colours" paragraph under Make your own skin)
- Test: `tests/ui/skin_test.cpp`

**Interfaces:**
- Produces: `Skin::methodColors` (`QHash<QString, QColor>`, upper-case keys; empty = no colours).
- Produces (in `method_colors.h`, namespace `mr::ui::detail`):
  - `QHash<QString, QColor> defaultMethodColors(const QPalette& palette);` — the light or dark default per the Global Constraints rule.
  - `QColor methodColor(const QString& method);` — reads the application property `mr.methodColors` (a `QVariantHash` of upper-case name → `QColor`) set by `applySkin`; matches without case and maps `DEL`→`DELETE`, `OPT`→`OPTIONS`; returns an invalid `QColor` when there is none (no app, no entry).
  - `inline constexpr int kMethodRole = Qt::UserRole + 100;` — item data role holding the request's method (`QString`) for the delegate in Task 3.
- `applySkin` also sets `app.setProperty("mr.methodColors", ...)`.

- [ ] **Step 1: Write the failing tests** in `tests/ui/skin_test.cpp`:
  - `Skin.BuiltInMethodColours`: for each built-in id, `findSkin(builtInSkins(), id)->methodColors` equals the Global Constraints table (`win2000` GET `#0f5c24` … ; `high-contrast` empty).
  - `Skin.MethodColoursAreReadable`: for each built-in skin and method, WCAG contrast against the skin palette's `Base` and `Window` is ≥ 4.5 (write a small `contrast(QColor, QColor)` helper in the test).
  - `Skin.UserSkinWithoutMethodsGetsDefaults`: a user skin with a dark `Base` (`#101010`) gets the dark default; one with `#fafafa` gets the light default.
  - `Skin.UserSkinMethods`: `"methods": {"get": "#123456", "PURGE": "teal"}` → `methodColors["GET"] == QColor("#123456")`, `["PURGE"] == QColor("teal")`, and no other keys (a skin that sets `"methods"` replaces the defaults completely).
  - `Skin.BadMethodsAreWarnedAndSkipped`: `"methods": [1]` → warning `Skin "<id>": "methods" must be an object` and the defaults; `{"G ET": "#000"}` → `"G ET" is not a method name`; `{"GET": 5}` → `"5" is not a colour for method GET` (use the value as JSON text); 40 valid keys → `Only the first 32 methods are used` and 32 entries; a 60 KB key (skin.json is capped at 64 KB) → `is not a method name` warning and the skin loads in under 1 s.
  - `Skin.ApplySkinPublishesMethodColours`: after `applySkin(*qApp, skin)`, `detail::methodColor("get")` is the skin's GET colour, `methodColor("DEL")` its DELETE colour, `methodColor("PURGE")` invalid; after applying `high-contrast`, `methodColor("GET")` is invalid.
- [ ] **Step 2: Run** `cmake --build --preset dev && ctest --preset dev -R "^Skin\."` — the new tests fail (no `methodColors`).
- [ ] **Step 3: Implement** the parsing in `skin.cpp` next to `readPalette` (same warning list, messages exactly as in Global Constraints), the built-in `skin.json` entries, `defaultMethodColors`, `methodColor` and the property in `applySkin`.
- [ ] **Step 4: Run** the `Skin.*` tests and the whole `ctest --preset dev`; all pass.
- [ ] **Step 5: Docs:** `docs/skins.md` gets the `methods` row in the field table (keys, `{}` meaning no colours, the light/dark default rule) and the four warnings in the warnings table; chapter 10 gets a few lines on method colours. Commit `ui: method colours in skins`.

### Task 2: Tab context menu and bulk close

**Files:**
- Modify: `src/ui/include/mr/ui/request_tabs.h`, `src/ui/src/request_tabs.cpp`
- Modify: `docs/manual/02-requests-and-responses.md` (a "Closing tabs" paragraph after the tabs table, mentioning middle-click, the menu and the scratch question)
- Test: `tests/ui/request_tabs_test.cpp`

**Interfaces:**
- Produces in `RequestTabs`:
  - `enum class CloseScope { This, Others, Left, Right, All };`
  - `void closeTabs(CloseScope scope, int index);` — closes per scope relative to `index` via `closeTabAt`; for any scope but `This`, first counts the scratch tabs it would close that were typed in, and asks (Global Constraints text) if there is at least one.
  - `QMenu* tabMenu(int index);` — builds the five actions (texts and order from Global Constraints, `objectName`s `closeTab`, `closeOthers`, `closeLeft`, `closeRight`, `closeAll`) with their enabled state; shown on `customContextMenuRequested` of the tab bar.
  - `bool isTypedScratch(RequestEditor* editor) const;` — scratch tab (no collection) whose editor emitted `edited()` after it was opened.
  - `void setCloseConfirmForTesting(std::function<bool(int typedScratchCount)> confirm);` — replaces the question in tests; `nullptr` restores it.
- Task 3 replaces the tab bar with `setTabBar(new RequestTabBar)`; build the menu on `tabBar()` signals so it keeps working after that.

- [ ] **Step 1: Write the failing tests** in `tests/ui/request_tabs_test.cpp` (open collection tabs and scratch tabs as the existing tests do):
  - `RequestTabs.MenuEntriesAndEnabledState`: with tabs A B C, `tabMenu(0)`: `closeLeft` disabled, others enabled; `tabMenu(2)`: `closeRight` disabled; one tab: `closeOthers`, `closeLeft`, `closeRight` disabled, `closeTab` and `closeAll` enabled. Action texts equal the Global Constraints list in order.
  - `RequestTabs.CloseScopes`: A B C D E, `closeTabs(Others, 2)` leaves C; again with `Left, 2` leaves C D E; `Right, 2` leaves A B C; `All, 0` leaves one tab titled `Untitled`; `This, 1` leaves A C D E.
  - `RequestTabs.BulkCloseAsksOnlyForTypedScratch`: a typed scratch tab plus a collection tab: `closeTabs(All, 0)` calls the confirm hook once with `1`; returning `false` closes nothing; returning `true` closes both. With an untyped scratch tab and a History tab (`openHistory`) the hook is not called. `closeTabs(This, i)` on the typed scratch tab does not call it.
  - `RequestTabs.QuestionText`: with no test hook, the question box (found with `FIND`/`waitFor` and closed with Cancel) has title `Close tabs` and text `Close 2 Untitled tabs you typed in? They are not saved.` for two typed tabs.
  - `RequestTabs.BulkCloseCancelsRunningSend`: start a send to the 127.0.0.1 test server's slow endpoint in tab B, `closeTabs(All, 0)`; `waitFor` the request to end, no crash, one `Untitled` tab left.
- [ ] **Step 2: Run** `ctest --preset dev -R "^RequestTabs\."` — new tests fail to compile or fail.
- [ ] **Step 3: Implement** in `request_tabs.cpp`: set `Qt::CustomContextMenu` on the tab bar, `tabMenu`, `closeTabs` (collect the editors to close first, then close each by its current index), `isTypedScratch` (flag in `TabInfo`, set from `edited()` connected after the editor is loaded), the question as a `QMessageBox` with `Close anyway`/`Cancel`.
- [ ] **Step 4: Run** the `RequestTabs.*` tests and the whole dev suite; all pass.
- [ ] **Step 5: Docs** (chapter 02, exact menu texts and the question text) and commit `ui: close others, left, right and all tabs`.

### Task 3: Paint the method word in colour

**Files:**
- Create: `src/ui/src/method_delegate.h`, `src/ui/src/method_delegate.cpp`, `src/ui/src/request_tab_bar.h`, `src/ui/src/request_tab_bar.cpp` (add to `src/ui/CMakeLists.txt`)
- Modify: `src/ui/src/collection_tree.cpp` (set `detail::kMethodRole` on request items; install the delegate), `src/ui/src/history_dock.cpp` (same for rows), `src/ui/src/request_tabs.cpp` (only `setTabBar(new detail::RequestTabBar(this))` in the constructor)
- Modify: `docs/manual/02-requests-and-responses.md` (one line: the method word is coloured in the tree, tabs and History, by skin)
- Test: create `tests/ui/method_colours_test.cpp` (add to `tests/CMakeLists.txt`)

**Interfaces:**
- Consumes: `detail::methodColor`, `detail::kMethodRole` (Task 1); `RequestTabs` (Task 2).
- Produces:
  - `class detail::MethodDelegate : public QStyledItemDelegate` — if the index has `kMethodRole` data and `methodColor` is valid, paints the row's text with the first whole-word occurrence of the displayed method (`DEL`/`OPT` in the tree) in that colour and the rest normally; selected rows and rows without a colour paint as `QStyledItemDelegate` does. Elides like the base delegate.
  - `class detail::RequestTabBar : public QTabBar` — paints each tab's title with the method word (the first word after an optional `• `) in `methodColor`; keeps tab text, elision, close buttons and drag-to-move unchanged.
  - `std::pair<qsizetype, qsizetype> detail::methodSpan(const QString& text, const QString& method);` — start and length of the first whole-word, case-insensitive occurrence of `method` in `text` (or of `DEL`/`OPT` for `DELETE`/`OPTIONS`); `{-1, 0}` if none. Used by both painters.

- [ ] **Step 1: Write the failing tests** in `tests/ui/method_colours_test.cpp`:
  - `MethodSpan.FindsTheMethodWord`: `methodSpan("GET users", "GET") == {0,3}`; `("• POST login", "POST") == {2,4}`; `("12:00:01  DELETE  204  http://x", "DELETE") == {10,6}`; `("DEL item", "DELETE") == {0,3}`; `("GETTER", "GET") == {-1,0}`; `("get x", "GET") == {0,3}`.
  - `MethodColours.TreeRowPaintsOnlyTheMethod`: apply `win2000`, show a collection with a GET request, `grab()` the tree; the row's pixels include `#0f5c24` inside the method's text rectangle and none of it to the right of the method word.
  - `MethodColours.SelectedRowUsesHighlightedText`: select that row; the grab has no `#0f5c24` pixels in the row.
  - `MethodColours.HistoryRowsAndTabsAreColoured`: a History entry with POST and an open POST tab show `#7f3d00` pixels in the History row and in the tab title.
  - `MethodColours.FollowSkinSwitch`: switch to `modern-dark` with the widgets shown; after repaint the tree shows `#6cd38a` and no `#0f5c24`; switch to `high-contrast`: no method-colour pixels at all.
  - `MethodColours.TabTitlesStayIntact`: tab text is still `• GET name` when modified, a 200-character name elides (the tab is no wider than before the change for the same text), the `•` is not in the method colour, close buttons work and `tabBar()->isMovable()` is still true.
  Compare pixel colours with a tolerance of 24 per channel (anti-aliasing).
- [ ] **Step 2: Run** `ctest --preset dev -R "MethodSpan|MethodColours"` — fail.
- [ ] **Step 3: Implement** the delegate, the tab bar and the wiring; the tree and History store the request method in `kMethodRole`.
- [ ] **Step 4: Run** the new tests and the whole dev and ci suites (ci with warnings as errors); all pass. Run clang-tidy as CI does on the changed `src` files.
- [ ] **Step 5: Docs** line and commit `ui: colour the method word in the tree, tabs and history`.

## Execution order

Tasks 1 and 2 touch no common file and may run in parallel (separate worktrees, cherry-picked).
Task 3 needs both. One push at the end.

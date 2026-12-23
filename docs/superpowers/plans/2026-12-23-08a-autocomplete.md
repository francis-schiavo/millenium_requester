# Plan 8a: Variable autocomplete and snake_case names — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Variable names become snake_case only (refused on load, on entry, in scripts; import
creates snake_case names), and every field the app resolves `{{var}}` in gets colouring, tooltips
and a completion popup opened by typing `{{`.

**Architecture:** `mr_core` gets the name rule and a list of all variables in scope; storage,
scripting and OpenAPI enforce or produce the rule. In `mr_ui` one `VariableCompleter` attaches to
line edits, the code editor and table cell editors; `FieldTable` gets a delegate for colouring and
tooltips; auth and options line edits reuse `UrlVariableHighlighter`.

**Tech Stack:** C++20, Qt 6 Widgets, GoogleTest, CMake presets `dev` / `ci`.

**Spec:** `docs/superpowers/specs/2026-12-23-plan-8-learnability-design.md` (sections "Variable
names are snake_case" and "8a Variable autocomplete — design").

## Global Constraints

- A variable name matches `^[a-z][a-z0-9_]*$`. No migration (no users yet).
- The rule text, used everywhere a name is refused: `Use snake_case: lowercase letters, digits and _, starting with a letter`.
- Script error for a bad name: `Variable name "<name>" is not snake_case`.
- Showing or using the popup never writes a file and never changes a current value.
- A secret's value never appears: not in the popup, tooltips or accessibility text. Masked fields show `••••••` for every value.
- The popup opens only on user typing in that field (`{{`, or Ctrl+Space inside an unclosed `{{`), never on open, paste or programmatic text changes.
- Qt only in `mr_ui`; `mr_core` uses std only. `///` on every public symbol. Tests use `waitFor` / `FIND`, never `QTRY_*`; no network outside 127.0.0.1.
- The app never deletes or overwrites a file it did not write; a refused collection is not written to.
- Commit with `git commit -s`.

## Review Focus

1. A popup open when its field goes away (tab closed, collection closed, environment switched) closes without a crash or a stale list — test in Task 6 (`PopupClosesWhenItsTabCloses`).
2. Typing `{{` at the end of a body above the highlight limit (3 MB) opens the popup promptly — test in Task 6 (`PopupOpensQuicklyInHugeBody`).
3. Pasting text that contains `{{` does not open the popup — test in Task 6 (`PasteDoesNotOpenPopup`).
4. Accepting a completion is one undo step — test in Task 6 (`AcceptIsOneUndoStep`).
5. A bad name only in a local file (a current value set by an older build) also refuses the load, naming that file — test in Task 2 (`LocalOnlyBadNameRefusesLoad`).

---

### Task 1: Name rule and variable list in core

**Files:**
- Modify: `src/core/include/mr/core/variables.h`, `src/core/src/variables.cpp`, `src/core/include/mr/core/environment.h`, `src/core/src/environment.cpp`
- Modify: `AGENTS.md` (one rule line under "Rules that bite")
- Test: `tests/core/variables_test.cpp`, `tests/core/environment_test.cpp`

**Interfaces:**
- Produces (`variables.h`): `bool isValidVariableName(std::string_view name);` and `inline constexpr std::string_view kVariableNameRule = "Use snake_case: lowercase letters, digits and _, starting with a letter";`
- Produces (`environment.h`): `struct NamedVariable { std::string name; VariableSource source; bool operator==(const NamedVariable&) const = default; };` and `std::vector<NamedVariable> listVariables(const Collection& c, const std::string* activeEnvSlug, const LocalState& local, const Globals& globals);` — every name in scope once, with the scope that wins (same precedence and wording as `describeVariable`), plus declared secrets without a value as `{.value = "", .scope = "", .secret = true}` (the `isMissingSecret` convention), sorted by name.

- [ ] **Step 1: Write the failing tests**
  - `Variables.NameRule`: valid `a`, `base_url`, `api_key_2`, `x9`; invalid `""`, `Base`, `baseUrl`, `_x`, `9a`, `a-b`, `a.b`, `a b`, `é`.
  - `Environment.ListVariablesPrecedenceAndOnce`: a name in globals, collection and the active environment appears once with `scope == "Environment: <name>"`; a current value beats the stored one; a local-only current value appears with ` (local only)`; a declared secret without a value appears with empty scope and `secret`; no environment active → environment names absent; result sorted by name.
- [ ] **Step 2: Run and see them fail** — `cmake --build --preset dev && ctest --preset dev -R "NameRule|ListVariables"` → FAIL (undefined).
- [ ] **Step 3: Implement** `isValidVariableName`, `kVariableNameRule`, `NamedVariable`, `listVariables` (build on `scopeValues` / `describeVariable` / `missingSecrets`; no new precedence logic).
- [ ] **Step 4: Run** — same command → PASS.
- [ ] **Step 5: AGENTS.md** — add: `Variable names are snake_case (core::isValidVariableName); files with other names are refused on load, editors and scripts refuse them, import creates snake_case names.`
- [ ] **Step 6: Commit** — `core: snake_case variable names and the list of variables in scope`.

### Task 2: Storage refuses bad names

**Files:**
- Modify: `src/storage/src/` (collection load path behind `loadCollection`, and `loadGlobals` in `app_data`), `src/ui/src/main_window.cpp` and the Globals dialog (globals load refusal)
- Modify: `docs/file-format.md`
- Test: `tests/storage/` (existing store and app-data test files), `tests/ui/` (globals dialog test file)

**Interfaces:**
- Consumes: `core::isValidVariableName`.
- Produces: `loadCollection` returns no collection and `error` = `Variable names must be snake_case (lowercase letters, digits and _, starting with a letter): baseUrl (collection.yaml), apiKey (environments/dev.yaml)` — each bad name once per file, files as paths relative to the collection directory with `/`, in file order (collection.yaml, collection.local.yaml, then environments in slug order, each stored file before its local file). `loadGlobals` sets `error` with the same prefix and the file name, and returns empty globals.

- [ ] **Step 1: Failing tests**
  - `Store.BadVariableNameRefusesLoad`: `collection.yaml` declares `baseUrl` → no collection, error equals the exact text for that file; no file in the directory changed (bytes compared).
  - `Store.BadEnvironmentVariableNameRefusesLoad`: `environments/dev.yaml` declares `apiKey` → error names `environments/dev.yaml`.
  - `Store.LocalOnlyBadNameRefusesLoad`: only `collection.local.yaml` holds a current value for `myVar` → refused, names `collection.local.yaml`.
  - `AppData.BadGlobalNameRefusesGlobals`: globals file with `baseUrl` → empty globals, error names the file; the file is unchanged.
  - `GlobalsDialog.RefusedGlobalsAreNotOverwritten`: with refused globals, the dialog shows the error and its Save/OK cannot write (file bytes unchanged after OK).
- [ ] **Step 2: Run and see them fail** — `ctest --preset dev -R "BadVariableName|BadEnvironmentVariableName|LocalOnlyBadName|BadGlobalName|RefusedGlobals"`.
- [ ] **Step 3: Implement** the checks after parsing (one helper collecting `(name, file)` pairs); reuse the existing load-error paths so an open collection whose file is edited to a bad name behaves like an unparseable reload.
- [ ] **Step 4: Run** → PASS; run the whole suite and update existing tests and fixtures that use non-snake names (`baseUrl` → `base_url`, etc.), changing only names.
- [ ] **Step 5: Docs** — `docs/file-format.md` states the rule and the refusal.
- [ ] **Step 6: Commit** — `storage: refuse variable names that are not snake_case`.

### Task 3: Editors refuse bad names

**Files:**
- Modify: `src/ui/src/variable_table.cpp` (+ `.h` doc), the Environment editor and Globals dialog only if they don't already block saving on `problem()`
- Test: `tests/ui/` (variable table / environment editor tests)

**Interfaces:**
- Consumes: `core::isValidVariableName`, `core::kVariableNameRule`.
- Produces: `VariableTable::problem()` returns `Variable "<name>": Use snake_case: lowercase letters, digits and _, starting with a letter` for the first bad name (after the existing duplicate and nameless checks); the bad name cell is red with the rule as its tooltip.

- [ ] **Step 1: Failing tests**
  - `VariableTable.BadNameIsAProblem`: typing `baseUrl` in a name cell → `problem()` equals the exact text; the cell has the rule tooltip; fixing it to `base_url` → `problem()` empty.
  - `EnvironmentEditor.BadNameIsNotSaved`: OK with a bad name keeps the dialog open, shows the problem, and writes nothing (environment file bytes unchanged).
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `ui: variable editors refuse names that are not snake_case`.

### Task 4: Scripts refuse bad names

**Files:**
- Modify: `src/scripting/src/api_vars.cpp`
- Modify: `docs/scripting-api.md`
- Test: `tests/scripting/api_test.cpp`

**Interfaces:**
- Produces: `env.set`, `env.unset`, `collection.set`, `collection.unset`, `globals.set`, `globals.unset`, `vars.set`, `vars.unset` throw `Error('Variable name "<name>" is not snake_case')` for a bad name (checked on the host side, before any change); `get` of a bad name returns `undefined`.

- [ ] **Step 1: Failing tests** — `Api.SetRejectsBadName` (each of the 8 functions with `baseUrl`: the script fails with exactly that message, and the recorded variable edits are empty); `Api.GetOfBadNameIsUndefined`.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement** in the host functions (`varSet`, `varUnset`), throwing through the existing guarded host-error path.
- [ ] **Step 4: Run** → PASS; update existing scripting tests that use non-snake names.
- [ ] **Step 5: Docs** — `docs/scripting-api.md` states the rule and the error.
- [ ] **Step 6: Commit** — `scripting: refuse variable names that are not snake_case`.

### Task 5: OpenAPI import creates snake_case names

**Files:**
- Modify: `src/openapi/src/import.cpp`, `import_auth.cpp`, `import_params.cpp` (and their internal header)
- Modify: `docs/openapi.md`
- Test: `tests/openapi/import_test.cpp`, `tests/openapi/export_test.cpp`

**Interfaces:**
- Produces (internal to `mr_openapi`): `std::string toSnakeCase(std::string_view name);` — camelCase splits into words (`petId` → `pet_id`, `HTTPCode` → `http_code`), every character outside `[a-z0-9]` after lowercasing becomes `_`, repeated `_` collapse, leading/trailing `_` dropped, a leading digit gets `v_`, empty result becomes `v`. A clash with a name already declared gets `_2`, `_3`, … .
- Import declares `base_url`, `bearer_token`, `api_key` (`api_key_2`, … for further schemes), `username`, `password`; path parameters `{petId}` become `{{pet_id}}`; server variables are converted the same way. Warnings say `set base_url`.

- [ ] **Step 1: Failing tests**
  - `Import.SnakeCaseNames`: petstore fixture → collection variables and URLs use `base_url`, `pet_id`; bearer scheme → `bearer_token`; two API key schemes → `api_key`, `api_key_2`; every declared name passes `core::isValidVariableName`.
  - `Import.ToSnakeCase`: `petId`→`pet_id`, `HTTPCode`→`http_code`, `x-trace-id`→`x_trace_id`, `2fa`→`v_2fa`, `__a__b`→`a_b`, `""`→`v`.
  - `Import.SnakeCaseClash`: path params `petId` and `pet_id` in one operation → `pet_id`, `pet_id_2`.
  - `Export.SnakeCaseRoundTrip`: exporting an imported collection writes path templates `{pet_id}` and no credential values (existing redaction still applies to `bearer_token`, `api_key`).
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement**; update the credential-name list in `import.cpp` (`base_url`, `bearer_token`, `username`, `password`, `api_key*`).
- [ ] **Step 4: Run** → PASS; update other OpenAPI tests that assert the old names.
- [ ] **Step 5: Docs** — `docs/openapi.md`: the names import creates and the conversion rule.
- [ ] **Step 6: Commit** — `openapi: import creates snake_case variable names`.

### Task 6: Completion popup in the URL field and the body editor

**Files:**
- Create: `src/ui/src/variable_completer.h`, `src/ui/src/variable_completer.cpp`
- Modify: `src/ui/src/variable_highlight.h` (lister type), `src/ui/src/request_editor.cpp`, `src/ui/include/mr/ui/request_tabs.h` + `.cpp`, `src/ui/src/collection_wiring.cpp` + `.h`, `src/ui/src/body_tab.*`, `src/ui/CMakeLists.txt`
- Test: `tests/ui/variable_completer_test.cpp` (new), add to the UI test target

**Interfaces:**
- Consumes: `core::NamedVariable`, `core::listVariables`.
- Produces (`variable_highlight.h`): `using VariableLister = std::function<std::vector<core::NamedVariable>()>;`
- Produces (`variable_completer.h`), pure helpers:
  - `std::optional<int> completionStart(const QString& textBeforeCursor);` — the index right after the last `{{` when the text after it is `[a-z0-9_]*` (an unclosed placeholder being typed), else nullopt.
  - `std::vector<core::NamedVariable> filterCompletions(const std::vector<core::NamedVariable>& all, const QString& typed);` — names starting with `typed`, then names containing it, each group alphabetical.
  - `QString completionInsertion(const QString& name, const QString& textAfterCursor);` — `name + "}}"`, or `name` when `textAfterCursor` starts with `}}`.
  - `QString completionPreview(const core::VariableSource& source, bool masked);` — `••••••` for a secret with a value or when `masked`; `no value on this machine` for a missing secret; else the first line, at most 60 characters, `…` when cut.
- Produces: `class VariableCompleter : public QObject` with `VariableCompleter(QLineEdit* edit, VariableLister lister, std::function<bool()> masked = {});` and `VariableCompleter(QPlainTextEdit* edit, VariableLister lister);` (child of the edit). The popup is a `QTreeWidget` named `variableCompletions`, columns `Name`, `Scope`, `Value`; with no variables it shows one disabled row `No variables defined — add some in Environments`; missing secrets are disabled (greyed) rows. Enter/Tab accept, Esc closes, Up/Down move, click accepts; a character outside `[a-z0-9_]` closes it; focus loss closes it. Ctrl+Space opens it when `completionStart` holds.
- Produces: `RequestTabs::setVariableLister(std::function<std::vector<core::NamedVariable>(RequestEditor*)>)` (mirrors `setVariableDescriber`); `CollectionWiring` supplies it from `core::listVariables` with the same session and globals as its describer. `CollectionWiring` also gains `VariableLookup lookupFor(const CollectionSession*) const;` and `VariableLister listerFor(const CollectionSession*) const;` (the describer moves onto `lookupFor`), used by Task 7.

- [ ] **Step 1: Failing tests** (pure helpers): `Completer.Start` (`"x {{ba"` → 4; `"{{a}} {{"` → 8; `"{{a}}"` → nullopt; `"{{Ba"` → nullopt; `"{{a b"` → nullopt), `Completer.Filter` (`["api_key","base_url","url_base"]`, typed `"ba"` → `base_url`, `url_base`), `Completer.Insertion`, `Completer.Preview` (secret, masked, missing secret, 100-char value, two-line value).
- [ ] **Step 2: Failing tests** (UI, real `MainWindow` with a collection and an environment holding `base_url`, `base_path`, secret `bearer`):
  - `UrlTypingBracesOpensPopup`: `QTest::keyClicks(urlEdit, "{{")` → `variableCompletions` visible with 3 rows; the `bearer` row's Value is `••••••`.
  - `TypingNarrowsAndEnterInserts`: then `"ba"` → 2 rows; Enter → URL text `{{base_url}}`, popup hidden, no file in the collection changed.
  - `NoDuplicateClosingBraces`: URL `{{}}` with the cursor after `{{`, Ctrl+Space, Enter → `{{base_url}}`.
  - `EscClosesAndOtherCharacterCloses`: Esc hides it; reopening and typing `-` hides it.
  - `ProgrammaticTextDoesNotOpenPopup`: `urlEdit->setText("{{")` → not visible.
  - `PasteDoesNotOpenPopup`: clipboard `"{{"`, paste → not visible.
  - `AcceptIsOneUndoStep`: accept, Ctrl+Z → text back to the typed `{{ba`.
  - `BodyEditorCompletes`: same flow in the raw body editor.
  - `PopupOpensQuicklyInHugeBody`: 3 MB body, cursor at the end, type `{{` → visible within 200 ms.
  - `PopupClosesWhenItsTabCloses`: popup open, close the tab → no crash, no visible `variableCompletions`.
  - `NoVariablesRow`: a collection with no variables → one disabled row with the exact text.
- [ ] **Step 3: Run and see them fail** — `ctest --preset dev -R "Completer|Popup|NoVariablesRow|BodyEditorCompletes|TypingNarrows|NoDuplicateClosing|EscCloses|ProgrammaticText|PasteDoes|AcceptIsOne"`.
- [ ] **Step 4: Implement** the helpers, `VariableCompleter`, and the wiring; the lister is called when the popup opens. In the body editor look only at the current block's text before the cursor. Insert with one `QTextCursor` edit block / one line-edit `insert` so undo is one step.
- [ ] **Step 5: Run** → PASS.
- [ ] **Step 6: Commit** — `ui: {{ completion popup in the URL field and the body editor`.

### Task 7: Every other field: tables, auth, options, Properties

**Files:**
- Modify: `src/ui/src/field_table.h` + `.cpp` (delegate, tooltips, completer on cell editors), `src/ui/src/variable_highlight.h` + `.cpp` (masking), `src/ui/src/auth_editor.h`, `src/ui/src/auth_tab.cpp`, `src/ui/src/options_editor.h`, `src/ui/src/options_tab.cpp`, `src/ui/src/body_tab.cpp` (file path, form and multipart tables), `src/ui/src/request_editor.cpp`, `src/ui/include/mr/ui/properties_dialog.h` + `src/ui/src/properties_dialog.cpp`, and whoever opens `PropertiesDialog`
- Test: `tests/ui/variable_fields_test.cpp` (new)

**Interfaces:**
- Consumes: `VariableCompleter`, `VariableLister`, `CollectionWiring::lookupFor` / `listerFor`, `UrlVariableHighlighter`, `variableSpans`, `variableTooltip`.
- Produces: `void FieldTable::setVariableSupport(VariableLookup lookup, VariableLister lister);` — placeholders in text cells are coloured (`kResolvedColour` / `kUnresolvedColour`, underline when unresolved) while displayed and while edited; hovering a placeholder shows `variableTooltip`; cell editors get a `VariableCompleter`. The checkbox, file and content-type columns are left alone.
- Produces: `void AuthEditor::setVariableSupport(VariableLookup, VariableLister);` and `void OptionsEditor::setVariableSupport(VariableLookup, VariableLister);` — username, password, token, API key name and value; proxy URL, client certificate, client key, key passphrase. `void PropertiesDialog::setVariableSupport(VariableLookup, VariableLister);` forwards to its editors; its opener passes `lookupFor(session)` / `listerFor(session)`.
- Produces: `QString variableTooltip(const QString& text, int index, const VariableLookup& lookup, bool maskValues);` (the existing overload calls it with `false`); `void UrlVariableHighlighter::setMaskValues(std::function<bool()> masked);`. A field is masked while its `echoMode() != QLineEdit::Normal`.

- [ ] **Step 1: Failing tests**
  - `HeadersCellsColourAndComplete`: header value `{{base_url}}` and `{{nope}}` → the delegate reports the two spans resolved / unresolved (test through a `FieldTable` accessor `cellSpans(row, column)` returning `std::vector<VariableSpan>`); editing a cell and typing `{{` opens `variableCompletions`; accepting inserts.
  - `ParamsFormMultipartGetSupport`: the same popup in a Params value cell, a form value cell and a multipart name cell; not in the content-type cell.
  - `AuthAndOptionsFieldsComplete`: each of the 9 line edits opens the popup on `{{`.
  - `MaskedFieldMasksEveryValue`: in the hidden Auth password field, a non-secret `base_url` row shows `••••••`, and its tooltip shows `••••••`; after ticking Show the row shows the value; the Options key passphrase always masks.
  - `PropertiesDialogComplete`: collection Properties → Auth token field opens the popup with the collection's variables.
  - `CompletionWritesNothing`: after all of the above, no file in the collection or the config directory changed (bytes compared).
- [ ] **Step 2: Run and see them fail** — `ctest --preset dev -R "CellsColour|ParamsFormMultipart|AuthAndOptionsFields|MaskedField|PropertiesDialogComplete|CompletionWritesNothing"`.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS, then the full `dev` and `ci` suites, clang-tidy, clang-format.
- [ ] **Step 5: Commit** — `ui: variable colouring, tooltips and completion in every field`.

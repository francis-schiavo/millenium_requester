# Collection Zip Export Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Export a collection or folder as a `.zip` of a collection folder with every credential left out.

**Architecture:** `mr_storage` gains a credential redactor (factored out of the history redactor), a zip writer on miniz, and `exportCollectionZip`, which copies the model, redacts it, writes it with `writeNewCollection` into a temporary folder, zips that and removes it. The Export dialog gets a third format that runs it on a worker thread.

**Tech Stack:** C++20, miniz 3.0.2 (FetchContent), yaml-cpp, Qt 6 Widgets, GoogleTest.

**Spec:** `docs/superpowers/specs/2026-12-28-collection-zip-export-design.md`

## Global Constraints

- No Qt in `mr_storage`; miniz is linked PRIVATE to `mr_storage` (tests may link it to read zips).
- Typed credentials are emptied by the history rule: auth password, bearer token, API key value, OAuth 2.0 client secret, client key passphrase, and `Authorization` / `Proxy-Authorization` / `Cookie` header values; a value made only of `{{placeholders}}` (`Bearer {{token}}`) is kept.
- No `*.local.yaml` in the zip; secret variables have no stored value.
- Entries use `/` and sit under one top folder `<slug>/`; names are UTF-8.
- The zip file is written atomically (`storage::writeFileAtomically`).
- The open collection and its folder on disk are never changed.
- Every public function has a `///` doc comment; every limit or message in docs matches the code.
- `git commit -s`, ending with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

- Non-ASCII collection, folder and request names: zip entry names are valid UTF-8 and unzip to the same names (Task 3 test `ExportZipKeepsUnicodeNames`).
- The zip unzipped and opened with `loadCollection` gives back the redacted model, scripts included (Task 3 test `ExportZipRoundTrips`).
- Saving over an existing zip replaces it; a failed write leaves the old file intact and names the reason (Task 2 test `WriteZipFailureKeepsOldFile`).
- The temporary folder is gone after success and after failure (Task 3 test `ExportZipLeavesNoTempFolder`).
- A folder removed while the dialog is open gives an error, not a crash or empty zip (Task 3 test `ExportZipMissingFolderFails`).

---

### Task 1: Credential redactor

**Files:**
- Create: `src/storage/include/mr/storage/redact.h`, `src/storage/src/redact.cpp`
- Modify: `src/storage/src/history.cpp` (move the helpers `maskPlaceholders`, `blank`, `lowered`, `cookieOfPlaceholders`, `Shape`, `onlyPlaceholders`, `namedLike`, `redact` to `redact.cpp`; `redactHistoryEntry` calls `redactRequestCredentials` then drops `Set-Cookie` headers as now), `src/storage/CMakeLists.txt`, `tests/CMakeLists.txt`
- Test: `tests/storage/redact_test.cpp`

**Interfaces:**
- Produces (namespace `mr::storage`):
  - `void redactRequestCredentials(core::Request& r);` — auth fields, `options.clientKeyPassphrase`, headers, by the rule above.
  - `void redactCollectionCredentials(core::Collection& c);` — `c.auth`, `c.defaults.clientKeyPassphrase`, and recursively every folder's `auth` and `defaults.clientKeyPassphrase` and every request via `redactRequestCredentials`. Nothing else changes (usernames, client IDs, variables, scripts stay).

- [ ] **Step 1: Write the failing tests** in `tests/storage/redact_test.cpp`:
  - `Redact.RequestTypedValuesEmptied`: password `"hunter2"`, token `"abc"`, keyValue `"k1"`, oauth2.clientSecret `"s"`, passphrase `"p"`, header `authorization: Bearer abc`, `Proxy-Authorization: Basic x`, `Cookie: sid=1` → all `""`; username `"bob"` and oauth2.clientId `"cid"` unchanged; header `X-Other: abc` unchanged.
  - `Redact.PlaceholdersKept`: token `"{{api_token}}"`, header `Authorization: Bearer {{t}}`, `Cookie: sid={{sid}}` unchanged.
  - `Redact.CollectionWalksEveryLevel`: collection auth basic password `"a"`, collection defaults passphrase `"b"`, sub-sub-folder auth token `"c"`, request two levels down token `"d"` → all `""`; `c.variables` and a request's `preRequestScript` unchanged.
- [ ] **Step 2: Run** `cmake --build --preset dev --target mr_storage_tests && build/dev/tests/mr_storage_tests --gtest_filter='Redact.*'` — Expected: build fails (`redact.h` missing).
- [ ] **Step 3: Implement** both functions in `redact.cpp`; move the helpers out of `history.cpp`.
- [ ] **Step 4: Run** `build/dev/tests/mr_storage_tests --gtest_filter='Redact.*:History*'` — Expected: all pass (history tests unchanged).
- [ ] **Step 5: Commit** `storage: credential redactor shared by history and export`.

### Task 2: miniz and the zip writer

**Files:**
- Modify: `cmake/Dependencies.cmake` (FetchContent `miniz`, `https://github.com/richgel999/miniz.git`, tag `3.0.2`, `GIT_SHALLOW ON`, `SYSTEM`; its examples, tests, fuzzers and install off; static), `src/storage/CMakeLists.txt` (`PRIVATE miniz`), `tests/CMakeLists.txt` (`mr_storage_tests` links `miniz`), `THIRD_PARTY_NOTICES.txt` (a `miniz (all packages; compiled in)` section with its copyright lines and the MIT text reference, and miniz added to the MIT heading list)
- Create: `src/storage/include/mr/storage/archive.h`, `src/storage/src/archive.cpp`
- Test: `tests/storage/archive_test.cpp`

**Interfaces:**
- Produces: `bool writeZip(const std::filesystem::path& sourceDir, const std::filesystem::path& zipFile, const std::string& topFolder, std::string& error);` — every directory and regular file under `sourceDir` (symlinks and other kinds skipped) as `topFolder + "/" + relative path` with `/` (directories end in `/`), deflate, built in memory with `mz_zip_writer_init_heap` and written with `writeFileAtomically`. False with `error` = `"Could not add <relative path> to the zip"` or the write error.

- [ ] **Step 1: Write the failing tests** (a small helper in the test reads a zip with `mz_zip_reader_*` into `std::map<std::string, std::string>` name → bytes):
  - `Archive.WriteZipHoldsTreeUnderTopFolder`: dir with `a.yaml` = `"x: 1\n"`, `sub/b.js` = `"//b"`, empty `env/` → entries `top/a.yaml`, `top/sub/`, `top/sub/b.js`, `top/env/`, bytes equal.
  - `Archive.WriteZipReplacesExistingFile`: zip written twice to the same path, second from a different tree → only the second tree's entries.
  - `Archive.WriteZipFailureKeepsOldFile` (non-Windows; skip when `geteuid() == 0`): existing `out.zip` = `"old"` in a dir made read-only → returns false, `error` not empty, `out.zip` still `"old"`.
- [ ] **Step 2: Run** `cmake --preset dev && cmake --build --preset dev --target mr_storage_tests && build/dev/tests/mr_storage_tests --gtest_filter='Archive.*'` — Expected: build fails (`archive.h` missing).
- [ ] **Step 3: Implement** `writeZip`.
- [ ] **Step 4: Run** the same filter — Expected: 3 pass.
- [ ] **Step 5: Commit** `storage: zip writer on miniz`.

### Task 3: exportCollectionZip

**Files:**
- Modify: `src/storage/include/mr/storage/archive.h`, `src/storage/src/archive.cpp`
- Test: `tests/storage/archive_test.cpp`

**Interfaces:**
- Consumes: `redactCollectionCredentials` (Task 1), `writeZip` (Task 2), `writeNewCollection` (`store.h`).
- Produces:
  - `std::string zipSlug(const core::Collection& c, const core::ItemPath& folder);` — `folder.back()` when not empty, else `core::slugify(c.name)`, else `"collection"`.
  - `bool exportCollectionZip(const core::Collection& c, const core::ItemPath& folder, const std::filesystem::path& zipFile, std::string& error);` — copy of `c`; when `folder` is not empty the copy is named after the folder and its root holds only that folder (`root.folders = {it}`, `root.requests` empty, `root.order = {slug}`), keeping collection auth, defaults, variables, environments and root scripts; then `redactCollectionCredentials`, `writeNewCollection` into `<temp_directory_path>/mr-zip-<random>/<slug>`, `writeZip(..., zipFile, zipSlug(...))`, and the `mr-zip-<random>` folder removed in every case. A missing folder: false, `error` = `"The folder no longer exists"`.

- [ ] **Step 1: Write the failing tests** (a fixture collection: name `"Pets API"`, collection auth bearer `"top"`, secret variable `api_token` with value `"v"`, plain variable `base_url` = `"https://x"`, environment `dev`, folder `pets` with auth basic `bob`/`pw`, request `list` with token `"{{api_token}}"`, header `Authorization: abc`, a test script `"test('ok')"`):
  - `Archive.ExportZipLeavesCredentialsOut`: entry names start with `pets-api/`; include `pets-api/collection.yaml`, `pets-api/.gitignore`, `pets-api/pets/folder.yaml`, `pets-api/pets/list.request.yaml`, `pets-api/pets/list.test.js`; none ends with `.local.yaml`; no entry's bytes contain `top`, `pw` or `abc` as a value, nor `"v"` for `api_token`; `list.request.yaml` contains `{{api_token}}`; `folder.yaml` contains `bob`.
  - `Archive.ExportZipRoundTrips`: extract to a dir, `loadCollection(dir/"pets-api")` equals the fixture after `redactCollectionCredentials` (secret variable value empty).
  - `Archive.ExportZipOfFolder`: `folder = {"pets"}` → entries start with `pets/`; loaded back: name `"pets"`, one top-level folder `pets` holding `list`, variables and `dev` environment present, collection auth token empty.
  - `Archive.ExportZipMissingFolderFails`: `folder = {"gone"}` → false, `error == "The folder no longer exists"`, no zip file.
  - `Archive.ExportZipKeepsUnicodeNames`: collection `"Café ☕"` with request `"Tést"` → round trip loads the request named `"Tést"`; every entry name is valid UTF-8.
  - `Archive.ExportZipLeavesNoTempFolder`: count `mr-zip-*` entries in `temp_directory_path()` before; export once to a good path and once to a path in a missing directory (fails) → count unchanged.
- [ ] **Step 2: Run** `cmake --build --preset dev --target mr_storage_tests && build/dev/tests/mr_storage_tests --gtest_filter='Archive.ExportZip*'` — Expected: build fails (`exportCollectionZip` undeclared).
- [ ] **Step 3: Implement** `zipSlug` and `exportCollectionZip`.
- [ ] **Step 4: Run** the same filter — Expected: 6 pass.
- [ ] **Step 5: Commit** `storage: export a collection or folder as a zip`.

### Task 4: Export dialog, docs

**Files:**
- Modify: `src/ui/include/mr/ui/export_dialog.h`, `src/ui/src/export_dialog.cpp`, `tests/ui/openapi_ui_test.cpp`, `docs/manual/03-collections-and-files.md`, `docs/manual/08-openapi.md`, `src/storage/README.md`, `AGENTS.md` (module map: `mr_storage` owns "credential redaction, zip export", depends on miniz too), `src/ui/src/main_window.cpp` (toolbar tooltip `"Export the selected collection or folder to OpenAPI or a zip"`)

**Interfaces:**
- Consumes: `storage::exportCollectionZip`, `storage::zipSlug` (Task 3).

- [ ] **Step 1: Write the failing tests** in `tests/ui/openapi_ui_test.cpp`:
  - `ExportDialog.ZipFormatIsOffered`: `exportFormat` items are `YAML`, `JSON`, `Collection (zip)`; window title `"Export"` (update the existing `"Export OpenAPI"` check).
  - `ExportDialog.ZipDefaultFileName`: with `Collection (zip)` chosen, `defaultFileName()` is `pets-api.zip` for the collection and `pets.zip` for folder `pets`.
  - `ExportDialog.ZipExportWritesArchive`: choose zip, `exportTo(file)`, `waitFor` the `exported` signal → the file exists and starts with `PK`; the collection's folder on disk is byte-identical before and after.
  - `ExportDialog.ZipExportErrorKeepsDialogOpen`: `exportTo` a path in a missing directory → `exportErrorBox` shows `Could not export: ` + reason; dialog still visible.
- [ ] **Step 2: Run** `cmake --build --preset dev --target mr_ui_tests && build/dev/tests/mr_ui_tests --gtest_filter='ExportDialog.Zip*'` — Expected: FAIL (no `Collection (zip)` item).
- [ ] **Step 3: Implement**: format item `Collection (zip)`; title `Export`, and all its message boxes titled `Export`; `defaultFileName` gives `zipSlug(...) + ".zip"`; the save dialog uses filter `Zip archive (*.zip)` and default suffix `zip`; `exportTo` runs `exportCollectionZip` on the worker (no warnings) and otherwise behaves as for OpenAPI.
- [ ] **Step 4: Run** `build/dev/tests/mr_ui_tests --gtest_filter='ExportDialog.*:*Export*'` — Expected: all pass.
- [ ] **Step 5: Docs**: in `03-collections-and-files.md` add `## Share it as a zip` after "Share it with git": how to export (Format `Collection (zip)`, file `<slug>.zip`), that unzipping gives one folder to open with Open Collection, that unsaved edits are included, what is left out (the Global Constraints list in plain words, `{{placeholders}}` kept), that files the app did not write are not included, and that a folder export makes a collection named after the folder. In `08-openapi.md` step 2 mention the third format with a link to that section.
- [ ] **Step 6: Commit** `ui: export a collection as a zip`.

## Final checks

- Run: `cmake --build --preset dev && ctest --preset dev > .superpowers/sdd/2026-12-28-collection-zip-export/ctest.log 2>&1; tail -3 .superpowers/sdd/2026-12-28-collection-zip-export/ctest.log` — Expected: `100% tests passed`.
- Run: `clang-format --dry-run --Werror $(git diff --name-only main -- '*.cpp' '*.h')` — Expected: no output.
- Run: `build/dev/src/app/millenium_requester --smoke-test` — Expected: exit 0.

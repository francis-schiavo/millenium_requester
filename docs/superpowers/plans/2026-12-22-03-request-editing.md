# Request Editing Implementation Plan (Plan 3 of 7)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Every part of a request and response the spec lists in §7 and §8.1 can be edited, sent and inspected: params synced with the URL, all body kinds (JSON, form, multipart with files, raw with content type, binary file), auth with inheritance, per-request options with collection/folder defaults, HTTP/2, a complete response view (coloured status, timings, pretty/raw/hex, image preview, forced highlighting) and "Copy as curl".

**Architecture:** The model, URL/query helpers, auth/option inheritance and curl export are Qt-free in `mr_core`; `mr_storage` persists the new fields (format stays `version: 1`, new keys are additive); `mr_http` sends form, multipart, file and binary bodies, client certificates, proxies and HTTP/2; `mr_ui` grows the request editor's Params/Body/Auth/Options tabs, a folder/collection Properties dialog and a richer response pane.

**Tech Stack:** C++20, Qt 6 Widgets, libcurl (`curl_mime`, `CURLOPT_READFUNCTION`, `CURLOPT_HTTP_VERSION`), yaml-cpp, GoogleTest, cpp-httplib test server.

**Spec:** `docs/superpowers/specs/2026-12-22-millenium-requester-design.md` (§7 request/response tabs, §8.1 requests, §9 performance). Previous plans: `2026-12-22-01-walking-skeleton.md`, `2026-12-22-02-collections-storage.md` (merged; PR #1 and PR #2 descriptions list deferred items — the "Plan 3" ones are Tasks 1–2 here).

**Plan series change (controller's call):** the original "Plan 3 complete request editing" covered request editing *and* variables/environments/cookies/history — too much for one branch. It is split: this Plan 3 = request and response editing; **Plan 4 = environments, variables UI, cookies, history**; Plan 5 scripting (+ Run folder), Plan 6 OpenAPI, Plan 7 skins/performance/packaging. `{{var}}` keeps resolving exactly as today (globals/env scopes arrive in Plan 4).

## Global Constraints

- Everything in Plans 1–2's Global Constraints still holds (C++20, Qt 6 ≥ 6.5, Linux + Windows + macOS CI, no Qt in `mr_core`/`mr_http`/`mr_storage`, `mr::<module>` namespaces, headers in `src/<module>/include/mr/<module>/`, `///` on every public symbol, clang-format, tests only touch 127.0.0.1 and temp dirs, UI tests use `tests/support/qt_wait.h` and never `QTRY_*`, `git commit -s`).
- The app never deletes or overwrites a file it did not write; files are rewritten only when their meaning changes; format stays `version: 1` and every new key is optional with a default that reproduces today's behaviour.
- Network I/O off the UI thread; the UI never blocks on a request or on reading a body file.
- Body kinds (spec §8.1): None, JSON, URL-encoded form, multipart (text and file parts), raw text with chosen content type, binary file.
- Auth kinds: none, Basic, Bearer token, API key (header or query), plus **Inherit** (the default for requests and folders): use the nearest folder's, else the collection's; Inherit with nothing above = none.
- Options per request with collection/folder defaults: follow redirects, timeout, verify TLS, client certificate (cert + key file, optional passphrase), proxy (none / system / manual URL). Request option fields are optional: unset = inherit.
- Responses: show HTTP version, coloured status (2xx green `#008000`, 3xx blue `#000080`, 4xx/5xx red `#c00000`), time, size, timing breakdown; pretty-print JSON by default with a Raw toggle; hex for binary; image preview for `image/*`; above 2 MB (`kMaxPrettyPrintBytes`) no highlighting/pretty-printing until the user clicks **Highlight anyway**; responses above 200 MB (`kMaxResponseBytes`) are truncated with a status message.
- File paths stored in YAML are relative to the collection folder when the file is inside it, otherwise absolute; always `/` separators in YAML.

## Review Focus

1. **Params table edits with `&`, `=`, spaces, `#`, `+`, non-ASCII and `{{var}}`** → URL and table stay consistent both ways, no double encoding, `{{var}}` never percent-encoded. Pinned in Task 3 (`QueryRoundTripsSpecialCharacters`, `VariablesAreNeverEncoded`).
2. **A file body or multipart file part that is missing or unreadable at send time** → the request fails with "Cannot read file <path>: <reason>" before anything is sent; no crash, nothing half-sent. Pinned in Task 5 (`MissingBodyFileFailsBeforeSending`).
3. **A large or binary response (50 MB, NULs, a non-image sent as `image/png`)** → the window stays responsive, hex view shows only the first 64 KiB with a note, a broken image shows "Cannot display image" instead of crashing. Pinned in Task 8 (`LargeBinaryResponseStaysResponsive`, `BrokenImageShowsMessage`).
4. **Inherited auth after the request is moved/renamed, or auth fields using `{{var}}`** → the effective auth is computed at send time from the current tree, variables resolved like other fields, Inherit with no parent = no auth. Pinned in Task 4 (`EffectiveAuthFollowsCurrentTree`, `AuthFieldsResolveVariables`).
5. **Copy as curl with single quotes, newlines, `$`, backslashes and non-ASCII in URL/headers/body** → pasting into bash/zsh sends exactly the same bytes. Pinned in Task 3 (`CurlCommandQuotesForPosixShells`).

---

## File Structure

```
src/core/include/mr/core/model.h            (extend: body kinds, auth, options, files)
src/core/include/mr/core/url.h      src/core/src/url.cpp          # split/join query, percent-encoding
src/core/include/mr/core/curl_export.h src/core/src/curl_export.cpp
src/core/include/mr/core/inherit.h  src/core/src/inherit.cpp      # effective auth/options, applyAuth
src/storage/src/format.cpp                  (new keys; split request/folder writers if > ~450 lines)
src/http/src/client.cpp + src/http/src/body.cpp                    # body building split out
src/ui/src/request_editor.cpp → request_editor.cpp + params_tab.cpp + body_tab.cpp + auth_tab.cpp + options_tab.cpp
src/ui/src/response_view.cpp  src/ui/include/mr/ui/response_view.h
src/ui/src/properties_dialog.cpp src/ui/include/mr/ui/properties_dialog.h
src/ui/src/collection_session_watch.cpp     (split from collection_session.cpp, Task 1)
```

---

### Task 1: Plan 2 leftovers (storage, session, tree)

Deferred items from PR #2 marked Plan 3. Behaviour fixes are test-first; each bullet gets the named test.

**Files:** Modify `src/core/src/collection.cpp`, `src/storage/src/format.cpp`, `src/storage/src/store.cpp`, `src/ui/src/collection_session.cpp` (+ new `collection_session_watch.cpp`), `src/ui/src/collection_wiring.cpp`, `src/ui/src/collection_tree*.cpp`, `src/ui/src/main_window.cpp`, `src/ui/src/request_tabs.cpp`, `README.md`, tests in `tests/core`, `tests/storage`, `tests/ui`.

**Interfaces:** Produces no new public API except as listed; message texts below are exact.

- [ ] **Step 1: Tests and fixes**
  - Core test gaps: `SlugCutOnDashIsTrimmed` (`slugify(std::string(59,'a') + " b")` has no trailing `-`), `RenameCollidingWithSiblingGetsCounter`, `DuplicateMissingFromOrderIsAppended`, `DisplayOrderDedupesAndSortsCaseInsensitivelyFoldersFirst`, `RemoveNestedItem`.
  - YAML errors name their parent key and line: `headers[1].name: expected text (line 4)`; test `NestedErrorNamesParentKeyAndLine`.
  - `version` out of range: `version: 0`, negative or not an integer → error `"version: expected a positive whole number"`; > `kFormatVersion` (any size) → the existing "newer version" message. Test `VersionEdgeCases`.
  - A request skipped because its script is unreadable names the script: `"Not saved: pets/x.pre.js could not be read on disk"`. Test updated.
  - Message wording: `"Kept files the app could not read or did not create: <paths>"` (tests updated); a model folder whose directory exists without `folder.yaml` reports once per session (not every autosave): `"<folder> is not a folder of this collection any more; restore its folder.yaml to save its requests"`. Test `MissingFolderYamlReportedOnce`.
  - Recreated folders keep their display name: `restoreRequest` takes names from the last known model. Test `RestoreRequestKeepsFolderNames`.
  - A failing restore is not retried on every keystroke: the orphan is marked failed until the next `structureChanged`. Test `FailingRestoreIsNotRetriedPerKeystroke` (count `problem` emissions over 5 keystrokes == 1).
  - Title refreshes when `collection.yaml`'s name changes on disk. Test `TitleFollowsCollectionRenameOnDisk`.
  - Tests: `TreeShowsOptAbbreviation` (OPTIONS → `OPT`), `CollectionActionOnVanishedTargetSaysNothingSelected`, `DeletingLastEditorDirectlyOpensScratch` (and fix it).
  - "No longer available" is shown once per session, not again on each tab close. Test `GoneMessageShownOnce`.
  - Restore keeps a saved collection whose folder is missing (unmounted drive): skipped this start with the message, but stays in `collections/open` for the next start. Test `MissingCollectionStaysRemembered`.
  - Split `collection_session.cpp` so no file exceeds ~450 lines (merge + watching → `collection_session_watch.cpp`); no behaviour change.
  - README: fix the over-long line.
- [ ] **Step 2: Verify** `ctest --preset dev`, `ctest --preset ci`, clang-format, clang-tidy; push; CI green on all jobs.
- [ ] **Step 3: Commit** `git commit -s -m "fix: plan 2 leftovers (messages, restore, tests, session split)"`

---

### Task 2: HTTP hardening and HTTP/2

PR #1 "Plan 3" items plus HTTP/2.

**Files:** Modify `src/http/include/mr/http/client.h`, `src/http/src/client.cpp`, `src/core/src/variables.cpp`, `tests/http/client_test.cpp`, `tests/core/variables_test.cpp`, `tests/support/test_server.h`.

**Interfaces:**
- Produces in `mr::http::SendOptions`: `int maxRedirects = 10;` (`-1` = unlimited), `std::chrono::milliseconds timeout{30000};` where `0` means no timeout, `HttpVersion httpVersion = HttpVersion::Auto;` with `enum class HttpVersion : std::uint8_t { Auto, Http1_1, Http2 };` (Auto = HTTP/2 over TLS via ALPN, HTTP/1.1 for plain http).
- Produces in `core::Response`: `std::string httpVersion;` (`"HTTP/1.1"`, `"HTTP/2"`).

- [ ] **Step 1: Write the failing tests**
  - Variables: `{{}}` reports unresolved name `""` and is left verbatim; `{{{x}}}` resolves `x` and keeps the outer braces (`{` + value + `}`); `{{ x }}` trims spaces to `x`. Tests `EmptyNameIsUnresolved`, `TripleBracesKeepOuterBraces`, `SpacesInsideBracesAreTrimmed`.
  - HTTP: `TimeoutZeroMeansNoTimeout` (server sleeps 1.5 s, timeout 0 → succeeds); `MaxRedirectsIsEnforced` (chain of 3, maxRedirects 2 → error kind Other, message contains "redirect"); `PostWithNoBodySendsNoContentType` (server sees no `Content-Type` and `Content-Length: 0`); `StandardMethodsAreUpperCased` (`get` → `GET`; custom `purge` stays `purge`; standard set GET HEAD POST PUT PATCH DELETE OPTIONS TRACE CONNECT); `ResolveErrorHasKindResolve` (host `nonexistent.invalid`), `TlsErrorHasKindTls` (https to the plain test server port), `ReasonPhraseIsReported`; `Ipv6HostIsBracketedInMessages` (`http://[::1]:1/` connect error message contains `[::1]:1`); `HttpVersionIsReported` (plain server → `"HTTP/1.1"`).
  - Test hygiene: captured server variables become `std::atomic`/mutex-guarded; `TestServer` asserts its bind.
- [ ] **Step 2: Run** — Expected: new tests fail.
- [ ] **Step 3: Implement.** Every `curl_easy_setopt`/`curl_multi_*` return is checked; a failure returns `ErrorKind::Other` with `"Could not configure request: <curl_easy_strerror>"`. HTTP/2 via `CURLOPT_HTTP_VERSION` (`CURL_HTTP_VERSION_2TLS` for Auto, `_1_1`, `_2_0`); version read with `CURLINFO_HTTP_VERSION`. HTTP/2 against a real TLS server is not unit-tested (no TLS test server); log the negotiated version in the manual check.
- [ ] **Step 4: Run** `ctest --preset dev -R "HttpClient|Variables"` — all pass.
- [ ] **Step 5: Commit** `git commit -s -m "http: options, error handling, HTTP/2 and variable edge cases"`

---

### Task 3: Model, URL query helpers and Copy as curl (core)

**Files:** Modify `src/core/include/mr/core/model.h`; create `src/core/include/mr/core/url.h`, `src/core/src/url.cpp`, `src/core/include/mr/core/curl_export.h`, `src/core/src/curl_export.cpp`; tests `tests/core/url_test.cpp`, `tests/core/curl_export_test.cpp`.

**Interfaces (produces, `mr::core`):**
- `enum class BodyKind : std::uint8_t { None, Json, Raw, Form, Multipart, File };`
- `struct FormField { std::string name; std::string value; bool enabled = true; bool isFile = false; std::string contentType; bool operator==(const FormField&) const = default; };` — `isFile` only meaningful for Multipart; then `value` is a file path.
- `Body` gains `std::vector<FormField> fields;` (Form, Multipart) and `std::string filePath;` (File); `contentType` already exists (Raw, File; Json defaults to `application/json`).
- `enum class AuthKind : std::uint8_t { Inherit, None, Basic, Bearer, ApiKey };` `enum class ApiKeyIn : std::uint8_t { Header, Query };` `struct Auth { AuthKind kind = AuthKind::Inherit; std::string username, password, token, keyName, keyValue; ApiKeyIn in = ApiKeyIn::Header; bool operator==(const Auth&) const = default; };`
- `enum class ProxyMode : std::uint8_t { System, None, Manual };` `struct Options { std::optional<bool> followRedirects; std::optional<int> timeoutMs; std::optional<bool> verifyTls; std::optional<std::string> clientCert, clientKey, clientKeyPassphrase; std::optional<ProxyMode> proxy; std::optional<std::string> proxyUrl; bool operator==(const Options&) const = default; };`
- `Request` gains `Auth auth; Options options;`. `Folder` and `Collection` gain `Auth auth;` (`Collection` default kind `None`, `Folder` default `Inherit`) and `Options defaults;`.
- `url.h`: `struct QueryParam { std::string name; std::string value; bool enabled = true; };` `std::vector<QueryParam> splitQuery(std::string_view url);` (decodes `%XX` and `+` → space in names/values; keeps `{{…}}` verbatim; disabled params are not part of a URL) and `std::string withQuery(std::string_view url, const std::vector<QueryParam>& params);` (replaces the query, keeps fragment `#…`, percent-encodes everything outside `A-Za-z0-9-._~` and outside `{{…}}`; enabled params only). `std::string percentEncode(std::string_view text);` `std::string percentDecode(std::string_view text);`.
- `curl_export.h`: `std::string toCurl(const Request& resolved);` — POSIX shell syntax, every argument single-quoted (`'` → `'\''`), `--request` only when not implied, one `--header` per enabled header, body by kind: `--data-raw` (Json/Raw), `--data-urlencode name=value` per field (Form), `--form name=value` / `--form name=@path;type=…` (Multipart), `--data-binary @path` (File); `--location` when following redirects, `--insecure` when TLS verify is off, `--max-time` seconds when a timeout is set; lines joined with ` \` + newline.

- [ ] **Step 1: Write the failing tests**
  - `SplitQueryDecodes` (`?a=1&b=x%20y&c=+&d` → a/1, b/"x y", c/" ", d/"").
  - `QueryRoundTripsSpecialCharacters`: for values `"a&b"`, `"x=y"`, `"sp ace"`, `"#frag"`, `"1+1"`, `"é✓"`, `withQuery` then `splitQuery` returns the same params; `withQuery("http://h/p#top", {{"q","a b"}})` == `"http://h/p?q=a%20b#top"`.
  - `VariablesAreNeverEncoded`: `withQuery("http://h", {{"t","{{token}}"}})` == `"http://h?t={{token}}"`.
  - `DisabledParamsAreLeftOut`.
  - `CurlCommandQuotesForPosixShells`: a request with URL `http://h/a'b?x=$HOME`, header `X: it's "q"\nnext`, Raw body `line1\nline2 \\ é` → each argument appears single-quoted with `'\''` for quotes; then (Linux only, `GTEST_SKIP` elsewhere) run the command through `/bin/sh -c` with `curl` replaced by `printf '%s\0'` and compare the NUL-separated arguments with the expected byte strings.
  - `CurlCommandPerBodyKind` (Form, Multipart with a file part, File, Json) — exact expected strings.
- [ ] **Step 2: Run** `ctest --preset dev -R "Url|CurlExport"` — Expected: build fails.
- [ ] **Step 3: Implement** per Interfaces; existing code compiles unchanged because new fields have defaults (update `resolveRequest` to also resolve form fields, file paths, auth fields and proxy URL).
- [ ] **Step 4: Run** — all pass.
- [ ] **Step 5: Commit** `git commit -s -m "core: body kinds, auth and options model, query helpers, copy as curl"`

---

### Task 4: Inheritance and auth application (core) + storage of the new fields

**Files:** Create `src/core/include/mr/core/inherit.h`, `src/core/src/inherit.cpp`; modify `src/storage/src/format.cpp` (split into `format_request.cpp`/`format_common.cpp` if it passes ~450 lines), `docs/file-format.md`; tests `tests/core/inherit_test.cpp`, `tests/storage/format_test.cpp`.

**Interfaces (produces):**
- `Auth effectiveAuth(const Collection& c, const ItemPath& requestPath);` — request's own auth unless Inherit, then nearest folder up the path whose auth is not Inherit, then the collection's; result kind is never Inherit (None if nothing set).
- `http`-free option merge: `Options effectiveOptions(const Collection& c, const ItemPath& requestPath);` — field by field: request, then folders from nearest up, then collection defaults; unset stays unset (http uses its defaults).
- `void applyAuth(Request& resolved, const Auth& auth);` — Basic → `Authorization: Basic base64(user:pass)`; Bearer → `Authorization: Bearer <token>`; ApiKey Header → header `<keyName>: <keyValue>`; ApiKey Query → appended with `withQuery`. An explicit enabled `Authorization` header in the request wins over Basic/Bearer (auth not applied, no duplicate).
- Storage keys (all optional, omitted when default): request `auth: {kind: inherit|none|basic|bearer|apikey, username, password, token, key, value, in: header|query}`, `options: {followRedirects, timeoutMs, verifyTls, clientCert, clientKey, clientKeyPassphrase, proxy: system|none|manual, proxyUrl}`; body `fields: [{name, value, enabled, file, contentType}]`, `file: <path>`; folder.yaml and collection.yaml gain `auth` and `defaults` (same shape as `options`). Secrets (password, token, key value, passphrase) are stored as typed in this plan (Plan 4 moves them to `*.local.yaml` with `{{secret}}` variables); `docs/file-format.md` says so plainly and recommends variables for secrets.

- [ ] **Step 1: Write the failing tests**
  - `EffectiveAuthUsesNearestFolder`, `EffectiveAuthFallsBackToCollection`, `InheritWithNothingAboveIsNone`.
  - `EffectiveAuthFollowsCurrentTree`: move/rename the request's folder (via `renameItem`) → recomputed result follows the new tree.
  - `AuthFieldsResolveVariables`: bearer token `{{tok}}` with scope tok=abc → header `Bearer abc` after resolve + apply.
  - `ExplicitAuthorizationHeaderWins`, `ApiKeyInQueryIsEncoded` (`key=a b` → `?key=a%20b`), `BasicAuthEncodesUtf8` (`user:pässword` → base64 of the UTF-8 bytes).
  - `EffectiveOptionsMergeFieldByField` (request timeout + folder verifyTls=false + collection followRedirects=false → all three present).
  - Format: `NewFieldsRoundTrip` (every body kind, auth kind, options), `DefaultsAreOmitted` (a plain GET writes no `auth`, `options`), `OldFilesStillLoad` (a Plan 2 file loads with Inherit/unset), `FilePathsUseForwardSlashes`.
- [ ] **Step 2–4:** run (fail) → implement → run (pass, plus all Store tests).
- [ ] **Step 5: Commit** `git commit -s -m "core, storage: auth and option inheritance, persist new request fields"`

---

### Task 5: Sending every body kind, client certificates and proxies (http)

**Files:** Modify `src/http/src/client.cpp`; create `src/http/src/body.cpp` (+ private header); modify `src/ui/src/request_controller.cpp` (compute effective auth/options, resolve, apply auth, map `core::Options` → `SendOptions`); tests `tests/http/body_test.cpp`.

**Interfaces:**
- `SendOptions` gains `std::string clientCert, clientKey, clientKeyPassphrase; enum class Proxy : std::uint8_t { System, None, Manual } proxy = Proxy::System; std::string proxyUrl;`. System = libcurl's environment-variable handling plus, in the UI, `QNetworkProxyFactory::systemProxyForQuery` resolved to a manual URL before sending (no network access: it only reads OS settings).
- `RequestController::send(const core::Request&, const core::VariableScopes&, const core::Auth& effectiveAuth, const core::Options& effectiveOptions)`; the editor gets them from its session (scratch tabs: no inheritance).
- File reads stream through `CURLOPT_READFUNCTION` / `curl_mime_filedata`; files are opened before the transfer starts.

- [ ] **Step 1: Write the failing tests** (TestServer echoes method, headers and body)
  - `FormBodyIsUrlEncoded` (`a=1`, `b=x y&z` → body `a=1&b=x%20y%26z`, content type `application/x-www-form-urlencoded`).
  - `MultipartSendsTextAndFileParts` (server parses parts via httplib: text part value, file part filename and bytes, per-part content type).
  - `FileBodyStreamsBytes` (3 MB temp file with NULs → server receives identical bytes; content type from body or `application/octet-stream`).
  - `MissingBodyFileFailsBeforeSending` and `MissingMultipartFileFailsBeforeSending`: error kind Other, message `"Cannot read file <path>: <reason>"`, server saw no request.
  - `ManualProxyIsUsed` (TestServer acting as proxy records the absolute-form request line `GET http://example.test/x HTTP/1.1`; proxyUrl `http://127.0.0.1:<port>`; the target host is never contacted).
  - `ProxyNoneBypassesEnvironmentProxy` (set `http_proxy` env to a closed port for the test, proxy None → request succeeds directly).
  - `ClientCertMissingFileIsReported` (cert path absent → kind Tls or Other with the path in the message).
  - Controller test `EffectiveAuthAndOptionsAreApplied` (collection bearer auth + folder timeout → server sees `Authorization: Bearer …`).
- [ ] **Step 2–4:** run (fail) → implement → run (pass).
- [ ] **Step 5: Commit** `git commit -s -m "http: form, multipart, file bodies, client certificates and proxies"`

---

### Task 6: Request editor — Params, Headers and Body tabs

**Files:** Split `src/ui/src/request_editor.cpp` into `request_editor.cpp` + `params_tab.cpp` + `body_tab.cpp` (private headers in `src/ui/src/`); modify `request_editor.h`; tests `tests/ui/request_editor_tabs_test.cpp`.

**Interfaces:**
- Tabs in order: `Params`, `Headers (n)`, `Body`, `Auth`, `Options`, then (Plan 5) Pre-request Script, Tests. `n` = number of enabled headers with a name.
- Params tab (`paramsTable`): rows = `splitQuery(url)` plus disabled params kept in the editor's item (`Request::disabledParams` is **not** added; disabled params live only while the tab is open — controller's call, keeps the file format URL-only); editing a cell rewrites the URL with `withQuery`; editing the URL refreshes the table without moving the cursor in the URL field; always one empty trailing row (typing in it adds a param). Same "always one empty trailing row" for headers, form and multipart tables (fixes the 6-row limit).
- Body tab: radio buttons `None`, `JSON`, `Form`, `Multipart`, `Raw`, `File` (`bodyKind*` object names); JSON/Raw → `bodyEditor` (Raw has a content-type combo `rawContentType`, editable, presets `text/plain`, `application/xml`, `text/html`, `application/javascript`, `text/csv`); Form → `formTable` (enabled, name, value); Multipart → `multipartTable` (enabled, name, value-or-file, content type, a "File…" button per row toggling `isFile`); File → path field `bodyFilePath` + "Browse…" + content-type combo. File dialogs return absolute paths; the editor converts to collection-relative when inside the collection (via the session dir it is given).
- `edited` fires on every user change in these tabs and never on `setItem` (existing rule).

- [ ] **Step 1: Write the failing tests**
  - `ParamsTableFollowsUrl`, `EditingParamRewritesUrl`, `TypingInTrailingRowAddsParam`, `UrlCursorStaysPutWhileParamsRefresh`.
  - `HeadersTabShowsEnabledCount` ("Headers (2)"), `HeadersTableGrowsPastSixRows` (add 8 headers → item() has 8).
  - `BodyKindsRoundTripThroughEditor` (each kind: setItem → item() equal).
  - `MultipartRowCanBecomeFile`, `FilePathInsideCollectionIsStoredRelative`.
  - `SetItemWithEveryBodyKindNeverEmitsEdited`.
- [ ] **Step 2–4:** run (fail) → implement → run `--repeat until-fail:3` (pass).
- [ ] **Step 5: Commit** `git commit -s -m "ui: params, headers and body tabs with every body kind"`

---

### Task 7: Auth and Options tabs; folder and collection Properties

**Files:** Create `src/ui/src/auth_tab.cpp`, `src/ui/src/options_tab.cpp` (shared widgets `AuthEditor`, `OptionsEditor` in private headers, reused by the dialog), `src/ui/include/mr/ui/properties_dialog.h`, `src/ui/src/properties_dialog.cpp`; modify `collection_tree_menu.cpp` (context menu and Collection menu gain **Properties…**), `collection_session.*` (`updateFolderSettings(path, Auth, Options)`, `updateCollectionSettings(Auth, Options)` — saved immediately); tests `tests/ui/auth_options_test.cpp`.

**Interfaces:**
- Auth tab: kind combo (`authKind`: Inherit, No auth, Basic, Bearer token, API key) and the fields for the kind; when Inherit, a read-only line `"Using <kind> from <folder or collection name>"` computed with `effectiveAuth`. Password/token/key value fields use `QLineEdit::Password` echo with a "Show" checkbox.
- Options tab: each option has a "Use default" checkbox (unchecked = request value); defaults shown greyed with their source ("from collection"). Fields: Follow redirects, Timeout (ms, 0 = none), Verify TLS, Client certificate (cert file, key file, passphrase), Proxy (System / None / Manual + URL).
- Properties dialog (folder or collection): name (read-only here; rename stays in the tree), Auth editor (collection: no Inherit choice), Options editor (defaults); OK saves via the session methods.

- [ ] **Step 1: Write the failing tests**
  - `AuthTabEditsRoundTrip` per kind; `InheritShowsSource` ("Using Bearer token from Petstore"); `SecretFieldsAreMaskedUntilShown`.
  - `OptionsUseDefaultsUntilOverridden`; `TimeoutZeroMeansNone` label.
  - `PropertiesDialogSavesFolderAuth` (call the dialog's `apply()` directly — no `exec` in tests) → folder.yaml has the auth, a child request's Inherit line updates.
  - `SendUsesInheritedAuth` (TestServer: request Inherit, collection Bearer → server saw the header).
- [ ] **Step 2–4:** run (fail) → implement → run `--repeat until-fail:3` (pass).
- [ ] **Step 5: Commit** `git commit -s -m "ui: auth and options tabs, folder and collection properties"`

---

### Task 8: Response view and Copy as curl in the UI

**Files:** Create `src/ui/include/mr/ui/response_view.h`, `src/ui/src/response_view.cpp` (moved out of the request editor); modify `request_editor.cpp`, `main_window.cpp` (Request menu: **Copy as curl** `Ctrl+Shift+C`), `src/http/src/client.cpp` (`kMaxResponseBytes` = 200 MB cap: stop reading, `Response::truncated = true`); tests `tests/ui/response_view_test.cpp`.

**Interfaces:**
- `class ResponseView : public QWidget` — `void showResponse(const core::Response&)`, `void showError(const QString&)`, `void clear()`. Tabs `Response`, `Headers (n)`; right of the tab row: `statusLabel` (coloured per Global Constraints), `timeLabel` (total ms; tooltip with DNS / connect / TLS / first byte / total), `sizeLabel` (`1.2 KB`, `3.4 MB`), `versionLabel` (`HTTP/2`).
- Body modes (`bodyModeCombo`): Pretty (JSON only, default for JSON), Raw, Hex (default for binary = contains NUL or invalid UTF-8 in the first 64 KiB), Image (default for `image/*`, `QImage::loadFromData`; failure → "Cannot display image" and falls back to Hex). Hex shows the first 64 KiB as `offset  hex  ascii` lines plus `"Showing the first 64 KiB of <size>"`.
- Above `kMaxPrettyPrintBytes` the body is shown raw and unhighlighted with a **Highlight anyway** button (`forceHighlightButton`) that enables both for this response.
- `core::Response` gains `bool truncated = false;`; truncated responses show `"Response truncated at 200 MB"` in the status bar.
- Copy as curl: resolves the current request exactly as Send would (effective auth/options, variables) and puts `toCurl` on the clipboard; status `"Copied as curl"`.

- [ ] **Step 1: Write the failing tests**
  - `StatusIsColouredByClass` (200 green, 301 navy, 404 red), `TimingTooltipListsPhases`, `SizeIsHumanReadable`, `HttpVersionShown`.
  - `JsonDefaultsToPretty`, `RawToggleShowsBytesAsSent`, `BinaryDefaultsToHex`, `ImageDefaultsToPreview` (1×1 PNG bytes), `BrokenImageShowsMessage`.
  - `LargeBodyIsPlainUntilForced` (3 MB JSON → not highlighted, button visible; click → highlighted).
  - `LargeBinaryResponseStaysResponsive`: 50 MB binary served by TestServer → `waitFor` response shown within 10 s, then a 100 ms `QTimer` fires on time while the view is shown (event loop not blocked > 500 ms), hex shows the 64 KiB note.
  - `CopyAsCurlPutsResolvedCommandOnClipboard`.
  - http: `ResponseIsTruncatedAtCap` (set the cap through a test-only `SendOptions::maxResponseBytes` defaulting to `kMaxResponseBytes`; serve 2 MB with cap 1 MB → `truncated`, body size 1 MB).
- [ ] **Step 2–4:** run (fail) → implement → run `--repeat until-fail:3` (pass).
- [ ] **Step 5: Docs:** README "What works", `docs/architecture.md` (request flow with effective auth/options; response view), `docs/file-format.md` (Task 4 keys), `src/ui/README.md`, `src/http/README.md`, `src/core/README.md`; AGENTS.md if a rule changed; re-render `docs/images/main-window.png` showing a JSON response (throwaway program in the scratchpad, look at it before committing).
- [ ] **Step 6: Commit** `git commit -s -m "ui: response view (status, timings, pretty/raw/hex/image) and copy as curl"`

# Bug Sweep Wave 1 (Libraries) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix every wave 1 entry of `docs/backlog.md` (core, storage, http, scripting, openapi)
to its "Done when", as amended by the design's decisions, and remove each entry from the backlog.

**Architecture:** Fixes stay inside the module that owns the bug. They touch `mr_ui` only where
an entry needs it: the Copy as curl note, the save cache owner, the stored snapshot, and the
import wizard. Four groups of tasks touch separate files, so four helpers can run in parallel
worktrees: A = core + scripting, B = storage, C = http, D = openapi. Task 14 (docs and backlog)
runs last, by the main agent.

**Tech Stack:** C++20, GoogleTest, libcurl, cpp-httplib, yaml-cpp, nlohmann/json, Qt 6 (UI touch
points only).

**Spec:** docs/superpowers/specs/2026-12-26-backlog-bug-sweep-design.md (entries quoted from
docs/backlog.md)

## Global Constraints

- All `AGENTS.md` rules hold. No Qt in `mr_core`/`mr_storage`/`mr_http`/`mr_scripting`/`mr_openapi`.
  Put `///` on every public symbol. Commit with `git commit -s` and end each message with
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Tests never touch the internet (`tests/support/test_server.h`, 127.0.0.1). Do not use `QTRY_*`.
  Never put a fixed `qWait` before a negative assertion. Give every timing assertion a wide margin.
- Never delete or overwrite a file the app did not write. Write atomically, and only when meaning
  changes.
- Every message quoted in the docs matches the code: change both in the same commit.
- Helpers never push, never watch CI, and never use `pgrep -f` wait loops. Run builds and tests
  in the foreground with a timeout. Only the main agent pushes.
- Build and test: `cmake --build --preset dev && ctest --preset dev`. Before the push, the main
  agent also runs the `ci` preset (warnings as errors, clang-tidy).
- Each fixed entry's section is deleted from `docs/backlog.md` in Task 14, not by helpers. This
  avoids merge conflicts.
- Do not touch the window-icon work (`packaging/icons/`, `.rc` files, `setWindowIcon`).

## Review Focus

1. **A save right after an outside edit.** An outside edit that keeps the file size and lands in
   the same mtime tick must still be seen. The cache is cleared whenever the watcher reports a
   change, and a save after that reads the file. Test in Task 5.
2. **Restarting the mock or the login listener on the same port.** Right after it served
   requests, a restart must not read as busy (TIME_WAIT). Test in Task 9, for both listeners.
3. **A request rename whose undo also fails.** The error names what is stranded, and nothing is
   deleted. Test in Task 4.
4. **Importing Basic auth twice into the same collection.** The second import gives `username_3`
   (not a second `username_2`), and placeholders in the imported auth follow the rename. Test in
   Task 13.
5. **A token save while `tokens.local.yaml` was hand-broken.** The broken file stays byte-identical
   and the save reports it. Test in Task 3.

---

## Group A: core and scripting

### Task 1: Core fixes (duplicate names, `displayOrder`, HEAD in Copy as curl)

**Files:**
- Modify: `src/core/src/environment.cpp` (`entriesOf`), `src/core/src/collection.cpp`
  (`displayOrder`), `src/core/src/curl_export.cpp`, `src/core/include/mr/core/curl_export.h`,
  `src/ui/src/request_editor.cpp` (Copy as curl message)
- Test: `tests/core/environment_test.cpp`, `tests/core/collection_test.cpp`,
  `tests/core/curl_export_test.cpp`, `tests/ui/response_view_test.cpp` (next to the existing
  `Copied as curl` tests)

**Interfaces:**
- Produces: `bool core::curlLeavesOutBody(const Request& resolved)` in `curl_export.h`. It is
  true when `resolved.method == "HEAD"` and the body would be sent (the internal `sendsBody`).

- [ ] **Step 1: Failing tests**
  - `Environment.FirstDeclarationWinsEvenWithoutValue`: the collection declares `[{name: a,
    secret: true}, {name: a, value: "x"}]` with no local value. `scopeValues(...).collection`
    has no `a`, and `entriesOf` (through the public scope listing the UI uses) marks `a` secret.
  - `Collection.DisplayOrderOfTenThousandItemsIsFast`: a folder holds 10,000 requests, and its
    `order` lists them reversed plus 100 unknown slugs. The result equals the reversed list.
    `EXPECT_LT(elapsed, 500ms)` (wide margin for Debug; the old code takes seconds).
  - `CurlExport.HeadWithBodyUsesHeadAndDropsBody`: a HEAD request with a JSON body exports
    `--head`, with no `--request` and no `--data-raw`. `curlLeavesOutBody` is true. For HEAD
    without a body it is false.
  - UI: Copy as curl of HEAD with a body puts `--head` on the clipboard. The status message ends
    with ` — HEAD sends no body; body left out`.
- [ ] **Step 2: Run them; they fail.** `ctest --preset dev -R "FirstDeclarationWins|DisplayOrderOfTenThousand|HeadWithBody"`
- [ ] **Step 3: Implement.** In `entriesOf`, the first declaration of a name claims it (insert
  into `declared` first; skip later ones even if they have a value). No per-variable scan. In
  `displayOrder`, build an `unordered_set` of the existing slugs and one of the slugs already
  listed. In `toCurl`, a HEAD request always gets `--head` and its body is skipped. Add
  `curlLeavesOutBody`, then append the message in `request_editor.cpp` after the existing notes.
- [ ] **Step 4: Run the tests; they pass.** Run the full `ctest --preset dev`; it is green.
- [ ] **Step 5: Commit** `core: first declaration wins; linear displayOrder; HEAD drops body in curl`

### Task 2: Scripting: the stored snapshot is checked

**Files:**
- Modify: `src/scripting/include/mr/scripting/api.h` (`PreRequestInput::stored`, and the same
  field of the test-script input), `src/scripting/src/api_run.cpp`,
  `src/ui/src/send_pipeline.cpp`, every other caller that builds these inputs (find them with
  `grep -rn "\.stored\b\|PreRequestInput\|TestInput" src tests`), `docs/scripting-api.md` if it
  mentions the contract
- Test: `tests/scripting/api_test.cpp`

**Interfaces:**
- Produces: the type of `stored` becomes `std::optional<core::ScopeValues>`. Left empty
  (`nullopt`), the run does not start and `run.error` is exactly
  `Script input has no stored snapshot`. An engaged but empty `ScopeValues` is valid (nothing is
  stored).

- [ ] **Step 1: Failing test** `ScriptApi.MissingStoredSnapshotIsAnError`. Run a pre-request
  input with `stored` unset and a script `vars.unset("a")`. Expect `run.error ==
  "Script input has no stored snapshot"`, and expect the script did not run (no console line
  from `console.log("ran")` before the unset). Add the same check for the test-script input.
- [ ] **Step 2: Run it; it fails to compile or fails.**
- [ ] **Step 3: Implement.** Change the field and check it in both run entry points before the
  context is made. Update every caller: the existing tests that already pass a snapshot keep
  working once they assign the optional. Fix the header comment.
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `scripting: refuse a run without the stored snapshot`

## Group B: storage

Run these tasks in order: they share `store.cpp` and `store_common.cpp`.

### Task 3: Storage writes (YAML escaping, broken files kept, history, messages)

**Files:**
- Modify: `src/storage/src/format_common.cpp` (`doubleQuoted`, `isPlainSafe`, `scalarValue`),
  `src/storage/src/store_common.cpp` (`writeIfChanged`), `src/storage/src/history.cpp`,
  `src/storage/src/store.cpp` (request-script message, around the `"could not read "` text),
  `src/storage/src/store_scripts.cpp` (folder-script message), `docs/file-format.md`
- Test: `tests/storage/format_test.cpp`, `tests/storage/tokens_test.cpp`,
  `tests/storage/environment_store_test.cpp`, `tests/storage/history_test.cpp`,
  `tests/storage/store_test.cpp`

- [ ] **Step 1: Failing tests**
  - Extend `Format.KeywordLikeValuesRoundTrip` with these values: NUL (`std::string("a\0b", 3)`),
    NEL (`"a\xC2\x85" "b"`), U+2028, U+2029, and a value with the invalid byte `"\xFF"`. Each
    written text must be valid UTF-8 (add a small `isValidUtf8` helper in the test). It must
    contain no raw `\xC2\x85`, `\xE2\x80\xA8` or `\xE2\x80\xA9` bytes. Re-reading must give the
    value back, except the invalid byte, which becomes U+FFFD (`"\xEF\xBF\xBD"`).
  - `Tokens.UnparsableFileBetweenReadsIsKept`: add a test seam in `store_internal.h`:
    `/// Test only: called by writeIfChanged with the file just before it reads it.`
    `void detail::setBeforeCompareHookForTesting(std::function<void(const fs::path&)>)` (pass an
    empty function to clear it). During `saveToken`, the hook writes `"{not yaml"` into
    `tokens.local.yaml`. Afterwards the file must still hold exactly that text, the result must
    have `ok == false`, and `skipped` must name the file. Write the same test for
    `collection.local.yaml` through `saveLocal`.
  - `History.BearerLineHasNoOAuth2Key`: a Bearer request's history line has no `"oauth2"` key.
    An OAuth 2.0 request's line still has one. Reading a line without `oauth2` works and gives
    default OAuth 2.0 settings.
  - `Store.UnreadableRequestScriptMessage` and `Store.UnreadableFolderScriptMessage` assert the
    exact warnings below (make a script unreadable with a directory of the same name, as the
    existing tests do).
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - `doubleQuoted` writes U+0085, U+2028 and U+2029 as `\u0085`, `\u2028` and `\u2029`, and
    replaces each invalid UTF-8 sequence with U+FFFD. `isPlainSafe` returns false for strings
    that hold any of these code points or invalid UTF-8. Decision (agent): no save warning,
    because strings that come from the UI are always valid UTF-8. Say so in a comment.
  - In `isPlainSafe`, add a comment above the word list: `y`, `n`, `on`, `off`, `yes` and `no`
    stay quoted because YAML 1.1 tools read them as booleans (decision 1).
  - `writeIfChanged`: when `canonical` is given and the existing text differs from `contents`
    and does not parse (`canonical(existing) == nullopt`), mark the file skipped and do not
    write. This covers tokens and every local file at once.
  - `history.cpp`: write `oauth2` only when `r.auth.kind` is OAuth 2.0. Reading already accepts
    a missing key; check it.
  - Messages, one pattern: `Skipped <file>: could not read <script>; <consequence>`.
    - Request: `Skipped <x.request.yaml>: could not read <x.pre.js>; the request is not loaded and its files are kept`
    - Folder: `Skipped <folder/_folder.pre.js>: could not read it; the folder loads without it and the file is kept`
      stays as it is.
    - The request's symlink variant becomes `Skipped <x.request.yaml>: <x.pre.js> is a symbolic link (not followed); the request is not loaded and its files are kept`.
    - Grep `docs/` and `tests/` for the old texts and update them.
  - `docs/file-format.md`:
    - one paragraph on the quoted words (decision 1).
    - `proxyUrl` is kept in every proxy mode, so switching back to Manual restores it; only
      Manual uses it (decision 2).
    - the symlink error `Refusing to write through a symbolic link: <path>`, and how to fix it:
      replace the link with a copy of the file (decision 8).
  - Add `Format.ProxyUrlKeptInEveryMode`: a request with `proxy: none` and a `proxyUrl` writes
    and re-reads the URL.
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `storage: escape NEL and line separators; keep broken local files; slimmer history`

### Task 4: Renames (Windows retry, request rename rollback)

**Files:**
- Modify: `src/storage/src/store_common.cpp` (`renamePath`), `src/storage/src/store.cpp`
  (`writeFileAtomically`, `renameItemOnDisk`)
- Test: `tests/storage/store_test.cpp`

**Interfaces:**
- Produces (internal, `store_internal.h`): `bool detail::isTransientRenameError(const
  std::error_code& ec)`. On Windows it is true only for `ERROR_ACCESS_DENIED` (5),
  `ERROR_SHARING_VIOLATION` (32) and `ERROR_LOCK_VIOLATION` (33) in `std::system_category()`. On
  every other platform it is always false.

- [ ] **Step 1: Failing tests**
  - `Store.RequestRenameRollsBackWhenAScriptRenameFails` (POSIX; `GTEST_SKIP` on Windows and when
    running as root): the request has `.request.yaml` and `.pre.js`. Create the target
    `<new>.pre.js` as a non-empty directory, so the rename fails because the target exists.
    Afterwards every file is under the old slug, `ok == false`, and the error names the
    script. Note which file is renamed first in `requestFileSuffixes` and make the *second*
    rename fail.
  - `Store.RequestRenameReportsAFailedUndo`: when the undo also fails, the error contains
    `could not move back`, and no file is deleted.
  - `Store.TransientRenameErrors`: `isTransientRenameError` is false for
    `std::make_error_code(std::errc::filename_too_long)`. On Windows (`#ifdef _WIN32`) it is true
    for `std::error_code(32, std::system_category())` and false for code 206.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement.** Both Windows retry loops retry only while `isTransientRenameError(ec)`.
  `renameItemOnDisk` keeps a list of the renames done. On failure it renames them back in
  reverse order and reports a failed undo as `; could not move back <path>: <error>`, the same
  wording `moveItemOnDisk` uses. Reuse its code if it can be factored out cleanly.
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `storage: roll back a failed request rename; retry only transient Windows errors`

### Task 5: Save cache (no re-read of unchanged files)

**Files:**
- Modify: `src/storage/include/mr/storage/store.h`, `src/storage/src/store.cpp`,
  `src/storage/src/store_internal.h`, `src/storage/src/store_common.cpp`,
  `src/storage/src/store_scripts.cpp` (if it reads during a save),
  `src/ui/src/collection_session.cpp` and `.h` (own the cache, clear it on watcher events),
  `AGENTS.md` (the known-limit line), `docs/architecture.md` (around line 278)
- Test: `tests/storage/store_test.cpp`, `tests/ui/collection_session_test.cpp`

**Interfaces:**
- Produces, in `store.h`:

```cpp
/// What saves saw on disk, per file: size, modification time and contents. A save skips
/// reading (and parsing) a file whose size and time still match. Not thread-safe; one per
/// open collection.
class SaveCache {
public:
    /// Forgets every file (call when the file watcher reports a change).
    void clear();
    /// How many files the last save that used this cache read from disk.
    [[nodiscard]] std::size_t filesReadLastSave() const;
    // private members: the builder's choice
};
SaveResult saveCollection(const std::filesystem::path& dir, const core::Collection& c,
                          SaveCache* cache = nullptr);
```

- [ ] **Step 1: Failing tests**
  - `Store.SecondSaveOfUnchangedCollectionReadsNothing`: write a collection of 1,000 requests in
    10 folders and save it once with a cache. The second save with the same model has
    `filesReadLastSave() == 0` and `written` empty.
  - `Store.SaveCacheSeesAnOutsideEdit`: after a cached save, rewrite one request file with other
    content (another size). A save of a model that changed that request must not overwrite the
    outside edit's meaning when the file can no longer be parsed (as today). It must read that
    file (`filesReadLastSave() >= 1`).
  - `Store.SaveCacheClearReadsAgain`: after `clear()`, the next save reads every file it compares.
  - UI: `CollectionSession.WatcherEventClearsSaveCache`: an outside edit reported by the watcher,
    followed by a save, reads the file. Use an observable hook: expose the session's last
    `filesReadLastSave()` through a test-only accessor in the session, documented with `///`.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement.**
  - Thread the cache through `SaveCtx` (`SaveCache* cache`). Every read in the save path goes
    through one helper that checks `(size, mtime)` against the cache before it reads: this
    covers `existingIsUnreadable`, `writeIfChanged` and the folder and script checks. After a
    successful write, the cache records the new size, mtime and contents. A parse result may be
    cached with the contents.
  - The session holds one `SaveCache` and passes it in `collection_session.cpp:501`.
  - It calls `clear()` on every watcher notification and after every rename, move or delete.
  - Measure a cached save of an unchanged 1,000-request collection in the `dev` build. Put the
    time in the commit message; the target is under 20 ms.
  - Update `AGENTS.md`:
    `Collection saves run on the UI thread (an unchanged file is not read again; the first save after opening or an outside change reads the collection).`
  - Update `docs/architecture.md` the same way.
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `storage: save cache skips unchanged files`

### Task 6: New-collection import leaves no partial files

**Files:**
- Modify: `src/storage/src/store.cpp` (`writeNewCollection`), `src/storage/include/mr/storage/store.h`
  (its comment), `src/ui/src/import_wizard.cpp` (the message near `"The folder may now hold partial files"`)
- Test: `tests/storage/store_test.cpp`, `tests/ui/openapi_ui_test.cpp`

- [ ] **Step 1: Failing tests**
  - `Store.NewCollectionFailureLeavesNoFolder`: the target does not exist, and a write fails
    half way (POSIX: a model whose second folder's directory name is taken by a read-only file
    in the temp folder, or another failure the builder can force without root). After the
    failure the target does not exist and no `.mr-new-*` temporary folder is left next to it.
  - `Store.NewCollectionFailureInEmptyFolderRemovesOnlyItsFiles`: the target is an existing
    empty folder. After a failed write the folder still exists and is empty.
  - UI: the wizard shows the new message on a failed write. Text:
    `Could not write the collection: <error>. Nothing was left in the folder.`
    Assert it with `FIND` and the message box.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement** the split agreed in the design:
  - When `dir` does not exist, write everything into `<parent>/.mr-new-<random>` and rename it
    to `dir` at the end. On failure, remove the temporary folder (the app wrote all of it).
  - When `dir` is an existing empty folder, write into it. On failure, remove the files in
    `SaveResult::written` and the directories this write created, deepest first, each only if
    it is empty. Never remove `dir` itself.
  - The wizard's old "may now hold partial files" sentence goes away.
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `storage: a failed new-collection write leaves nothing behind`

## Group C: http

### Task 7: Client fixes (cancel at the cap, header check, Windows cert paths, quick exit)

**Files:**
- Modify: `src/http/src/client.cpp`
- Test: `tests/http/client_test.cpp`, `tests/http/body_test.cpp`

- [ ] **Step 1: Failing tests**
  - `HttpClient.CancelAtTheSizeCapIsCancelled`: a test server streams more than
    `kMaxResponseBytes` (reuse the existing cap test's server). The cancel token is set from
    inside the server's stream callback once about `kMaxResponseBytes` bytes have gone out.
    Expect `ErrorKind::Cancelled` and no response. If that cannot be ordered reliably, put a
    test seam in `client.cpp`'s write callback that sets the token when the cap trips; document
    it with `///`.
  - `HttpTls.ClientCertUnderNonAsciiFolder` (`#ifdef _WIN32` only): the cert path is
    `<temp>/sértificat/client.pem`.
    - When the file is missing, the message is `Cannot read client certificate <path>` with
      the path in UTF-8.
    - When the file exists (any PEM text), the message is not that one.
    - Do the same for the key: `Cannot read client key <path>`.
  - `HttpClient.QuitDuringALoginLeavesNoCrash`: `EXPECT_EXIT` runs a child process. The child
    starts a `send` on a detached thread against a 127.0.0.1 server that accepts and never
    answers, then calls `std::exit(0)` while it is in flight. Expect `ExitedWithCode(0)`.
    Skip it on platforms where gtest death tests are not available.
- [ ] **Step 2: Run them; they fail** (the cancel test; the others may pass already on Linux).
- [ ] **Step 3: Implement**
  - After `perform`, the cap turns into success only when `!cancel.isCancelled()`.
  - `hasControl` uses `static constexpr std::string_view kBreaks{"\r\n\0", 3}`.
  - On Windows, read the cert and key files through `std::filesystem::path` from UTF-8. Pass
    them as `CURLOPT_SSLCERT_BLOB` / `CURLOPT_SSLKEY_BLOB` (`CURL_BLOB_COPY`). If a file cannot
    be read, return `ErrorKind::Other` with the messages above. Other platforms keep the path
    options.
  - Set `CURLOPT_QUICK_EXIT` to 1 on every handle under
    `#if LIBCURL_VERSION_NUM >= 0x075700`.
  - Run the quit test once under ASan locally:
    `cmake -B /tmp/claude-1000/s/226701030013/scratchpad/asan -DCMAKE_CXX_FLAGS=-fsanitize=address ...`
    Record the result for the PR.
  - Update `docs/` wherever client cert errors are listed (grep `client certificate`).
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `http: cancel beats the size cap; Windows cert blobs; quick exit`

### Task 8: Port probe for both listeners (wildcard holder, privileged port)

**Files:**
- Create: `src/http/src/port_probe.h`, `src/http/src/port_probe.cpp` (add to `src/http/CMakeLists.txt`)
- Modify: `src/http/src/callback_listener.cpp`, `src/http/src/mock_server.cpp`,
  `docs/oauth2.md`, `docs/manual/12-limits-and-troubleshooting.md`, `docs/architecture.md:267` if needed
- Test: `tests/http/callback_listener_test.cpp`, `tests/http/mock_server_test.cpp`

**Interfaces:**
- Produces (internal, `mr::http::detail`):

```cpp
/// Why a loopback port cannot be used, or `Free`.
enum class PortProblem { Free, InUse, NeedsPrivilege };
/// Binds and closes a probe socket on 0.0.0.0:<port>, without listen(). On POSIX it sets
/// SO_REUSEADDR (so ports in TIME_WAIT are free); on Windows it sets no options. Port 0 is
/// always Free.
PortProblem probeWildcardPort(int port);
/// The PortProblem a failed bind's error code means (EACCES/WSAEACCES-from-privilege ->
/// NeedsPrivilege on POSIX; EADDRINUSE/WSAEADDRINUSE -> InUse; anything else -> InUse).
PortProblem bindErrorProblem(int error);
```

- [ ] **Step 1: Failing tests**
  - `CallbackListener.PortHeldOnWildcardIsInUse` and `MockServer.PortHeldOnWildcardIsInUse`: the
    test binds and listens a socket on `0.0.0.0:<free port>` (no `SO_REUSEADDR`). Starting the
    listener or mock on that port fails with the existing "in use" message. This runs on every
    platform; it is the macOS and Windows check.
  - `CallbackListener.RestartOnSamePortAfterUseWorks` and `MockServer.RestartOnSamePortAfterUseWorks`:
    serve one request over a connection the client closes last (server side ends in TIME_WAIT
    if possible), stop, then start again on the same port. The restart succeeds.
  - `CallbackListener.PrivilegedPortNeedsRights`: try port 80. `GTEST_SKIP` when a plain bind of
    `127.0.0.1:80` succeeds (root, Windows, macOS). Otherwise the message is exactly
    `Port 80 needs administrator rights; change the Callback URL`.
- [ ] **Step 2: Run them; they fail** (on Linux the wildcard tests may already pass; they are
  for CI).
- [ ] **Step 3: Implement.** Keep `errno` / `WSAGetLastError()` from the failed bind in
  `listenOnLoopback` (return it with the result). Before the real bind, both listeners call
  `probeWildcardPort`. The callback listener's messages are `Port <port> is in use; change the
  Callback URL` and `Port <port> needs administrator rights; change the Callback URL`. The mock
  keeps `Port <port> is in use; change it in Preferences`. Add
  `Port <port> needs administrator rights; change it in Preferences` for it, and put both new
  texts in `docs/oauth2.md` and manual chapters 12 and 13.
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `http: probe the wildcard address; name privileged ports`

### Task 9: Callback listener loop (failed poll, connection limit, late cancel)

**Files:**
- Create: `src/http/src/callback_loop.h` (internal helpers, so tests can reach them)
- Modify: `src/http/src/callback_listener.cpp`
- Test: `tests/http/callback_listener_test.cpp`

**Interfaces:**
- Produces (internal, `mr::http::detail`):

```cpp
/// What the listener does after a failed poll: wait `wait` (always one poll slice, 100 ms)
/// and go on, or give up. Only failures that are not "would block" count toward the limit
/// of 10 in a row; `failures` is the running count, reset by the caller after a good poll.
struct PollFailure { bool giveUp; std::chrono::milliseconds wait; };
PollFailure afterFailedPoll(int& failures, bool onlyWouldBlock);
```

- [ ] **Step 1: Failing tests**
  - `CallbackLoop.FailedPollAlwaysWaits`: 100 calls with `onlyWouldBlock = true` never give up,
    and each one returns `wait == 100ms`. Nine calls with `false` do not give up; the tenth
    does.
  - `CallbackListener.SeventeenthConnectionClosesTheOldestIdle`: open 16 idle connections, then
    a 17th that sends a good callback. The result arrives well before the 5 s read timeout
    (`< 3s`).
  - `CallbackListener.CancelAfterTheOutcomeKeepsTheOutcome`: send a good callback, and cancel
    while the reply drains. The result still carries `code`.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement.** Use `afterFailedPoll` in the loop, and sleep `wait` after any failed
  poll. When the limit is reached on accept, close the idle connection (phase `Reading`, nothing
  received yet) with the oldest deadline instead of refusing the new one. Refuse only when none
  is idle. Wildcard holders are covered by Task 8.
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `http: listener waits after a failed poll and makes room for new connections`

### Task 10: Mock `/delay` cap

**Files:**
- Modify: `src/http/src/mock_routes.h` (constant), `src/http/src/mock_server.cpp` (`Impl::handle`),
  `docs/manual/12-limits-and-troubleshooting.md`, `docs/manual/13-samples-and-mock-server.md`
- Test: `tests/http/mock_server_test.cpp`

**Interfaces:**
- Produces: `inline constexpr int kMockMaxConcurrentDelays = 4;` in `mock_routes.h`.

- [ ] **Step 1: Failing test** `MockServer.FifthConcurrentDelayGets503`. Start 4 `/delay/10`
  requests on threads and wait until the server counts 4 waiting; expose the count through a
  `///`-documented test accessor or poll `/json` timing. Then:
  - A fifth `/delay/1` returns `503` within 1 s, with body
    `{"error":"Too many delayed requests at once (at most 4); try again later"}`.
  - A `GET /json` returns `200` within 1 s.
  - Stop the server; the 4 waiting requests get the existing stop `503`.
- [ ] **Step 2: Run it; it fails.**
- [ ] **Step 3: Implement** an atomic count of waiting delays in `Impl`. Check and increment it
  under `wakeMutex` before the wait, and decrement it after.
- [ ] **Step 4: Docs.** Add the limit to the limits table in chapter 12. In chapter 13, add the
  message to the `/delay` row or to the messages table.
- [ ] **Step 5: Full `ctest --preset dev` is green, then commit** `mock: at most 4 delays wait at once`

## Group D: openapi

### Task 11: Loader edge cases and example warnings

**Files:**
- Modify: `src/openapi/src/spec.cpp`, `src/openapi/src/yaml_json.cpp`, `src/openapi/src/examples.cpp`,
  `docs/openapi.md`
- Test: `tests/openapi/spec_test.cpp`, `tests/openapi/examples_test.cpp`

- [ ] **Step 1: Failing tests**
  - `Spec.UnquotedThreePointTenIsRefused`: `openapi: 3.10` (a YAML number) is refused with
    `OpenAPI 3.10 is not supported (only 3.0 and 3.1)`. Read the scalar's source text, not the
    double. `openapi: 3.1` (unquoted) is still accepted.
  - `Spec.ExpandLimitMessageUsesTheLimit`: the message is built from the constant. Test that
    the text equals `"The document expands to more than " + std::to_string(limit / (1024*1024)) + " MB"`,
    with the limit exposed in an internal header.
  - `Spec.AliasAsMappingKey`: document the `<complex key N>` behaviour in `docs/openapi.md` and
    pin it with a test.
  - `Spec.EachRefCostsOneSafeKey`: give `safeKey` a test-only call counter (`///`) in the
    internal header. A spec with 5 file `$ref`s to 2 files calls it 5 times.
  - `Spec.CaseOnlyDifferentRefsLoadOnce` (`#ifdef _WIN32`): `./A.yaml` and `./a.yaml` load the
    file once. Fix: key files by `fs::weakly_canonical` path lower-cased on Windows.
  - `Examples.DedupeWarningsWithASet`: 10,000 duplicate warnings collapse to 1, with the order of
    first appearance kept.
  - `Examples.OutOfMemoryWarningNamesTheSchema`: an injected `std::bad_alloc` (a test-only hook in
    `examples.cpp` that throws on the n-th call, documented with `///`) gives the warning
    `Example cut short: not enough memory` with a non-empty `where` (the schema pointer).
  - `Examples.TypeOfNullAndEmpty`: `type: ["null"]` → `"null"`, `type: []` → `""`. Document both
    in a `///` comment on `typeOf`.
  - In `docs/openapi.md`, add a sentence saying that required parameters get type-generated
    examples.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement the fixes named in each test.**
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `openapi: loader edge cases and example warnings`

### Task 12: Export fixes (server of a skipped request, U+FFFE, tests)

**Files:**
- Modify: `src/openapi/src/export.cpp` (around `servers_.push_back`, `emitString`, `emitYaml`),
  `src/openapi/src/yaml_json.cpp` and its header (receive the emitter), `docs/openapi.md`
  (`sensitiveName` as a stated behaviour, decision 5)
- Test: `tests/openapi/export_test.cpp`, `tests/ui/openapi_ui_test.cpp`

- [ ] **Step 1: Failing tests**
  - `Export.SkippedLongPathAddsNoServer`: export only a request whose path is longer than 1,000
    characters. The document has no `servers`.
  - `Export.NonCharacterSurvivesYaml`: a description with U+FFFE survives YAML export and
    re-import byte for byte. JSON already does; assert both.
  - `Export.FolderExportUsesGrandparentAuth`: auth is set on a grandparent folder, and a folder
    two levels below is exported. Its requests get the grandparent's security.
  - UI `OpenApiUi.ExportDialogSavesTheFile`: drive the dialog to save into a temp folder, then
    check the file exists with the suffix.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement**
  - Check the path length before adding the server.
  - `emitString` writes non-characters (U+FFFE, U+FFFF and U+FDD0–U+FDEF) as `\uXXXX` escapes
    in a double-quoted scalar.
  - Move `emitString` and `emitYaml` into `yaml_json.cpp`, declared in its internal header.
  - Add a "Redaction" paragraph to `docs/openapi.md`. It says that names holding `token`,
    `secret`, `session` and the other strong words are always blanked, even harmless ones like
    `tokenizer`, by design: never under-redact.
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `openapi: export fixes and tests`

### Task 13: Import into an open collection renames clashing auth variables

**Files:**
- Modify: `src/ui/src/import_wizard.cpp` (the plan near line 95, `IntoOpenPlan`), `docs/openapi.md`
- Test: `tests/ui/openapi_ui_test.cpp`

**Interfaces:**
- Produces (file-local in `import_wizard.cpp`): `std::set<std::string, std::less<>>
  authVariableNames(const core::Collection& imported)`. It returns the placeholder names used
  in the auth fields of the collection, its folders and its requests (`core::findPlaceholders`
  over each auth string field).

- [ ] **Step 1: Failing tests**
  - `OpenApiUi.ImportBasicAuthRenamesClashingUsername`: the open collection declares
    `username`. Importing a spec with HTTP Basic security gives the variable `username_2`, and
    the imported auth uses `{{username_2}}`. The existing `username` keeps its value. The note
    lists the rename and does not list `username` as kept.
  - `OpenApiUi.SecondImportGivesUsernameThree`: import the same spec again; it gives
    `username_3`.
- [ ] **Step 2: Run them; they fail.**
- [ ] **Step 3: Implement.** In the plan loop, a declared name is renamed when `v.secret ||
  authVariableNames(imported).contains(v.name)`. Compute the set once. Update `docs/openapi.md`
  (import into an open collection: every auth variable that clashes is renamed).
- [ ] **Step 4: Full `ctest --preset dev` is green.**
- [ ] **Step 5: Commit** `import: rename every clashing auth variable`

## Wrap-up (main agent)

### Task 14: Merge, docs check, backlog, push

**Files:**
- Modify: `docs/backlog.md`

- [ ] **Step 1: Merge.** Cherry-pick or merge each helper branch into `bugfix-wave-1`, then run
  `cmake --preset ci && cmake --build --preset ci && ctest --preset ci`. Everything is green,
  including clang-tidy.
- [ ] **Step 2: Check the quoted messages.** For each message changed in Tasks 1–13, grep the
  docs and manual for the old text. None is left.
- [ ] **Step 3: Update the backlog.** Delete these wave 1 sections from `docs/backlog.md`:
  - Core: Duplicated variable names; `displayOrder`; HEAD with a body.
  - Storage: saves re-read; request rename rollback; Windows renames; invalid UTF-8; `y`/`n`;
    script messages; symlinked `collection.yaml`; `proxyUrl`; token file race; history
    `oauth2`.
  - HTTP: Cancel at the cap; two string allocations; non-ASCII cert paths; privileged port;
    login thread; listener; the mock on `0.0.0.0`; eight concurrent `/delay/10`.
  - Scripting: `stored` snapshot.
  - OpenAPI: loader edge cases; example warnings; export skipped long path; U+FFFE;
    new-collection import; clashing `username`; `sensitiveName`; OpenAPI test gaps.

  Also drop the "Three Windows-only entries" sentence from the intro once those entries are
  gone. The cert-path entry goes now; the other two leave in wave 2.
- [ ] **Step 4: Commit** `docs: backlog after wave 1`
- [ ] **Step 5: Push and open the PR** `Bug sweep wave 1: libraries`. The PR body lists each
  fixed entry, the ASan run result (Task 7) and the save-cache timing (Task 5). It ends with
  `🤖 Generated with [Claude Code](https://claude.com/claude-code)`. Watch CI. Fix the Windows
  and macOS failures in one batch per round.

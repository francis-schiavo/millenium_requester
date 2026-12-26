# Backlog bug sweep: design

Date: 2026-12-26. Status: awaiting approval; decisions agreed with the user (bugs only; three waves); builder check done.

## Intent

v0.2.0 shipped with 75 entries in `docs/backlog.md`. The user wants every known bug, gap and
cost fixed so the next release has no known bugs, without adding features. Each fixed entry is
removed from the backlog in the PR that fixes it (the backlog's own rule).

## Goals

- Fix every entry listed under "In scope" below, each to its "Done when" in `docs/backlog.md`,
  or to the decision recorded here where this document overrides it.
- Three PRs (waves), so CI runs about three times.
- Docs, manual and code stay in step (`AGENTS.md`: every limit or message quoted in the docs
  matches the code).

## Non-goals (stay in the backlog)

- New features: "Password, Implicit and Device Code grants", "Extra token and authorization
  parameters", "No retry after a 401", "Sample descriptions live only in the test scripts".
- The GitHub Pages site (Plan 8d, deferred by the user).
- "Windows exe has no icon; no window icon anywhere": another agent is working on it. Do not
  touch `packaging/icons/`, `src/app/main.cpp` window-icon code, `.rc` files or `SetupIconFile`.
- "Binaries are unsigned": needs a certificate or a signing programme only the user can get.
- "AppImage needs glibc 2.35 or newer": needs a new build container; left for later.

## Anti-goals

- A fix that changes a tracked file's bytes when its meaning did not change, deletes or
  overwrites a file the app did not write, or adds network access (all `AGENTS.md` rules hold).
- A fix that redacts less in OpenAPI export or history than today.
- Flaky tests: no fixed `qWait` before negative assertions, no `QTRY_*`, no timing test without a
  margin.

## Constraints

- All `AGENTS.md` rules. Commits with `git commit -s`.
- Process (user rule): helpers may run in parallel (separate worktrees, files that do not
  overlap), but only the main agent pushes to GitHub. A pipeline takes 15–20 minutes; push once
  per wave, plus fix pushes only when CI fails.
- Windows- and macOS-only fixes are verified on CI (Windows and macOS runners exist in
  `ci.yml`); they need a test that runs there.

## Approaches considered

- **A. One branch, one PR.** Fewest pipelines, but one very large PR, and Windows-only fixes see
  CI only at the end.
- **B. One PR per area (about 8).** Easy to review, about 8+ pipelines.
- **C. Three waves, one PR each (chosen by the user).** About three pipelines; Windows fixes get
  CI in wave 1; wave 2 is built while wave 1's CI runs (wave 2 branches from wave 1 and is
  rebased on `main` once wave 1 merges).

## Decisions (agreed with the user)

1. **`y`, `n`, `on`, `off`, `yes`, `no` stay quoted** for YAML 1.1 tools. Say so in the code
   comment (`format_common.cpp`) and `docs/file-format.md`.
2. **`proxyUrl` is kept in every proxy mode**, so switching back to Manual restores it. Test it
   and document it in `docs/file-format.md`.
3. **Import into an open collection renames every auth variable that clashes** (`username2`, ...),
   not only secrets. Test with Basic auth into a collection that has `username`; update the import
   note and `docs/openapi.md`.
4. **Copy as curl of HEAD with a body** exports `--head`, leaves the body out, and says so in a
   note (the same channel as other Copy as curl notes; if there is none, a comment line in the
   copied command is the builder's call).
5. **`sensitiveName` keeps over-redacting.** No allow-list. Move the entry's text into
   `docs/openapi.md` as a stated behaviour and remove it from the backlog.
6. **A port another program holds on `0.0.0.0` counts as busy** for both the mock server and the
   OAuth callback listener (probe bind of `0.0.0.0:<port>` without `SO_REUSEADDR` first), on
   every platform. *Builder check, settled by the agent:* on POSIX the probe sets
   `SO_REUSEADDR` like the real bind, so connections left in TIME_WAIT after a stop never read as
   busy (a restart on the same port must keep working; add a restart test for both listeners).
   It still fails against a live `0.0.0.0` listener, which is what we need to detect. That must be
   checked on the macOS runner. On Windows the probe sets no options. The probe only binds and
   closes. It never calls `listen`, so no firewall prompt appears.
7. **Mock `/delay`: at most 4 delayed requests wait at once**; a fifth gets `503` with a clear
   message (wording is the builder's; it goes in manual chapters 12 and 13).
8. **Symlinked `collection.yaml`: no code change.** `docs/file-format.md` explains the error and
   how to replace the link with a file.

## In scope, by wave

Entry titles are those of `docs/backlog.md`.

### Wave 1: libraries (`mr_core`, `mr_storage`, `mr_http`, `mr_scripting`, `mr_openapi`)

Touches UI code only where an entry's fix or test needs it.

- Core: "Duplicated variable names: secret flag lost; quadratic check"; "`displayOrder` is
  quadratic"; "HEAD with a body is exported as `--request HEAD`" (decision 4).
- Storage: "Collection saves run on the UI thread and re-read the collection" (stat snapshot;
  then update the known-limit line in `AGENTS.md` and `docs/architecture.md`); "A request rename
  that fails half way is not rolled back"; "Windows renames retry on every error"; "Values with
  invalid UTF-8 or U+0085 are written raw"; "`y` and `n` are quoted" (decision 1);
  "Folder-script and request-script messages are worded differently"; "Symlinked
  `collection.yaml` cannot save changes" (decision 8); "`proxyUrl` is saved in every proxy mode"
  (decision 2); "Token file: a write can race another writer"; "History lines carry an empty
  OAuth 2.0 object".
- HTTP: "A Cancel exactly at the 200 MB cap reads as a truncated success"; "Two string
  allocations per header for the line-break check"; "Non-ASCII client certificate and key paths
  on Windows"; "A privileged port is reported as \"in use\""; "A login thread left behind at exit
  can race libcurl's teardown" (`CURLOPT_QUICK_EXIT` only when the libcurl in use has it;
  *settled by the agent:* no ASan preset or CI job. A CI test makes the resolve hang through a
  test hook, quits and must not crash; the builder runs it once under ASan locally and says so
  in the PR);
  "The listener: busy waits and a foreign wildcard bind" (decision 6); "The mock binds a port
  another app holds on `0.0.0.0` (macOS, Windows)" (decision 6); "Eight concurrent `/delay/10`
  requests stall the mock" (decision 7).
- Scripting: "`stored` snapshot is a caller contract only".
- OpenAPI: "Loader edge cases"; "Example warnings and types"; "Export: a request skipped for a
  long path has already added its server"; "Export: YAML turns U+FFFE into U+FFFD";
  "New-collection import: partial files and no cancel" (cancel is not required; the "no partial
  files" half is. *Settled by the agent, to keep the never-delete rule:* when the target folder
  does not exist, write into a temporary folder next to it and rename it at the end. When the
  user picked an existing empty folder, write into it, and on failure remove only the files and
  folders this write created (`SaveResult::written`). Never remove or replace the user's own
  folder. Update the wizard's message to match); "Import into an open collection keeps a clashing
  `username`" (decision 3); "`sensitiveName` blanks harmless names" (decision 5); "OpenAPI test
  gaps".

### Wave 2: UI, manual, mock wiring, tests

- Request editor: "CR LF in a body becomes LF"; "Switching the body kind clears undo"; "Copy as
  curl leaves out the default 30 s timeout".
- Send pipeline: "The response is copied for tests".
- Response view: "Large single-line bodies stall the UI briefly"; "The 8 MB display cut can split
  a character; invalid UTF-8 is replaced silently"; "Response view test gaps".
- Skins: "A stylesheet with syntax errors is accepted silently"; "Stylesheet `url()` reads local
  images; selector cost is unbounded" (rule cap value is the builder's; it goes in
  `docs/skins.md`); "Skin warnings: late non-UTF-8 folders and built-in warnings are dropped";
  "Stylesheet colours do not reach the text around a coloured method"; "Method colours: small
  tab-title gaps".
- Sessions and shutdown: "Logout does not save state"; "The file watcher holds directory
  handles on Windows"; "Pipeline drain test cannot fail"; "Collection keys of unreachable UNC
  paths"; "A save failing at quit shows no error".
- OAuth 2.0 UI: "Token broker: lost save at quit, exception safety, runner note"; "Small OAuth 2.0
  cleanups".
- Samples: "The sample copy runs on the UI thread".
- Manual: "Manual screenshots"; "Manual opened before a modal dialog stays blocked"; "Refused
  images show `[image]` before Qt 6.8"; "Manual search matches within one paragraph only";
  "macOS: request-tab cycling shortcut is taken by the system app switcher"; "F1 topics only for
  script editors and Auth".
- Tests: "Test gaps from earlier plans"; "Test server: atomics declared after the server"; "Test
  server: 200 ms read timeout"; "Send-shortcut test helper takes the last match".

### Wave 3: build, packaging, docs

- "Linux packages ship libcurl 7.81" (build libcurl 8.x with OpenSSL and nghttp2 in the release
  job and bundle it).
- "Linux packages bundle only the xcb and offscreen platform plugins" (add Wayland; xcb stays
  the default).
- "CI never builds the `release` preset"; "Long line in THIRD_PARTY_NOTICES.txt";
  "`qt_wait.h` needs gtest and Qt6::Test from its users"; "yaml-cpp could build as a shared
  library"; "No include checking" (`misc-include-cleaner` in CI, warnings as errors); "Lines over
  the wrap width".
- Last: the backlog's intro is updated to say what remains and why (the non-goals above).

## Left to the builder

- How each fix is built, within the backlog entry's "Fix" and the decisions above.
- Message wording not fixed here, as long as docs quote it exactly.
- How manual screenshots are produced (offscreen render or a real display), as long as they show
  the Windows 2000 skin, carry alt text and pass `Bundle.LinksAndImagesResolve`.
- How the Windows watcher fix is built (recursive `ReadDirectoryChangesW` on the root, or
  releasing the watcher in the background), as long as its "Done when" holds on Windows CI.
- Splitting each wave among parallel helpers, by files that do not overlap.
- Whether a version bump and tag follow wave 3 is the user's call; this work does not tag.

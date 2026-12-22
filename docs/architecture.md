# Architecture

## Modules

Each module is a CMake library with its own tests; lower layers know nothing of higher ones.
Rows marked *planned* do not exist yet.

| Module | Responsibility | Depends on |
|---|---|---|
| `core` | Data model (Request, Response, Header, Body, Auth, Options, Timings), variable resolution, auth/option inheritance, URL query helpers, curl export, JSON pretty printing | std, nlohmann/json |
| `storage` | Collections as YAML + JS files on disk: format, atomic writes, directory load/save | core, yaml-cpp |
| `http` | Execute requests with libcurl; timings, timeouts, cancel | core, libcurl |
| `scripting` *(planned)* | QuickJS-ng sandbox and the `req`/`res`/`env` API | core |
| `openapi` *(planned)* | Import/export | core, yaml-cpp |
| `ui` | Qt Widgets: main window, collection tree, tabs, editors, sessions, skin, request controller | core, storage, http, Qt 6, KSyntaxHighlighting |
| `app` | `main()` | ui |

## Dependency direction

```
app -> ui -> http -> core
        |  \-> storage -> core
        \---------> core
```

Only `ui` and `app` may use Qt. `core`, `storage` and `http` stay Qt-free so they can be tested alone and
reused (for example by a future CLI runner).

## Request flow

1. The user clicks Send in `MainWindow`, which asks the current tab's `RequestEditor` to build a `core::Request` from its widgets.
2. The editor asks its send-context provider (`CollectionWiring`) for the effective auth and
   options: `core::effectiveAuth` / `effectiveOptions` over the current folder tree, with the
   editor's own unsaved settings standing in for the stored request's, plus the collection folder.
3. `RequestController::send` calls `detail::prepareRequest` (`send_prepare.h`): it resolves the
   request with `core::resolveRequest`, then the auth and the text options (proxy URL, certificate
   paths) with the same variable scopes, applies the auth (`core::applyAuth`) and makes relative
   file paths absolute. If any `{{variable}}` stays unresolved it emits
   `failed("Unresolved variable: ...")` and sends nothing. **Copy as curl** calls the same
   `prepareRequest`, so the command is what Send would send; it differs only in tolerating
   unresolved variables (they stay as `{{name}}` and are named in the status message). It applies
   the app's defaults (redirects followed, TLS verified) and exports Manual and None proxies
   (`--proxy`, `--noproxy '*'`) and the client certificate and key (`--cert`, `--key`); the key's
   passphrase is not exported. Only the fields in use are resolved: the auth fields of the chosen
   kind and the proxy URL in Manual mode. A scratch tab (no collection) sends with its own auth and
   options.
4. It emits `started()` and runs `http::send` on a worker thread (`QtConcurrent`), passing a
   shared `http::CancelToken`; the System proxy mode is libcurl's environment-variable handling.
   The body is kept up to `http::kMaxResponseBytes` (200 MB); past that the transfer is aborted and
   the response comes back with `truncated` set.
5. `http::send` returns a `SendResult` (a `core::Response` or an `ErrorKind` plus message).
6. A `QFutureWatcher` delivers the result back on the UI thread as `finished(Response)` or
   `failed(QString)`; the tab's `RequestEditor` hands it to its `ResponseView`. Clicking Send again
   while busy cancels (the button reads "Cancel").

## Response view

`ResponseView` shows the status (coloured by class), time (phases in the tooltip), size, HTTP
version, the headers, and the body in one of four modes: Pretty (JSON), Raw, Hex (the first 64 KiB)
and Image. The default is chosen from the content: images by `Content-Type: image/*`, binary
(NUL or invalid UTF-8 in the first 64 KiB) as Hex, JSON as Pretty. Work that can be heavy never
runs on the UI thread by default: image decoding and the pretty-printing of a body the user forced
past 2 MB run on a worker thread; the hex view only formats 64 KiB; at most 8 MiB of text enter the
editor. Above 2 MB (`core::kMaxPrettyPrintBytes`) a body is shown raw and unhighlighted until the
user presses **Highlight anyway**, which highlights it (highlighting itself runs on the UI thread,
so it can take seconds on a multi-megabyte body).

## Collections

A collection is a folder of readable files (see [file-format.md](file-format.md)).

- **Session.** `CollectionSession` (one per open collection) loads the folder through
  `storage::loadCollection`, owns the in-memory `core::Collection` and applies every change
  (edit, add, rename, move, delete) to it first.
- **Autosave.** Changes are saved 500 ms after the last one; closing a tab or a collection and
  quitting flush at once. There are no "save?" prompts.
- **File watching.** The session watches its folder. Its own saves are recognised and ignored;
  changes by other programs reload the affected request into unmodified tabs, and a removed or
  renamed collection folder is reported on the status bar while open tabs keep their content.
- **Tree and tabs.** `CollectionTree` shows every open session. Activating a request makes
  `CollectionWiring` (internal to `ui`) open or focus a `RequestEditor` tab in `RequestTabs`; edits
  flow tab -> session -> autosave, and renames, moves and removals flow back to retarget or close
  tabs.
- **Restart.** `AppState` keeps the open collections and tabs in `QSettings`; `MainWindow` saves
  them on close (collections also whenever one is opened or closed) and restores them on start.
- **Never lose data.** The app never deletes or overwrites a file it did not write. Files are
  written atomically (temp file, then rename) and only when their meaning changes. A file that
  cannot be parsed is skipped, named in a warning, and never overwritten or deleted, not even by
  an explicit Delete of its folder. New slugs avoid every name in use on disk (stray scripts,
  plain directories, notes), so the app never adopts a file or directory it did not create; a
  folder is renamed by renaming its directory, so everything in it moves along. A collection
  with a newer `version` is refused and left untouched. If the collection folder disappears
  (for example `git checkout`), edits stay in memory and are saved when it comes back; closing
  or quitting with edits that still cannot be saved lists them in a warning first.

## Threading rule

Network I/O never blocks the UI: it only happens inside `http::send` on a worker thread, and
results return to the UI thread through Qt signals. Collection saves run on the UI thread and
re-read the collection first (so a change made on disk is never overwritten); that costs about
0.1 s per save for a 1,000-request collection. This is a known limit; moving storage off the
UI thread is a planned improvement. `send` is thread-safe (one libcurl handle per
call) and cancellation is cooperative through `CancelToken`.

## Where to start reading

- `src/core/include/mr/core/model.h`: the data everything else passes around.
- `src/http/include/mr/http/client.h`: the whole HTTP contract in one header.
- `src/storage/include/mr/storage/store.h`: the on-disk contract.
- `src/ui/include/mr/ui/collection_session.h`, `request_controller.h`, then `main_window.h`.
- `tests/`: each test file shows how its module is meant to be used.

# Architecture

## Modules

Each module is a CMake library with its own tests; lower layers know nothing of higher ones.
Rows marked *planned* do not exist yet.

| Module | Responsibility | Depends on |
|---|---|---|
| `core` | Data model (Request, Response, Header, Body, Timings), variable resolution, JSON pretty printing | std, nlohmann/json |
| `storage` *(planned)* | Collections as YAML + JS files, file watching, history, settings | core, yaml-cpp |
| `http` | Execute requests with libcurl; timings, timeouts, cancel | core, libcurl |
| `scripting` *(planned)* | QuickJS-ng sandbox and the `req`/`res`/`env` API | core |
| `openapi` *(planned)* | Import/export | core, yaml-cpp |
| `ui` | Qt Widgets: main window, editors, skin, request controller | core, http, Qt 6, KSyntaxHighlighting |
| `app` | `main()` | ui |

## Dependency direction

```
app -> ui -> http -> core
        \---------> core
```

Only `ui` and `app` may use Qt. `core` and `http` stay Qt-free so they can be tested alone and
reused (for example by a future CLI runner).

## Request flow

1. The user clicks Send in `MainWindow`, which builds a `core::Request` from the widgets.
2. `RequestController::send` calls `core::resolveRequest` with the variable scopes. If any
   `{{variable}}` stays unresolved it emits `failed("Unresolved variable: ...")` and sends nothing.
3. Otherwise it emits `started()` and runs `http::send` on a worker thread (`QtConcurrent`),
   passing a shared `http::CancelToken`.
4. `http::send` returns a `SendResult` (a `core::Response` or an `ErrorKind` plus message).
5. A `QFutureWatcher` delivers the result back on the UI thread as `finished(Response)` or
   `failed(QString)`; `MainWindow` shows it. Clicking Send again while busy cancels (the button
   reads "Cancel").

## Threading rule

The UI thread never blocks. Network I/O only happens inside `http::send` on a worker thread;
results return to the UI thread through Qt signals. `send` is thread-safe (one libcurl handle per
call) and cancellation is cooperative through `CancelToken`.

## Where to start reading

- `src/core/include/mr/core/model.h`: the data everything else passes around.
- `src/http/include/mr/http/client.h`: the whole HTTP contract in one header.
- `src/ui/include/mr/ui/request_controller.h`, then `main_window.h`.
- `tests/`: each test file shows how its module is meant to be used.

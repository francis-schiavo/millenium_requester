# mr_ui

**Owns:** everything Qt: skins (`skin.h`: built-in skins in `skins/`, user skins from
`<configDir>/skins`; see `docs/skins.md`) and appearance preferences (`appearance.h`: skin, font,
highlight limit), `CodeEditor` (line numbers and KSyntaxHighlighting), `RequestController` (variable
resolution, worker thread, signals) and `RequestEditor` (one request: editor, controller, Copy as
curl), `ResponseView` (status, timings, size, HTTP version; Pretty/Raw/Hex/Image body modes; forced
highlighting; headers), `RequestTabs` (closable, movable tabs of editors; scratch or tied to a
collection item), `CollectionSession` (one open collection: model, debounced autosave through
`mr_storage`, file watching), `CollectionTree` (open collections as a tree with a context menu, including New Resource:
`src/new_resource_dialog.*` over `core::makeResource`),
`PropertiesDialog` (auth and option defaults of a folder or collection; the Auth and Options tabs of
the request editor share its `AuthEditor` / `OptionsEditor`), `CookieJars` and `CookiesDialog` (a
cookie jar per collection and environment, viewable and clearable from Tools › Cookies…),
`HistoryStore` / `HistoryDock` (View › History: every sent request, the request as typed with its
response; written by one background thread, flushed on close), `EnvironmentEditor` and
`GlobalsDialog` (Environment › Manage Environments, Globals), variable support in every field that
resolves `{{variables}}` (URL, body, header/param/form cells, auth and option fields, Properties):
colouring and hover tooltips (`variable_highlight.h`) and the `{{` / Ctrl+Space completion popup fed
by `core::listVariables`, secrets masked (`variable_completer.h`; cells via `FieldTable`),
`AppState` (open collections and tabs, active environments and the recent collections list kept in
`QSettings` across runs), the send pipeline (`send_pipeline.h`: pre-request scripts, send, tests on
a worker thread, shared by the request editor and the runner), `RunnerWindow` (Run Folder / Run
Collection and its results list), `ImportWizard` and `ExportDialog` (File › Import OpenAPI… /
Export…: `mr_openapi` on a worker thread), the bundled manual (`docs/manual/` and the reference docs
as `:/manual/` resources; `src/manual_library.*`: pages, GitHub-style heading anchors, link
resolution, search; `src/manual_window.*`: the `ManualWindow` viewer (Help › User Manual, Help ›
Scripting Reference; contents, search, Back/Forward; only bundled pages and images, http(s) links
open in the browser on click), `setHelpTopic` and the app-wide F1 context help, usable over modal
dialogs), `PreferencesDialog` (script limits, font, highlight limit, mock server port),
`MockController` (`src/mock_controller.*`: Tools › Mock Server starts and stops the `mr_http` mock
server on the port preference; the `mockStatus` status bar label; stopped on quit), File › Open
Sample Collection (`src/sample_copy.*`: copies `samples/collection/`, bundled as
`:/samples/collection/` resources, into an empty folder (staged in a temporary directory inside an
existing folder or beside a new one, then moved into place; never removing or replacing the chosen
folder), then opens it with the `Mock server` environment active) and the script editors (each with
an Insert example menu: `src/script_examples.*`, snippets the tests run in the engine), Test Results
and Console views and `MainWindow` (owns the sessions; the internal `CollectionWiring` in
`src/collection_wiring.*` ties sessions, tree and tabs together).

**Must not:** block the UI thread on the network, call libcurl directly, or hold business logic that
belongs in `core` or `http`. Known limit: collection saves run on the UI thread and re-read the
collection first, about 0.1 s per save for 1,000 requests (planned improvement).

**Public entry points** (`include/mr/ui/`, namespace `mr::ui`): `loadSkins`, `applySkin`,
`applyAppearance`, `MainWindow`, `RequestController`, `CodeEditor`, `RequestEditor`, `ResponseView`,
`RequestTabs`, `CollectionSession`, `CollectionTree`, `PropertiesDialog`, `AppState`, `AppPaths`,
`EnvironmentEditor`, `GlobalsDialog`, `CookieJars`, `CookiesDialog`, `HistoryStore`, `HistoryDock`,
`RunnerWindow`, `ImportWizard`, `ExportDialog`, `PreferencesDialog`.

**Test:** `build/dev/tests/mr_ui_tests` (sources in `tests/ui`); `ctest --preset dev` sets
`QT_QPA_PLATFORM=offscreen`. Wait for async results with the `waitFor` helper; never use `QTRY_*`
with GoogleTest (failures are silently ignored).

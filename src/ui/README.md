# mr_ui

**Owns:** everything Qt: the Windows 2000 skin (`skin.h`), `CodeEditor` (line numbers and
KSyntaxHighlighting), `RequestController` (variable resolution, worker thread, signals) and
`RequestEditor` (one request: editor, response viewer, controller), `RequestTabs`
(closable, movable tabs of editors; scratch or tied to a collection item), `CollectionSession`
(one open collection: model, debounced autosave through `mr_storage`, file watching),
`CollectionTree` (open collections as a tree with a context menu), `AppState` (open collections
and tabs kept in `QSettings` across runs) and `MainWindow` (owns the
sessions; the internal `CollectionWiring` in `src/collection_wiring.*` ties sessions, tree and
tabs together).

**Must not:** block the UI thread (collection files are saved on it: they are small), call libcurl directly, or hold business logic that belongs in
`core` or `http`.

**Public entry points** (`include/mr/ui/`, namespace `mr::ui`): `applyWin2000Skin`, `MainWindow`,
`RequestController`, `CodeEditor`, `RequestEditor`, `RequestTabs`, `CollectionSession`,
`CollectionTree`, `AppState`.

**Test:** `build/dev/tests/mr_ui_tests` (sources in `tests/ui`); `ctest --preset dev` sets
`QT_QPA_PLATFORM=offscreen`. Wait for async results with the `waitFor` helper; never use `QTRY_*`
with GoogleTest (failures are silently ignored).

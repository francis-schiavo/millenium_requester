# mr_ui

**Owns:** everything Qt: the Windows 2000 skin (`skin.h`), `CodeEditor` (line numbers and
KSyntaxHighlighting), `RequestController` (variable resolution, worker thread, signals) and
`MainWindow`.

**Must not:** block the UI thread, call libcurl directly, or hold business logic that belongs in
`core` or `http`.

**Public entry points** (`include/mr/ui/`, namespace `mr::ui`): `applyWin2000Skin`, `MainWindow`,
`RequestController`, `CodeEditor`.

**Test:** `build/dev/tests/mr_ui_tests` (sources in `tests/ui`); `ctest --preset dev` sets
`QT_QPA_PLATFORM=offscreen`. Wait for async results with the `waitFor` helper; never use `QTRY_*`
with GoogleTest (failures are silently ignored).

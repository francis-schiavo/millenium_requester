# Status bar Offline label and dialog title buttons

**Dialog part dropped:** KWin shows minimize and maximize on dialogs whatever the window flags
say, and Windows and GNOME show none already, so the app has nothing to change.

Short design (small change).

## Intent

- The status bar's `Offline` label reads like "no network" while requests still send. It is fixed
  text meant as a privacy note, and the manual never explains it. Remove it.
- Dialogs show minimize and maximize buttons that do nothing. Hide them, so the title bar holds only
  the buttons that work.

## Goals

- No `Offline` label: drop `offlineLabel_` (`main_window.h`, `main_window.cpp`) and the word in
  `docs/manual/01-getting-started.md`.
- Every dialog shows title and close only: Collection/Folder Properties, Preferences, Environments,
  Globals, Cookies, Export, Import OpenAPI wizard, New request/folder, Move to folder, OAuth2 login.
- Dialogs stay resizable by their edges.

## Non-goals

- The Runner and Manual windows: real windows, their minimize and maximize work, they keep them.
- Message boxes and input dialogs (`QMessageBox`, `QInputDialog`): Qt's own, left as they are.
- The main window screenshot: the label is small; retaking it is not part of this change.

## Approaches

1. **One helper, called in each dialog constructor** (picked): `detail::useDialogButtons(QWidget*)`
   sets `Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint`.
   One place for the rule; one line per dialog.
2. Set the flags inline in each constructor: same effect, the rule repeated eleven times.
3. Properties only: smallest, leaves the same dead buttons on the other dialogs.

The user picked fixing all dialogs; the helper is my call.

## Constraints

- Some window managers (GNOME) may still draw buttons despite the hint; KDE and Windows obey.
- New public function gets a `///` comment; the helper lives in `src/ui/src` (detail).

## Tests

- One UI test per dialog: its `windowFlags()` hold no `WindowMinimizeButtonHint` or
  `WindowMaximizeButtonHint` and do hold `WindowCloseButtonHint`.
- Main window test: no child named `offlineLabel`.

## Left to the builder

- Header name and where tests live (existing dialog test files where they exist).

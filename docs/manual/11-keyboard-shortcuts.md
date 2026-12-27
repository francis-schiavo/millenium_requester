# Keyboard shortcuts

These are the app's own shortcuts. Menus also show their shortcut next to the command, and on
Linux and Windows most menus and buttons have an underlined letter you can press with `Alt`.
Text fields and editors have the usual editing keys of your system on top.

On macOS, `Ctrl` on this page means `Cmd`, with the exceptions noted in each section.

## Main window

| Keys | What it does |
|---|---|
| `Ctrl+Return` | Send the request of the current tab, or cancel it while it runs (**Request › Send**). |
| `Ctrl+Shift+C` | Copy the current request as a curl command (**Request › Copy as curl**). |
| `Ctrl+E` | Open the environment editor (**Environment › Manage Environments…**). |
| `Ctrl+Tab` | Go to the next request tab. |
| `Ctrl+Shift+Tab` | Go to the previous request tab. |
| `F1` | Open the manual at the chapter about where you are: the scripting tutorial from a script editor, the Auth chapter from an Auth tab, the variables chapter from the environment editor, the OpenAPI chapter from the import wizard or the export dialog, the runner chapter from the runner, the history and cookies chapter from the history list or the cookies dialog, the skins and preferences chapter from Preferences; else the start page (**Help › User Manual**). Works in dialogs too. |

Enter in the address field sends the request, like `Ctrl+Return`.

On macOS, `Ctrl+Tab` and `Ctrl+Shift+Tab` are pressed with the Control key, not `Cmd`: the system
takes `Cmd+Tab` to switch between apps.

## Collection tree

These work while the tree has the focus.

| Keys | What it does |
|---|---|
| `F2` | Rename the selected folder or request. |
| `Del` | Delete the selected folder or request, after asking. |
| `Alt+Up` | Move the selected folder or request one place up. |
| `Alt+Down` | Move the selected folder or request one place down. |

Enter on a request opens it in a tab.

## Variable fields

| Keys | What it does |
|---|---|
| `Ctrl+Space` | Inside an unfinished `{{`, open the list of variables. |

On macOS, press the Control key with Space (`Cmd+Space` works too, but the system usually takes it
for Spotlight). The system may take Control+Space for switching input sources; see
[Pick a variable from the list](04-variables-and-environments.md#pick-a-variable-from-the-list).

While the list is open, `Up` and `Down` move in it, `Enter` or `Tab` inserts the variable and `Esc`
closes it.

## Console

| Keys | What it does |
|---|---|
| `Ctrl+C` | In the response's **Console** tab, copy the selected lines (all lines when none is selected). |

## In the manual

| Keys | What it does |
|---|---|
| `Alt+Left` | Back to the page you came from (`Cmd+[` on macOS). |
| `Alt+Right` | Forward again (`Cmd+]` on macOS). |

On Windows, `Backspace` also goes back and `Shift+Backspace` forward. `F1` in the manual brings it
to the front and keeps the page you are on.

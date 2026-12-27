# Skins

A skin sets the Qt style, the colour palette, the font, an optional Qt stylesheet and the colour
theme of the code editors. View › Skin switches skins while the app runs; there is no restart.
The choice is saved in the app settings under `ui/skin` (where settings live per platform is in
the [README](../README.md#download)).

Four skins are built in:

| Id | Name | Qt style | Editor theme |
|---|---|---|---|
| `win2000` | Windows 2000 (default) | Windows | Default |
| `modern-light` | Modern Light | Fusion | Default |
| `modern-dark` | Modern Dark | Fusion | Breeze Dark |
| `high-contrast` | High Contrast | Fusion | Breeze Dark |

If the saved skin no longer exists (its folder was deleted), the app starts with Windows 2000.

## Font and highlight limit

Tools › Preferences › Appearance sets these independently of the skin:

- **Font** and **Size**: override the skin's font. An empty font or size 0 keeps the skin's
  (or the system's) font. Sizes are 6 to 24 points.
- **Highlight bodies up to**: 1 to 8 MB, default 2 MB. Larger response bodies are shown without
  highlighting or pretty printing until you press **Highlight anyway**.

## The skins folder

User skins are folders inside the `skins` folder of the app's config directory:

| OS | Folder |
|---|---|
| Linux | `~/.config/MilleniumRequester/Millenium Requester/skins/` |
| Windows | `%LOCALAPPDATA%\MilleniumRequester\Millenium Requester\skins\` |
| macOS | `~/Library/Preferences/MilleniumRequester/Millenium Requester/skins/` |

(The config directory is Qt's `QStandardPaths::AppConfigLocation`; on Linux it follows
`$XDG_CONFIG_HOME`.) The app does not create the folder; create it yourself.

Each skin is one folder: `skins/<id>/skin.json`, plus an optional stylesheet in the same folder.
The folder name is the skin's id. Skins are read once, at start: restart the app after adding or
changing a skin. User skins appear in View › Skin after the built-in ones, sorted by id.

## skin.json

```json
{
  "name": "Solarized Dark",
  "style": "Fusion",
  "palette": {
    "Window": "#002b36",
    "WindowText": "#93a1a1",
    "Base": "#073642",
    "AlternateBase": "#0a3d4a",
    "Text": "#eee8d5",
    "Button": "#073642",
    "ButtonText": "#93a1a1",
    "Highlight": "#268bd2",
    "HighlightedText": "#fdf6e3",
    "ToolTipBase": "#073642",
    "ToolTipText": "#eee8d5",
    "PlaceholderText": "#586e75",
    "Link": "#2aa198",
    "disabled": {
      "WindowText": "#586e75",
      "Text": "#586e75",
      "ButtonText": "#586e75"
    }
  },
  "font": { "families": ["Inter", "DejaVu Sans"], "pointSize": 10 },
  "stylesheet": "skin.qss",
  "editorTheme": "Solarized Dark"
}
```

| Field | Required | Meaning |
|---|---|---|
| `name` | yes | Shown in View › Skin. |
| `style` | yes | A Qt style key, compared without case: `Fusion` and `Windows` everywhere, plus the platform's own styles (for example `windowsvista`, `macOS`). An unknown style falls back to Fusion with a warning. |
| `palette` | no | Colour roles (below). The palette starts from the style's standard palette; roles you leave out keep the style's colours. |
| `palette.disabled` | no | The same roles, applied only to disabled widgets. |
| `font.families` | no | Font families; the first one installed wins. Empty or missing: the system font. |
| `font.pointSize` | no | 4 to 72; anything else is ignored (system size). |
| `stylesheet` | no | A Qt stylesheet (`.qss`) file name in the skin's folder. |
| `editorTheme` | no | A KSyntaxHighlighting theme name, for example `Default`, `Breeze Light`, `Breeze Dark`, `Solarized Light`, `Solarized Dark`, `Monokai`. Empty or unknown: a light or dark default, picked by the lightness of `Base`. |
| `methods` | no | Colours of the HTTP method words in the collection tree, the request tabs and History: an object of method name to colour, for example `{"GET": "#17702f", "PURGE": "teal"}`. Names are 1 to 32 characters of `A-Z a-z 0-9 - _`, matched without case, at most 32 entries (invalid entries count; the first 32 are taken in key order, which is alphabetical). If two keys differ only in case, the first in key order is used. Setting `methods` replaces the defaults completely; `{}` means no method colours. A method without a colour uses the normal text colour. Missing: a light set when `Base` has a lightness of 0.5 or more, else a dark set. Pick colours that read on `Base` and `Window`. |
| `variables` | no | Colours of the `{{...}}` placeholders in the editors, by kind: an object with the keys `global`, `collection`, `environment` (a variable from that scope), `local` (a value no scope declares, for example set by a script), `function` and `unresolved`, each a colour, for example `{"function": "#a3216f"}`. Unresolved placeholders and function errors stay underlined. Unlike `methods`, a key you leave out keeps the default, so `{}` changes nothing. Keys are case-sensitive (lower-case); at most 16 entries are read (the first 16 in key order, which is alphabetical). Missing: a light set when `Base` has a lightness of 0.5 or more, else a dark set. Pick colours that read on `Base`. |

Palette roles are the names of `QPalette::ColorRole`: `Window`, `WindowText`, `Base`,
`AlternateBase`, `ToolTipBase`, `ToolTipText`, `PlaceholderText`, `Text`, `Button`, `ButtonText`,
`BrightText`, `Light`, `Midlight`, `Mid`, `Dark`, `Shadow`, `Highlight`, `HighlightedText`, `Link`,
`LinkVisited` and, with Qt 6.6 or newer, `Accent`. A colour is any string `QColor::fromString`
accepts: `#rgb`, `#rrggbb`, `#aarrggbb` or an SVG colour name such as `navy`.

The built-in skins are in [src/ui/skins/](../src/ui/skins/); copy one as a starting point. A user
skin may reuse a built-in id (for example a folder named `win2000`); it then gets the id
`user-win2000` and does not replace the built-in.

## Limits and warnings

A broken skin never stops the app. It is skipped (or the bad part is ignored) and a warning shows
in the status bar at start, as `Skin "<id>": <message>`:

| Message | Result |
|---|---|
| `skin.json is not a regular file` (a link, a folder, a pipe) | skipped |
| `skin.json could not be read` | skipped |
| `skin.json is larger than 64 KB` | skipped |
| `skin.json is not valid JSON` | skipped |
| `skin.json needs "name" and "style"` | skipped |
| `the stylesheet must be a file in the skin's folder` (a path, a link, a missing file) | skipped |
| `the stylesheet is larger than 1 MB` | skipped |
| `the stylesheet has a syntax error; Qt dropped the broken rules` | loaded; Qt ignores the broken rules |
| `url(<value>) points outside the skin folder; the rule was dropped` | that rule is removed |
| `the stylesheet has more than 2,000 rules; it was not applied` | loaded without the stylesheet |
| `the stylesheet has more than 2,000 selectors; it was not applied` | loaded without the stylesheet |
| `unknown style "<style>"; using Fusion` | loaded with Fusion |
| `unknown palette role "<role>"` | that role is ignored |
| `"<value>" is not a colour for <role>` | that role is ignored |
| `"methods" must be an object` | the whole entry is ignored; the defaults are used |
| `"<key>" is not a method name` | that entry is ignored |
| `"<value>" is not a colour for method <KEY>` | that entry is ignored |
| `"<key>" repeats method <KEY>; using the first` | that entry is ignored |
| `Only the first 32 methods are used` | the rest are ignored |
| `Only the first 16 entries of "variables" are used` | the rest are ignored |
| `"variables" must be an object` | the whole entry is ignored; the defaults are used |
| `unknown placeholder kind "<key>"` | that entry is ignored |
| `"<value>" is not a colour for <kind>` | that entry is ignored |

In the `methods` and `variables` warnings and the `url()` warning, keys and values are cleaned
(control characters become spaces) and cut to 40 characters followed by `...`.

Two more messages have no skin id: `Skin folder could not be read: <name>` (for example a folder
name that is not valid UTF-8, also one that sorts after the 64th skin) and
`Only the first 64 skins in the skins folder are used` (at most 64 user skins are loaded; the rest
are ignored, but their names are still checked). A folder without `skin.json` is not a skin and is
ignored without a warning.

## Stylesheets

A stylesheet is applied to the whole app on top of the style and palette. Keep it small: the
Windows 2000 skin uses one only for the navy gradient of the pane headers and dock titles
(`QLabel#paneHeader`, `QLabel#collectionTreeHeader`, `QDockWidget::title`).

Things to know before you use a stylesheet from someone else:

- A syntax error that Qt reports (an unbalanced brace, a bad selector) shows the warning above. Qt
  also drops a bad declaration inside a rule without a message; that is not detected.
- `url(...)` may name only a file inside the skin's own folder, written relative to it (for example
  `url(img/a.png)`). Quoted or not, a value that is absolute, has `..` that leaves the folder, is a
  `file:` or other URL, starts with `:/`, contains a backslash, or reaches outside through a link
  removes its whole rule, with the warning above.
- In the collection tree, the History list and the request tabs, the method word of a row or tab
  is drawn in the skin's method colour and the rest of the text by the style, so a `color` rule on
  `QTabBar::tab`, `QTreeView::item` or `QListView::item` reaches it. A selected row is drawn by the
  style in `HighlightedText`, without method colour.
- A stylesheet with more than 2,000 rules (top-level `{ }` blocks) or more than 2,000 selectors
  (each rule counts one, plus one per comma in its selector list outside comments, strings,
  `( )` and `[ ]`, so `:not(a, b)` is one; the commas of a bracket left open count) is not
  applied: many rules or selectors make every repaint slow. The 1 MB cap applies too.

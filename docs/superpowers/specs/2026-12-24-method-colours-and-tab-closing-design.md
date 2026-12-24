# Method colours and tab closing — design

Approved by the maintainer on 2026-12-24 ("tree, tabs and history, agreed on everything else").

## Intent

Make long collections and full tab bars quicker to scan: each HTTP method gets its own colour, as
in Postman and Insomnia, and the tab bar gets the usual bulk close actions.

## Goals

1. **Method colours** in three places: the collection tree, the request tab titles and the
   History list. Only the method word is coloured, never the request name, URL or status.
   - Default hues: GET green, POST orange, PUT blue, PATCH purple, DELETE red, HEAD and OPTIONS grey.
     Any other (custom) method uses the normal text colour.
   - The tree keeps its short forms `DEL` and `OPT`; they take the DELETE and OPTIONS colours.
   - Each built-in skin gets its own shades, chosen to read well on its background:
     `win2000` and `modern-light` (light), `modern-dark` (dark). `high-contrast` keeps plain text.
     All colours are set in each built-in skin's `skin.json`.
   - A user skin may set its own colours in a new optional `"methods"` object of `skin.json`
     (method name → `#rrggbb`). A skin with no `"methods"` object gets the defaults. Its rules
     follow the other parts of the manifest: unknown or bad values are skipped with a warning, in
     the style and limits of `docs/skins.md`, and the skin still loads.
   - The selected row or tab keeps its readable highlight colours (the method colour must not
     make selected text unreadable).
2. **Tab closing**: right-click a tab to get Close, Close Others, Close to the Left, Close to the
   Right and Close All.
   - Actions that would close nothing are disabled (Close to the Left on the first tab, Close
     Others with one tab, and so on).
   - Closing works exactly as closing each tab by hand (`RequestTabs::closeTabAt`): a send still
     running in a closed tab is cancelled, and closing every tab leaves one empty `Untitled` tab.
   - No confirmation, except when a bulk close would drop an `Untitled` scratch tab the user has
     typed in (it is never saved). Then one question lists how many such tabs would be lost, with
     "Close anyway" and "Cancel", like the existing "Close anyway" box of Close Collection.
     Cancel closes nothing.
3. **Docs and tests**: the manual chapter on requests and tabs and the skins chapter, and
   `docs/skins.md`, describe both changes. Tests cover each close action (including the disabled
   states, the running send and the scratch question) and the method colours for each built-in
   skin and for a user skin with and without `"methods"`.

## Non-goals

- No colours in the Runner window or in the editor's method box (the maintainer chose tree, tabs
  and history only).
- No colour editor in Preferences; colours come from skins.
- No keyboard shortcuts for the new close actions.

## Anti-goals

- Colours that are hard to read on any built-in skin, or that hide the selection.
- A bulk close that loses typed scratch content without asking, or asks when nothing would be lost.
- A broken `"methods"` entry that stops a skin, or the app, from loading.

## Constraints

- AGENTS.md rules apply: skins are untrusted input and read only at start; `///` doc comments;
  `waitFor`/`FIND` in UI tests; every limit or message quoted in the docs matches the code.
- Qt 6.5 minimum; must work with the Fusion and Windows styles the skins use.

## Approaches

1. **Colours from the skin, with per-skin defaults (chosen).** Each built-in skin carries tuned
   shades, user skins can override them, high-contrast opts out. Costs a small manifest addition.
2. Fixed colours in code for every skin. Simplest, but one set cannot read well on both light and
   dark backgrounds, and high-contrast would lose contrast.
3. Colours derived from the palette (for example tinted from `Text`). Automatic, but the hues
   drift per skin and users cannot pick them.

The maintainer agreed to approach 1.

## Left to the builder

- How only the method word is painted in each place (an item delegate for the tree and History,
  a custom tab label or painting for the tab bar), as long as it works under every built-in skin
  and keeps the elided and "•" modified title behaviour.
- The exact shades per built-in skin (must keep at least 4.5:1 contrast against the skin's `Base`
  colour for the tree and History, and against its tab colour for tabs).
- The `"methods"` warning texts and limits, written in the style of `docs/skins.md`.
- How the tab context menu is wired (it may live in `RequestTabs`).

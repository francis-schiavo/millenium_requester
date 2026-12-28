# Italic titles for unsaved tabs

## Intent

The `• ` prefix on a tab title (`RequestTabs::setModified`) is too subtle, and it also blinks
during the normal half-second autosave wait. Users want a clear mark for tabs whose request is
really not saved.

## Goals

- The tab title is drawn in italic when:
  - a scratch tab (Untitled or History) was typed in (`TabInfo::typed`);
  - a collection tab has edits that could not be saved (a save failed, or the collection folder
    is gone);
  - the tab's request file was removed on disk (orphaned tab, `CollectionWiring::orphans_`).
- No mark while an edit only waits for autosave (`kAutosaveDelay`); nothing flashes while typing.
- The `• ` prefix is removed; italic is the only mark.
- The tab tooltip says why: `Not saved: typed in a new tab`, `Not saved: <save error>`
  (`CollectionSession::lastSaveError`), `Not saved: the file was removed`.
- Same in every skin; no skin key. The tab is sized for the italic title (no early eliding).
- Manual, chapter 2: "An italic tab title means its request is not saved."

## Non-goals and anti-goals

- No colour and no text marker.
- No change to when or how saving happens, or to the close questions.
- Never mark a tab as saved when its edits are not on disk.

## Approaches

1. **Italic drawn by the custom tab bar (picked):** a per-tab flag read by `request_tab_bar.cpp`,
   which already draws titles through its own style (the method word colour).
2. **Per-tab text colour (`setTabTextColor`):** rejected by the user (fights method colours and
   skins).
3. **Keep a text marker:** rejected by the user as too subtle.

## Left to the builder

- How the flag reaches the tab bar (tab data, a set of editors) and how the font is applied
  (style option, `tabSizeHint`).
- How the wiring learns that a save failed (the session's `problem` signal, or a new signal) and
  clears the mark after a later save works.

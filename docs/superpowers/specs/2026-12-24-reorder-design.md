# Reordering folders and requests: design

Date: 2026-12-24. Status: approved by the user (option B: reorder within a folder and move
between folders; same collection only).

## Intent

Today a collection tree shows folders and requests in the order of each folder's `order:` list
(`collection.yaml` for the top level, `folder.yaml` for a folder), with anything not listed after,
by name. There is no way to change that order or to move an item to another folder without
editing files by hand. Users want to arrange their collection the way they work: drag a request
up or down, drag it into another folder, drag a whole folder somewhere else.

## Goals

- Drag and drop in the collection tree: drop between two items to place it there, drop on a
  folder (or the collection) to put it inside, last. A line shows "between", a highlighted folder
  shows "inside".
- Keyboard and menu: **Move Up** and **Move Down** in the item's context menu, shortcuts
  Alt+Up and Alt+Down (within its parent only); **Move to Folder...** opens a small picker with
  the collection's folders (and the collection itself) for moves between folders without a mouse.
- The move is saved at once, like rename and delete. The Runner and Run Folder use the new order.
- Open tabs follow a moved request (or the requests inside a moved folder), with unsaved edits
  kept, the same way they follow a rename (`itemMoved`).

## Non-goals

- Moving between two open collections (the user chose same collection only). A drop on another
  collection's tree is refused (no drop indicator).
- Undo. Moves can be undone by moving back.
- Sorting commands (sort by name, by method).
- Reordering environments, history or tabs (tabs already drag).

## Anti-goals

- A move must never delete, overwrite or adopt a file the app did not write. Unknown files in a
  moved folder move with its directory; stray files next to a moved request stay where they are.
- A failed move must never leave an item half in two places: either it is in the new place, or it
  is still in the old one (with a message), never lost.
- Tracked files change only when their meaning changes: a drop back on the same place writes
  nothing.

## Rules

### Order only (same parent)

- The parent's `order:` list is rewritten as the full current display order with the item at its
  new place (so items that were unlisted become listed in the order the user saw). Written
  atomically through the existing save path. Nothing else changes.

### Move to another folder

- Target slug: the item keeps its slug if it is free in the target folder (`storage::namesInUse`,
  ASCII case-insensitive); otherwise it gets a new slug the same way a new item does (`-2`, `-3`,
  ...). Its display name never changes, so the tree shows the same name.
- A folder moves by renaming its directory into the target (everything inside moves along,
  unknown files included). A request moves by renaming its `.request.yaml`, `.pre.js` and
  `.test.js` into the target directory; the scripts move first and the request file last, and a
  failure renames back what already moved. Contents are not rewritten.
- Then both parents' `order:` lists are saved: the item is taken out of the old one and put at the
  drop place in the new one.
- A folder can't be dropped into itself or any folder inside it (no indicator; Move to Folder...
  leaves those out).
- The reserved top-level name `environments` is already in `namesInUse`, so a moved folder never
  takes it.
- The moved item now inherits the new folder's auth, defaults and folder scripts. This is how
  inheritance works and is not asked about; the manual says so.

### While other things happen

- Open tabs follow via `itemMoved(from, to)` (for a folder: every open request under it).
- A run in progress keeps the order it started with but follows moves: the Runner listens to
  `itemMoved` and updates the paths still waiting, so a moved request (or the requests in a moved
  folder) is still sent, from its new place, with its new folder's auth, defaults and scripts.
  This also fixes a rename during a run, which today makes the waiting request fail with "The
  request no longer exists". (My call after the builder check: the run should not fail because
  the user tidied the tree.)
- The file watcher must treat our own move as our change, not as items vanishing.
- A move while the collection folder is gone or the save fails shows the usual `problem` message
  and leaves the tree as it is on disk.

## Approaches considered

1. **Drag and drop plus Move Up/Down and Move to Folder (chosen).** Familiar from Postman and
   Insomnia; keyboard users are covered.
2. Drag and drop only: simplest, but no keyboard path.
3. A "Reorder..." dialog with a list and arrows: works without dragging, but slow for the common
   case and unlike the tools people know.

## Left to the builder

- How the drop indicator is drawn (Qt's built-in indicator is fine; keep it visible under every
  built-in skin).
- Whether drag uses Qt's model/view internal move or a custom drop handler (the tree is rebuilt
  from the session after each change, so a custom handler that calls the session is likely).
- Exact text of the move failure messages, following the existing rename messages.

## Notes from the builder check

- Moving needs a new storage function next to `renameItemOnDisk` (say `moveItemOnDisk`): today a
  request rename writes the new file and deletes the old one, but a move renames the files.
- If the files move but saving the order lists fails, the item sits in its new folder unlisted
  (shown last, by name) and the save is retried; nothing is lost.

# Duplicate a folder

## Intent

Duplicate works on requests only today (`core::duplicateRequest`; the tree menu disables it for
folders, `collection_tree_menu.cpp`). Users want to copy a whole folder tree in one step.

## Goals

- Collection tree: Duplicate is enabled on a folder (not on the collection root).
- The copy is named "<name> copy", placed right after the original, and selected.
- The whole tree is copied: subfolders, requests, pre-request and test scripts, folder auth and
  folder settings.
- Only the top folder gets a new slug (`storage::namesInUse` rules apply, as for every new slug);
  slugs inside keep their names, since they live in the new directory.
- Saved at once, like other structural edits.

## Non-goals and anti-goals

- No Duplicate on the collection root.
- Never copy files the app did not write (stray scripts, unknown files, plain directories): the
  copy holds only what the model holds. Never touch or remove anything in the original.
- No change to tracked files outside the new directory beyond the parent's order.

## Approaches

1. **Model copy (picked):** deep-copy the `core::Folder` in `mr_core`, give the top a unique slug,
   insert it after the original in the parent's order; the session saves as for any edit. Reuses
   the save path, atomic writes and slug rules; unknown files are left behind by design.
2. **Directory copy on disk:** copy the folder directory, then reload. Rejected: copies files the
   app does not own, bypasses the save cache and the slug rules.

## Left to the builder

- Naming of the core function (generalize `duplicateRequest` or add `duplicateFolder`).
- Tests in `tests/core` (tree copy, slug, order) and `tests/ui` (menu enabled, copy selected,
  files on disk), plus the manual and `docs/file-format.md` if they describe Duplicate.

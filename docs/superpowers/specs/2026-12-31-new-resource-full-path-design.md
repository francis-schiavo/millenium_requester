# New Resource: folders follow the full path from the root

Short design (small change). Same branch as the status bar and dialog buttons change.

## Intent

New Resource puts its folders under the selected folder, so with `api › v1` selected,
`/api/v1/users` makes `api › v1 › v1 › users`. The tree should follow the URL instead, and stay the
same wherever the user clicks.

## Behavior

- The folders are the path's segments from the collection root down to the resource:
  `{{base_url}}/api/v1/users` gives `api › v1 › users`. Like today, the scheme and host
  (`https://host`) are never folders. Empty segments and `{{placeholder}}` segments are not folders
  either: `/users/{{user_id}}/posts` gives `users › posts`. (My call.)
- Each level reuses an existing folder of the same name (exact match, the first one in tree order)
  and creates the ones that are missing. (My call.)
- The resource folder itself (the **Folder name** field) is always new, like today. If one of that
  name is already there, it gets a free slug, the way `importFolder` does now.
- The selected item no longer matters. The action stays enabled as it is today.
- **Version folder** checked: the `v1` level holds the ID variable (declared there unless it
  already declares it), and the URLs read `{{ParentDir(n)}}`, where n counts the folders from the
  resource folder up to `v1`: `/api/v1/users` → `ParentDir(1)`, `/api/v1/admin/users` →
  `ParentDir(2)`. The create script keeps `folder.set` (the nearest folder that declares the name).
- **Version folder** unchecked: `v1` is a plain folder, the URL stays as typed and the variable is
  a collection variable, as today.
- After Create, the new resource folder is selected and its parents are expanded, as today.

## Approaches

1. **Full path from the root, reusing folders** (picked by the user).
2. Keep the selected folder and just stop the doubled `v1`. Smaller, but the tree still depends on
   where you click.

## Changes

- `mr_core` (`resource.h`): `GeneratedResource` holds the folder names from the root
  (`std::vector<std::string> parents`) and the index of the version folder among them, in place of
  `versionFolder`. `makeResource` computes `ParentDir(n)`.
- `mr_ui` (`resource_add.cpp`): `addResource` walks or creates the parents from its `parent`
  argument down, then adds the resource. The app always passes the root. (My call.)
- MCP `create_resource_folder`: its optional `parent` keeps working as the folder the path starts
  from (default: the root), so an agent gets the same tree as the app. (My call.)
- `CollectionTree::newResource` and `askNewResource` drop their folder argument.
- Manual (`03-collections-and-files.md`, New Resource): describe the full path, folder reuse and
  `ParentDir(n)`. Remove "the folder goes directly where you clicked".

## Non-goals

- No merging into an existing resource folder, and no fuzzy (case-insensitive) folder matching.
- The OpenAPI import's folder layout is left as it is.

## Tests

- core: parents and `ParentDir(n)` for `/api/v1/users`, `https://h/api/v1/admin/users`,
  `{{base_url}}/users/{{user_id}}/posts`, `/users` (no parents), unchecked version.
- ui: an existing `api › v1` is reused (no second `v1`), whatever folder is selected; missing
  levels are created; the variable goes on the existing `v1` unless it already declares it; a
  second run with the same path adds a second resource folder beside the first.

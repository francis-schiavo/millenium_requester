# New Resource: a REST folder from one path (short design)

Date: 2026-12-30. Status: approved 2026-12-30. Size: small change.

## Intent

REST frameworks (Ruby on Rails and others) give a resource five predictable routes. Typing them by
hand is slow. The user types one path and gets a folder with all five requests, wired together by
a script, ready to send. This comes in addition to the MCP server (`2026-12-29-mcp-server-design.md`),
which will offer the same generator as a tool.

## Goals / non-goals

- Goal: from `/api/v1/categories`, make folder `categories` with list, create, show, update, delete.
- Goal: create saves the new id; show, update and delete use it.
- Goal: a version segment (`v1`) becomes a `v1` folder and `{{ParentDir(1)}}` in the URLs, so
  Duplicate makes a working `v2`.
- Non-goal: other route shapes, templates or a choice of routes (the user deletes what they do not
  want). Non-goal: pluralising: the user types the path as it appears in the URL.
- Anti-goal: anything that touches a tracked file other than the new folder's files and the one
  declared variable.

## Approaches

- **A (picked): fixed generator in `mr_core` plus a dialog.** Small and testable; the MCP tool calls
  the same function.
- B: user-editable templates. Flexible (Django, Laravel), but needs a format, docs and
  untrusted-input checks. Possible later on top of A.
- C: leave it to the AI through MCP. Users without an agent get nothing.

## Design

**Generator** (`mr_core`, Qt-free): `makeResourceFolder(path, options) -> Folder` plus the variable
to declare. Pure; no I/O.

- Base name: the last path segment that is not a `{{placeholder}}`, lowercased, `-` and `.` turned
  into `_`, other characters dropped. `/api/v1/blog-posts` → `blog_posts`.
- Variable: `<base>:last_id` (`categories:last_id`), using the one-level namespace the variable
  name rule now allows (see "Variable names" below). Must pass `core::isValidVariableName`.
- Folder name: the last segment as typed (`categories`). Slug from the session as usual.
- Requests, in this order (paths are the typed path as-is, so `{{base_url}}/api/...` works and
  nested paths like `/users/{{users:last_id}}/posts` work too):

| Name | Method | URL | Body | Tests script |
|---|---|---|---|---|
| `list` | GET | `<path>` | none | 2xx |
| `create` | POST | `<path>` | JSON `{}` | 2xx; then `collection.set('<var>', String(res.json().<id field>))` |
| `show` | GET | `<path>/{{<var>}}` | none | 2xx |
| `update` | PATCH | `<path>/{{<var>}}` | JSON `{}` | 2xx |
| `delete` | DELETE | `<path>/{{<var>}}` | none | 2xx |

- The 2xx test is `test('status is 2xx', () => { expect(res.status).toBeGreaterThanOrEqual(200);
  expect(res.status).toBeLessThan(300); });` — not Rails' exact codes, so other frameworks pass.
  *(My call.)*
- The capture runs only on a 2xx; if the body is not JSON or has no id field, a failing test says
  so (`create returned no "id"`) and the variable is left as it was. *(My call.)*
- Delete does not unset the variable. *(My call: rerunning show after delete should give the
  server's 404, which is more useful than an unresolved `{{...}}`.)*

**Version folder.** When a path segment is a version (`v` then digits, `^v[0-9]+$`, the first
such segment), and the dialog's **Version folder** box is checked (on by default when one is
found):

- The requests go in `<version> › <resource>` (`v1 › categories`) under the folder right-clicked.
  An existing child folder with that exact name is reused, else it is created.
- In every URL that segment becomes `{{ParentDir(1)}}`:
  `/api/v1/categories` → `/api/{{ParentDir(1)}}/categories`. Segments between the version and the
  resource stay as typed.
- The variable keeps no version: `categories:last_id`, shared by `v1` and a duplicated `v2`.
  *(Maintainer's choice, option A: Duplicate the `v1` folder, rename the copy `v2`, and every URL
  follows with no edits. Separate ids per version come later with folder variables, see below.)*

Unchecked, or with no version segment, the folder is made directly under the item right-clicked and
the path is used as typed.

**Dialog** "New Resource…" (tree context menu on the collection and on folders, next to New Folder;
the folder is created under the item right-clicked):

```
 Resource path:  [ {{base_url}}/api/v1/categories      ]
 [x] Version folder: v1   (URL uses {{ParentDir(1)}})
 Folder name:    [ categories                          ]
 ID variable:    [ categories:last_id                  ]
 ID field:       [ id                                  ]
 Will create:  GET list · POST create · GET show · PATCH update · DELETE delete
                                             [ Create ]  [ Cancel ]
```

- Folder name, variable and id field fill in from the path and stay editable. Create is disabled
  with a one-line reason when the path is empty, the variable is not snake_case, or the id field is
  empty. *(My call: editable fields cover odd paths without guessing.)*
- The variable is declared as a collection variable with an empty stored value unless some scope
  already declares it, so it shows as a normal row, not an italic local-only one. *(My call.)*
- Saved through `CollectionSession` (slugs from `namesInUse`, atomic writes). No script runs.
- The new folder is selected and expanded in the tree.

**Later: folder variables** (agreed order: New Resource, then the MCP server, then a design of
its own). Folders get their own variables and a `folder` script store; New Resource then declares
`<base>:last_id` on the version folder instead of the collection, so `v1` and `v2` keep separate
ids.

**Variable names** (maintainer's decision, 2026-12-30; breaking older versions is accepted): a
name may carry one namespace: `^[a-z][a-z0-9_]*(:[a-z][a-z0-9_]*)?$`, so `categories:last_id` is
valid and `v1:categories:last_id` is not. One level is enough: folder variables will keep `v1` and
`v2` apart. This changes `core::isValidVariableName`, the rule text, autocomplete after `{{`, the
docs that quote the rule and `AGENTS.md`; it is the first task of the New Resource plan.

**MCP**: the MCP design gains a tool `create_resource_folder(path, parent, id_field?)` calling the
same generator.

**Docs and tests**: a section in manual chapter `03-collections-and-files.md`; unit tests for the
generator (base names, nested and placeholder paths, invalid variables, script text); a UI test of
the dialog creating the folder on disk.

## Left to the builder

- Dialog layout details and the exact refusal messages (quoted the same in the manual).

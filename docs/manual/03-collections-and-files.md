# Collections and files

A collection keeps related requests together, for example every call of one API. It is an ordinary
folder on your disk with one small, readable file per request, so you can back it up, put it in git
and share it with your team. This chapter shows how to create, organise and share one.

## Create or open a collection

- **File › New Collection...** asks for an empty folder (you can create one in the dialog), then a
  **Collection name:**.
- **File › Open Collection...** opens a folder that already holds a collection.
- **File › Recent Collections** lists the last 10 collections you opened. One that no longer
  exists is greyed out; **Forget Missing Collections** removes those from the list.
- **File › Close Collection** closes the current one (its files stay where they are).

Collections and tabs that were open when you quit come back the next time you start the app.

## Organise requests

![The Collections tree with the sample collection: folders and their requests, each with its method](images/collection-tree.png)

Right-click a collection, folder or request in the tree (or use the **Collection** menu):

| Command | What it does |
|---|---|
| **New Request...** | Adds a request in the selected folder. |
| **New Folder...** | Adds a folder. Folders can hold folders. |
| **New Resource...** | Adds a folder of five REST requests (list, create, show, update, delete) for a path such as `/api/v1/categories`; see [New Resource](#new-resource). |
| **Rename...** (`F2`) | Renames the item. |
| **Duplicate** | Makes a copy next to it; a folder is copied with everything in it. |
| **Move Up** (`Alt+Up`) / **Move Down** (`Alt+Down`) | Moves the folder or request one place up or down in its folder. |
| **Move to Folder...** | Moves it to the end of another folder (or of the collection) that you pick in the **Move to Folder** dialog. |
| **Delete...** (`Del`) | Deletes the item and its files, after asking. |
| **Properties...** | The settings of a folder or of the whole collection: its name, Auth, Options, Pre-request Script and Tests. |
| **Run Folder...** / **Run Collection...** | Sends every request in it; see [Run Folder and Run Collection](07-run-folder.md). |
| **Export…** | Writes it as an OpenAPI file; see [OpenAPI import and export](08-openapi.md). |

Click a request (or press Enter on it) to open it in a tab. A request that is already open just
gets its tab back.

### Reorder and move

Drag a folder or request between two rows to put it there (just below an open folder puts it
first inside that folder), or onto a folder (or the collection) to put it at the end of that
folder; a closed folder opens when you hold the drag over it. A line or a frame shows where it
goes; where it cannot go (into itself or a folder inside it) nothing is shown. Items move within
the same collection only. Open tabs follow the item. A moved item inherits from its new folder:
auth set to **Inherit**, options on **Use default**, and the folder's scripts. If its
new folder already has a file of that name, the item gets a new file name; the name shown in the
tree stays.

### New Resource

REST frameworks such as Ruby on Rails give each resource the same five routes. **New Resource...**
makes them from one path. Type the path as it appears in the URL, with its plural:
`{{base_url}}/api/v1/categories`. The dialog fills in the rest, and you can change each field:

| Field | Filled in as |
|---|---|
| **Resource path** | What you type. A query or fragment (`?`, `#`) is not allowed. |
| **Version folder** | Shown when a segment before the last one is `v` and digits (`v1`). Checked: see below. |
| **Folder name** | The last segment that is not a `{{placeholder}}`: `categories`. |
| **ID variable** | `<name>:last_id`, with `-` and `.` turned into `_`: `categories:last_id`, `blog_posts:last_id`. |
| **ID field** | `id`: the member of the create response that holds the new id. |

It makes a folder with these requests, in this order:

| Request | Method and URL |
|---|---|
| `list` | `GET <path>` |
| `create` | `POST <path>`, JSON body `{}` |
| `show` | `GET <path>/{{categories:last_id}}` |
| `update` | `PATCH <path>/{{categories:last_id}}`, JSON body `{}` |
| `delete` | `DELETE <path>/{{categories:last_id}}` |

Each request's tests check that the status is 2xx (any framework's codes pass). When `create`
gets a 2xx, its tests also save the response's id into the ID variable with
`collection.set('categories:last_id', ...)` (with a version folder: `folder.set(...)`, see below);
a body that is not JSON, or has no such member, fails that test and leaves the variable as it was.
Send `create`, then `show`, `update` and `delete` use the new id. Without a version folder the
variable is declared as a collection variable with no value, unless the collection or an
environment already declares it; when an environment does, the dialog says
`"categories:last_id" is declared by an environment, which wins over the collection; the requests use that one`.
Delete the requests you do not need.

The folders follow the path from the collection root, wherever you clicked: `/api/v1/categories`
makes `api › v1 › categories`. At each level an existing folder of the same name is used (the first
one the tree shows), and only the missing ones are made; the resource folder itself is always new
(run it twice and you get a second one beside the first). The scheme and host (also a host typed
without one, such as `localhost:8080`), empty segments, `{{placeholder}}` segments, route parameters
(`:id`, `{id}`), `.` and `..` are not folders: `{{base_url}}/users/{{users:last_id}}/posts` makes
`users › posts`. A `v1 › categories` made at the top by an older version is not found by
`/api/v1/...`; move it into an `api` folder to have it reused.

With **Version folder** checked, every URL reads the version from the folder name:
`/api/{{ParentDir(1)}}/categories`, where the number counts the folders from the resource folder
up to `v1` (`/api/v1/admin/categories` gives `{{ParentDir(2)}}`). The ID variable is then a
[folder variable](04-variables-and-environments.md#folder-variables) of `v1` (declared there unless
`v1` already declares it), which wins over any environment, so the environment note is not shown.
Duplicate `v1`, rename the copy `v2`, and its requests call `/api/v2/categories` with no other edit
and keep their own id. Unchecked, `v1` is a plain folder and the path stays as typed.

**Create** stays disabled while the dialog shows one of these:

- `Type the resource path, for example /api/v1/categories`
- `The path must not have a query or fragment`
- `The path needs a resource name, for example /categories`
- `Type a folder name`
- `Variable name "<name>" is not snake_case`
- `Type the ID field, for example id`

## Folders share settings

Auth, options, scripts and variables set on a folder (or on the collection) apply to every request
below it (folder variables: see [Folder variables](04-variables-and-environments.md#folder-variables)).
A request whose Auth is **Inherit** uses the nearest folder's auth, and an option with **Use
default** ticked takes the folder's or collection's value. Scripts run collection first, then each
folder from the outside in, then the request.

## Saving is automatic

There is no Save command. Every edit is saved by itself half a second after you stop typing, and
at once when you close a tab or a collection or quit, and when you log out or shut down. If a
collection cannot be saved when you quit, a box says `Could not save <collection name>: <error>`:
**Cancel** keeps the window open, **Quit Anyway** quits without those edits. When you log out or
shut down, Cancel cancels the logout. On Linux the desktop may also ask the app to save while it
goes on running (a session checkpoint), and it does not say which of the two it is, so there the
box offers **Continue Without Saving** instead of Quit Anyway and adds `If you are logging out,
the app quits without these edits.` At a logout, Continue Without Saving logs out without those
edits; otherwise the app goes on and asks again when you quit. If another program
changes the files (an editor, `git pull`), the app picks up the change; open tabs you have not
edited show the new version. A file the app may not read cannot be watched: the status bar says
`Cannot watch <file>; changes made outside the app may be missed`. When the system's limit on
watched files is reached, it says `Too many files to watch; changes made outside the app may be
missed` (on Linux, raise `fs.inotify.max_user_watches`).

The app is careful with your files: it never deletes or overwrites a file it did not write, and a
file it cannot read is kept as it is and named in a warning.

## What is in the folder

A small collection looks like this:

```text
my-collection/
  collection.yaml          the collection
  .gitignore               keeps *.local.yaml out of git
  create-pet.request.yaml  one request
  create-pet.test.js       its tests, if it has any
  pets/                    a folder
    folder.yaml
    list-pets.request.yaml
  environments/
    dev.yaml               an environment
```

Every key of every file is described in [File format](../file-format.md).

## Share it with git

Commit the collection folder. Values that belong to you alone (current values, secrets and OAuth
tokens) live in files ending in `.local.yaml`, and the `.gitignore` the app creates keeps them out
of git. If the collection already has a `.gitignore` that does not exclude them, the app warns
you; add the line `*.local.yaml` to it. See
[Scripts and .gitignore](../file-format.md#scripts-and-gitignore).

Scripts never run when you open a collection, so opening one you received is safe. Read its
scripts before you send its requests: a script can change where a request goes.

## Share it as a zip

To send a collection to someone without git, export it as a zip:

1. Choose **File › Export…**, **Export…** on the toolbar, or right-click the collection or a
   folder in the tree and choose **Export…**.
2. Pick the **Format:** `Collection (zip)` and press **Export…**.
3. Choose where to save. The file name starts as `<slug>.zip`, so the collection "Pets API"
   gives `pets-api.zip`. You are asked before an existing file is replaced.

Unzipping it gives one folder; open it with **File › Open Collection...**. What you have not saved
yet is included.

The zip leaves out what belongs to you alone:

- no `.local.yaml` file, so no current values, secret values or OAuth tokens;
- what you typed in an auth field is emptied: the password, bearer token, API key value, OAuth
  2.0 client secret and client key passphrase;
- the value of an `Authorization`, `Proxy-Authorization` or `Cookie` header is emptied.
- a password in a URL or proxy URL is removed: `https://alice:secret@example.com` becomes
  `https://alice@example.com`.

A value made only of variables, such as `{{api_token}}` or `Bearer {{api_token}}`, is kept: the
person who opens the zip fills in their own values. A zip of one folder keeps that folder's
variables (and those of the folders inside it), but not the variables of the folders above it. User names and client IDs are kept.

The zip holds only the files the app writes for the collection, so a README or other file you
added to the folder is not in it. Exporting a folder makes a collection named after the folder,
with the collection's variables, environments, auth and settings, and that folder in it.

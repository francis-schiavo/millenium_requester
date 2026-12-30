# Variables and environments

A variable is a named value you write once and use everywhere: put `{{base_url}}` in your URLs and
change the server in one place. An environment is a set of values for one place your API runs,
for example `dev` and `production`: switch the environment and every request follows. This chapter
shows how to create variables, use them and keep secrets out of git.

## Use a variable

Type `{{name}}` in the URL, a param, a header, the body or an auth field, for example
`{{base_url}}/pets/{{pet_id}}`. When you send, each placeholder is replaced by its value.

The app colours placeholders as you type, by where the value comes from (see
[Placeholder colours](#placeholder-colours)); a name with no value is red and underlined. Hold the
mouse over one to see its value and where it comes from. A request that still has a name with no
value is not sent (`Unresolved variable: pet_id`).

## Placeholder colours

Each kind of placeholder has its own colour. The colours come from the skin (a skin can change them
with its `"variables"` entry, see [Skins](../skins.md)); these are the ones of the light skins
(Windows 2000 and Modern Light), the dark and high-contrast skins use brighter ones:

| Placeholder | Example | Light skins |
|---|---|---|
| A global | `{{user_name}}` | purple `#6a2fa8` |
| A collection variable | `{{base_path}}` | blue `#0a4f9c` |
| An environment variable | `{{base_url}}` | green `#17702f` |
| A value no scope declares (for example set by a script) | `{{last_id}}` | brown `#8a4b00` |
| A function | `{{Uuidv4}}` | magenta `#a3216f` |
| No value, or a function that cannot work | `{{missing}}`, `{{Foo}}` | red `#b0151d`, underlined |

The tooltip always names the scope in words too, so you never have to tell colours apart.

## Pick a variable from the list

Typing `{{` opens a list of every variable you can use here, with its scope and its value. Keep
typing to narrow it down, then press Enter or Tab to insert the name (the closing `}}` is added for
you). Up and Down move in the list and Esc closes it.

- `Ctrl+Space` inside an unfinished `{{` opens the list too, for example after you closed it.
- Text typed through an input method (IME) or pasted never opens the list; press `Ctrl+Space`
  then.
- On macOS, `Ctrl+Space` is often taken by the system's input-source switch. Change that shortcut
  in the system settings if you want to use it here.
- A secret is shown as `••••••`, and a secret with no value on this machine as
  `no value on this machine`. In a password field every value shows as `••••••`.
- With no variables at all, the list says `No variables defined — add some in Environments`.
- The [functions](#functions) come after the variables, with `Function` as their scope and what
  they give as their value. Typing a capital letter (`{{Ti`) lists only functions. Accepting one
  that takes an argument inserts `Timestamp(` with the cursor after `(`; type the argument and
  `)}}` yourself. `Uuidv4` gets its closing `}}` like a variable.

## Functions

A function gives a value computed when you send: a new id, the current time, the name of a folder.
Use it wherever a variable works (URL, params, headers, body and auth fields, except OAuth 2.0
fields), for example `{{base_url}}/orders/{{Uuidv4}}`.

- Function names are PascalCase: they start with a capital letter (`Uuidv4`, `Timestamp`), so they
  never clash with a variable, whose name is snake_case.
- A dot separates namespaces (`Name.Sub`); no function uses one yet.
- Arguments go in brackets: strings in double quotes (`"iso"`, with `\"` and `\\` as the only
  escapes), numbers plain (`2`). Spaces around arguments and commas are fine. `{{Uuidv4}}` and
  `{{Uuidv4()}}` are the same call.
- A call is at most 1024 bytes between the braces and has at most 8 arguments; a string argument
  is at most 256 bytes and a number at most 9 digits. Anything longer is
  `Not a valid function call`.

| Function | Gives | Example |
|---|---|---|
| `Uuidv4` | A random UUID (version 4), lower-case. A new value at every use, also twice in one request. | `{{Uuidv4}}` → `3f2b8c1e-9d4a-4e7b-a1c2-5d6e7f8a9b0c` |
| `ParentDir(n)` | The name of the folder `n` levels above the request, as the tree shows it: `0` is the folder holding the request, `1` the one above, and so on. At the top the folder is the collection itself, so you get the collection name. | `{{ParentDir(0)}}` → `Orders` |
| `Timestamp(format)` | The current time in `format` (below); without an argument, `"unix"`. | `{{Timestamp("iso")}}` → `2026-12-24T15:04:05Z` |

The `Timestamp` formats (UTC unless noted):

| Format | Example |
|---|---|
| `"http_date"` | `Thu, 24 Dec 2026 15:04:05 GMT` (English names, whatever your language) |
| `"iso"` | `2026-12-24T15:04:05Z` |
| `"iso_ms"` | `2026-12-24T15:04:05.123Z` |
| `"iso_local"` | `2026-12-24T16:04:05+01:00` (your local time and offset; `+00:00` in UTC, never `Z`) |
| `"date"` | `2026-12-24` |
| `"unix"` | `1798124645` (seconds) |
| `"unix_ms"` | `1798124645123` (milliseconds) |

Every `Timestamp` of one send uses the same instant, so two headers always agree; in a folder run
each request gets its own.

A function that cannot work is red and underlined, and its tooltip says why, for example
`Unknown function Foo`, `Not a valid function call` or
`Unknown Timestamp format "x"; use http_date, iso, iso_ms, iso_local, date, unix or unix_ms`.
Send then stops with `Function {{<text>}}: <reason>`, plus ` (and <k> more)` when more than one
fails, for example `Function {{Timestamp("x")}}: Unknown Timestamp format "x"; use http_date, iso,
iso_ms, iso_local, date, unix or unix_ms`. Whether a `ParentDir` goes too high depends on where
the request is, so the editor does not mark it; Send stops with
`Function {{ParentDir(3)}}: ParentDir(3) is above the collection`, or with the reason
`ParentDir needs a request in a collection` in a tab that is not in a collection.

- **Copy as curl** keeps functions as typed (`{{Uuidv4}}` stays in the command) and never refuses
  because of them; variables are still filled in.
- **OAuth 2.0 fields** do not take functions: there a function is red and underlined, and its
  tooltip is the refusal. Send stops with `OAuth 2.0 fields cannot use functions: {{<text>}}` for
  one in the fields it uses (Token URL, Client ID, Client Secret, Scope and, for Authorization
  Code, Auth URL); for Authorization Code, **Get New Access Token** also stops for one in the
  Callback URL.
- **Scripts** can call the same functions: `Uuidv4()`, `ParentDir(1)`, `Timestamp("iso")`; wrong
  use throws an `Error` with the same reason. See the [Scripting API](../scripting-api.md).
- **History** keeps the request as you typed it, functions included.

## Create variables

Choose **Environment › Manage Environments…** (`Ctrl+E`); it needs an open collection. The
**Environments** dialog lists your environments and, at the top, **Collection variables**
(variables that are the same in every environment). On the left, **New…**, **Rename…**,
**Duplicate** and **Delete** manage environments; on the right, the table has these columns:

| Column | Meaning |
|---|---|
| **Name** | The variable's name. |
| **Stored value** | The value saved in the collection and shared through git. |
| **Current value** | Your own value on this machine. It wins over the stored value and is never shared. |
| **Secret** | Ticked for passwords, tokens and keys: the value is masked and is only ever stored on this machine. |

Press **Apply** or **OK** to save. **Show values** reveals masked values while the dialog is open.

**Environment › Globals…** holds variables for every collection, such as your user name.

### Folder variables

A folder can have its own variables: right-click it, choose **Properties…** and open the
**Variables** tab (same columns as above). They apply to every request below the folder and win
over the environment, so `v1` and `v2` folders can each keep their own `categories:last_id`. The
stored values go in the folder's `folder.yaml`, the current values in `folder.local.yaml`. A
script sets them with `folder.set(...)` (see the [Scripting API](../scripting-api.md)). The
collection's Properties has no Variables tab: collection variables are in **Manage
Environments**. A secret folder variable with no value on this machine stops Send with
`Secret variable "<name>" has no value on this machine; set its current value in the folder's
Properties › Variables`.

## Names are snake_case

Variable names use lowercase letters, digits and `_`, and start with a letter: `base_url`,
`api_key`, `user_id_2`. A name may have one namespace before a colon, to group related values:
`categories:last_id`, `tags:last_id` (not `v1:categories:last_id`). Any other name (`baseUrl`,
`API-KEY`) is refused. The dialog says
`Variable "baseUrl": Use snake_case: lowercase letters, digits and _, starting with a letter, with at most one namespace before a colon (categories:last_id)`,
a script gets `Error: Variable name "baseUrl" is not snake_case`, and a collection whose files
contain such a name is not opened until you fix it by hand.

## Switch environments

Pick one in the **Environment:** list on the toolbar or in the **Environment** menu.
`No environment` uses only the collection variables and the globals. The status bar shows the
active one (`Env: dev`). Each collection remembers its own active environment on this machine;
switching never changes a file of the collection.

## Which value wins

When the same name is defined in several places, the first of these that has it wins:

1. script-local values (`vars` in a script; see the [Scripting tutorial](06-scripting-tutorial.md)),
2. the variables of the folders that hold the request, the nearest folder first,
3. the active environment,
4. the collection variables,
5. the globals.

Within one variable, the current value beats the stored value, even when the current value is
empty (`""`). A secret with no value on this machine is skipped, so a lower place that has a
usable value is used (the exact rule is in
[Variables and environments](../file-format.md#variables-and-environments)).

## Keep secrets out of git

Stored values are written to `collection.yaml`, `folder.yaml` and `environments/<slug>.yaml` (for
example `environments/dev.yaml`), which you commit. Current values and secret values are written
only to files ending in `.local.yaml` (`collection.local.yaml`, `folder.local.yaml`,
`environments/dev.local.yaml`), which the
collection's `.gitignore` keeps out of git. Typing a current value, sending and switching
environments never change a tracked file.

So put passwords and tokens in **secret** variables and use them as `{{api_token}}` in the Auth tab.
Someone who clones the collection types their own value once. Until they do, Send stops with
`Secret variable "api_token" has no value on this machine; set its current value in Environment › Manage Environments`.

A value that a script sets but no environment declares is shown in the dialog as an italic row;
right-click it and choose **Declare** to turn it into a real variable.

The file layout is in [Variables and environments](../file-format.md#variables-and-environments).

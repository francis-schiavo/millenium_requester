# File format

A collection is a folder you can commit to git and edit by hand. All files are UTF-8 with `\n`
line endings and are written atomically (temp file, then rename).
Files are only rewritten when their content changes; your comments and formatting are kept until
then.

```
my-collection/
  collection.yaml          the collection (required)
  .gitignore               contains *.local.yaml (created with new collections, or before the
                           first local file is written if the collection has none)
  collection.local.yaml    optional, local only: current values of the collection variables
  tokens.local.yaml        optional, local only: OAuth 2.0 tokens (see "Token store")
  environments/            optional: one file per environment
    dev.yaml               environment "dev" (tracked)
    dev.local.yaml         its current values (local only)
  create-pet.request.yaml  one request
  create-pet.pre.js        optional pre-request script (plain text)
  create-pet.test.js       optional test script (plain text)
  _collection.pre.js       optional pre-request script of the whole collection
  _collection.test.js      optional test script of the whole collection
  pets/                    a folder
    folder.yaml            the folder (required for it to count as a folder)
    folder.local.yaml      optional, local only: current values of the folder variables
    list-pets.request.yaml
```

The part before `.request.yaml` is the request's *slug*; a folder's slug is its directory name.
Slugs the app creates are lower-case ASCII letters, digits and single dashes, and never reuse a
name already in use in that folder (any file or directory, compared ignoring ASCII case). Files
and directories you name by hand keep their name as their slug.

## collection.yaml

| Key | Meaning | Default |
|---|---|---|
| `version` | Format version. Written first, always `1`. A higher number is refused: the collection is not opened and its files are never rewritten. | `1` |
| `name` | Display name. | empty |
| `auth` | Authentication for requests that inherit all the way up; see [Auth](#auth). Omitted when `none`. | `none` |
| `defaults` | Option defaults for the whole collection; see [Options](#options). Omitted when nothing is set. | all unset |
| `variables` | Collection variables: a list of `{name, value, secret}`; see [Variables](#variables-and-environments). Omitted when empty. | none |
| `order` | Slugs of the top-level folders and requests, in display order. Unlisted items follow, sorted by name, folders first. Omitted when empty. | none |

```yaml
version: 1
name: Pet store
order:
  - pets
  - create-pet
```

## folder.yaml

| Key | Meaning | Default |
|---|---|---|
| `name` | Display name. | the directory name |
| `auth` | Authentication for the requests below that inherit; see [Auth](#auth). Omitted when `inherit`. | `inherit` |
| `defaults` | Option defaults for the requests below; see [Options](#options). | all unset |
| `variables` | Folder variables, the same `{name, value, secret}` list as the collection's. They apply to every request below the folder and win over the environment; see [Variables and environments](#variables-and-environments). Omitted when empty. | none |
| `order` | Child slugs in display order, as in `collection.yaml`. Omitted when empty. | none |

```yaml
name: Pets
variables:
  - name: pets:last_id
    value: ""
order:
  - list-pets
```

The current values of a folder's variables (and the values a script set with `folder.set` that the
folder does not declare) live in `folder.local.yaml` next to it, in the same `version`/`values`
shape as `collection.local.yaml`. Renaming or moving the folder moves the file with its directory;
deleting the folder deletes it.

## *.request.yaml

| Key | Meaning | Default |
|---|---|---|
| `name` | Display name. | the slug |
| `method` | HTTP method. | `GET` |
| `url` | URL; may contain `{{variables}}`. | empty |
| `headers` | List of `{name, value, enabled}`. `enabled` is written always and defaults to `true` when absent. Omitted when there are no headers. | none |
| `body` | `{kind, contentType, file, text, fields}`. `kind` is `none`, `json`, `raw`, `form`, `multipart` or `file` (anything else is an error). `contentType`, `file`, `text` and `fields` are omitted when empty. The whole key is omitted for an empty `none` body. | no body |
| `auth` | See [Auth](#auth). Omitted when `inherit`. | `inherit` |
| `options` | See [Options](#options). Omitted when nothing is set. | all unset |

Keys are written in the order shown. Unknown keys are ignored when reading. Text containing a
newline is written as a literal block scalar: `|` when it ends in exactly one newline, `|-` when it
ends in none, `|+` for two or more, with an indentation indicator (`|2-`) when the first line starts
with a space. Text that a block cannot hold exactly (carriage returns, other control characters, a
byte-order mark) is written double-quoted with escapes. Single-line text is plain unless that would
change its meaning (empty, `true`, `null`, numbers, leading `-`, `{`, `#`, `: `, edge spaces, ...),
in which case it is double-quoted. Either way text round-trips byte for byte, and you may use any
valid YAML form when editing by hand. The characters NEL (U+0085), line separator (U+2028) and
paragraph separator (U+2029), which some YAML tools read as line breaks, are written as `\u0085`,
`\u2028` and `\u2029` in a double-quoted scalar. Each byte that is not part of valid UTF-8 is
written as one U+FFFD (text typed in the app is always valid UTF-8).

The words `y`, `n`, `yes`, `no`, `on` and `off` (in any case) are written double-quoted, like
`true` and `false`. The app's YAML reader (YAML 1.2) would read them as text, but YAML 1.1 tools
read them as booleans, so the quotes keep the files safe for those tools. Hand-written files may
leave them plain.

```yaml
name: Create pet
method: POST
url: "{{base_url}}/pets"
headers:
  - name: Accept
    value: application/json
    enabled: true
  - name: X-Debug
    value: "1"
    enabled: false
body:
  kind: json
  contentType: application/json
  text: |-
    {
      "name": "Rex"
    }
```

A file with a syntax error or a field of the wrong type (for example `headers: 5`) is reported as
`line N: message` or `headers: expected a list`; the app skips it and never overwrites or deletes
it.

### Body fields and files

Keys of a body kind other than `kind` (for example `text:` next to `kind: form`) are ignored when
reading and dropped the next time the file is rewritten, like auth keys of another kind.

`body.fields` (for `form` and `multipart`) is a list of `{name, value, enabled, contentType}`.
`enabled` is written always and defaults to `true`; `contentType` is only used by multipart parts
and is omitted when empty. A multipart part that sends a file has `file: <path>` instead of
`value`. For the `file` kind, `body.file` is the path of the file sent as the body.

File paths (`file`, `clientCert`, `clientKey`) are relative to the collection folder when the file
is inside it, otherwise absolute. They are always written with `/` separators; `\` is accepted when
reading and rewritten as `/` the next time the file is saved.

```yaml
body:
  kind: multipart
  fields:
    - name: title
      value: Rex
      enabled: true
    - name: photo
      file: images/rex.png
      enabled: true
      contentType: image/png
```

### Auth

`auth` is `{kind, ...}` with `kind` one of `inherit`, `none`, `basic`, `bearer`, `apikey`,
`oauth2`:

| Kind | Keys |
|---|---|
| `inherit` | none: use the nearest folder's auth, else the collection's (nothing set means no auth) |
| `none` | none: no authentication, whatever the folders say |
| `basic` | `username`, `password` |
| `bearer` | `token` |
| `apikey` | `key` (the name), `value`, `in` (`header` or `query`, default `header`) |
| `oauth2` | `grant`, `authUrl`, `tokenUrl`, `clientId`, `clientSecret`, `scope`, `callbackUrl`, `clientAuth`; see [OAuth 2.0](#oauth-20) |

Requests and folders default to `inherit`, the collection to `none`; the default is not written.
Values may contain `{{variables}}`, defined in an environment, the collection or the globals (see
[Variables and environments](#variables-and-environments)); one with no value stops Send with
"Unresolved variable". Only the keys of the chosen kind are kept: keys of other kinds
(for example a `token` next to `kind: basic`) are ignored when reading and **dropped the next time
the file is rewritten**.

A request with auth and options, all keys shown:

```yaml
name: Create pet
method: POST
url: '{{base_url}}/pets'
auth:
  kind: apikey
  key: X-Api-Key
  value: '{{api_key}}'
  in: header
options:
  followRedirects: false
  timeoutMs: 10000
  verifyTls: true
  clientCert: certs/client.pem
  clientKey: certs/client.key
  clientKeyPassphrase: '{{key_passphrase}}'
  proxy: manual
  proxyUrl: http://127.0.0.1:8080
```

A folder (`folder.yaml`) or the collection (`collection.yaml`) carries the same two shapes as
`auth:` and `defaults:`:

```yaml
name: Pets
auth:
  kind: bearer
  token: '{{token}}'
defaults:
  timeoutMs: 5000
  verifyTls: false
```

**Secrets in auth fields are stored exactly as typed**, in the file that is committed to git. Put
`{{variables}}` in `password`, `token`, `value`, `clientSecret` and `clientKeyPassphrase` and keep
the real values out of the collection: define each as a **secret variable** (Environment › Manage
Environments, tick Secret). A secret has no stored value; its value is typed once per machine and
lives only in `*.local.yaml`, which git ignores. A fresh clone therefore sends nothing until each
secret is set:
`Secret variable "token" has no value on this machine; set its current value in Environment ›
Manage Environments`.

`in` is read only when `kind: apikey`; a stray `in:` next to another kind is ignored (and dropped
the next time the file is rewritten).

#### OAuth 2.0

`kind: oauth2` gets an access token from the token endpoint and sends it as
`Authorization: Bearer <token>`. Its keys (none is written when it has its default):

| Key | Meaning | Default (not written) |
|---|---|---|
| `grant` | `client_credentials` or `authorization_code` | `client_credentials` |
| `authUrl` | Authorization endpoint (Authorization Code only) | empty |
| `tokenUrl` | Token endpoint | empty |
| `clientId` | Client ID | empty |
| `clientSecret` | Client secret; empty means a public client | empty |
| `scope` | Space-separated scopes, sent as typed; empty sends no `scope` | empty |
| `callbackUrl` | Redirect URI (Authorization Code only); empty means `http://127.0.0.1:<random port>/callback` | empty |
| `clientAuth` | `basic` (HTTP Basic header) or `body` (`client_id`/`client_secret` form fields) | `basic` |

Every value may hold `{{variables}}`. An unknown `grant` or `clientAuth` refuses the file, like an
unknown `kind`; these keys are read only when `kind: oauth2`.

```yaml
auth:
  kind: oauth2
  grant: authorization_code
  authUrl: https://id.example.com/authorize
  tokenUrl: https://id.example.com/token
  clientId: '{{client_id}}'
  clientSecret: '{{client_secret}}'
  scope: openid profile
  callbackUrl: http://127.0.0.1:8765/callback
  clientAuth: body
```

As with the other credentials, put the client secret in a **secret variable**
(`clientSecret: '{{client_secret}}'`) so its value stays out of the collection. Tokens are never
written to `collection.yaml`, `folder.yaml` or a request file.

#### Token store

The app keeps the OAuth 2.0 tokens it fetches in `tokens.local.yaml` at the collection root, one
entry per owner (the collection, a folder or a request) and environment:

```yaml
tokens:
  - owner: ""              # "" = the collection; else the item path, e.g. pets or pets/list-pets
    environment: dev       # "" = no environment active
    grant: client_credentials
    tokenUrl: https://auth.example.com/token   # resolved values the token was fetched with
    authUrl: https://id.example.com/authorize  # only when not empty
    clientId: my-app
    scope: read write
    accessToken: eyJ...
    refreshToken: ...      # omitted when none
    expiresAt: 2026-12-23T18:04:00Z            # UTC; omitted when the server sent no expiry
```

- The client secret is never stored here.
- Like the other `*.local.yaml` files it is kept out of git by the `.gitignore` (created before the
  first local file when the collection has none; the same warning when an existing one does not
  cover it). It is created only when the first token is saved; clearing the last token leaves
  `tokens: []`, the file is never deleted.
- Every save re-reads the file and changes only its own entry (same owner and environment), so two
  windows can share it; other entries are kept as read, also those of folders, requests or
  environments that no longer exist. The file is written only when its meaning changes.
- A file that cannot be parsed (a malformed `expiresAt` included) is reported and never overwritten,
  also when it breaks between the save's read and its write (`Not saved: tokens.local.yaml could
  not be read on disk`); tokens then live in memory for the session. The other local files follow
  the same rule.
- It is not a request or an environment: loading ignores it and it reserves no name.
- Renaming or moving a folder or request changes its owner path, so its token is not found and a new
  one is needed.

### Options

`options` in a request and `defaults` in `folder.yaml` / `collection.yaml` share one shape; every
key is optional and an unset key inherits (request, then folders from the nearest up, then the
collection, then the app's own default):

| Key | Meaning |
|---|---|
| `followRedirects` | `true` or `false` |
| `timeoutMs` | whole number of milliseconds |
| `verifyTls` | `true` or `false` |
| `clientCert`, `clientKey` | paths of the client certificate and its private key |
| `clientKeyPassphrase` | passphrase of the key (stored as typed, see above) |
| `proxy` | `system`, `none` or `manual` |
| `proxyUrl` | proxy URL for `manual` |

`proxyUrl` is kept in every proxy mode, so switching back to `manual` restores it; only `manual`
uses it.

## Variables and environments

A variable is `{name, value, secret}`. `value` (its *stored* value, tracked by git) is omitted when
empty; `secret: true` is omitted when false. A secret variable has **no stored value**: a `value:`
on one is ignored when read (reported once in the load warnings: `<file>: secret variable "<name>"
has a value in a tracked file; it was ignored`) and dropped the next time the file is rewritten.

A variable name is snake_case: lowercase letters, digits and `_`, starting with a letter, with at
most one namespace before a colon (`base_url`, `categories:last_id`;
`^[a-z][a-z0-9_]*(:[a-z][a-z0-9_]*)?$`). This holds for every name in `collection.yaml`, `environments/<slug>.yaml`,
the local files (`collection.local.yaml`, `environments/<slug>.local.yaml`, including values of
undeclared names and local files of environments that no longer exist) and `globals.yaml`. A
collection with a name that breaks the rule is not opened, and its files are never written, deleted
or rewritten; the error names each bad name once per file, files relative to the collection folder:

```text
Variable names must be snake_case (lowercase letters, digits and _, starting with a letter; one namespace before a colon is allowed): baseUrl (collection.yaml), apiKey (environments/dev.yaml)
```

The files are listed in this order: `collection.yaml`, `collection.local.yaml`, then each
environment by slug (its `.yaml` before its `.local.yaml`). Globals with such a name are not loaded
(the app starts with no globals and shows the same message, naming `globals.yaml`), and
`globals.yaml` is never written over until it is fixed by hand. There is no automatic renaming.

```yaml
version: 1
name: Production
variables:
  - name: base_url
    value: https://api.example.com
  - name: token
    secret: true
```

`environments/<slug>.yaml` holds `version`, `name` (default: the slug) and `variables`. Every
`environments/*.yaml` is an environment except `folder.yaml`, `*.request.yaml` and `*.local.yaml`;
the slug is the file name without `.yaml`. They are listed sorted by name, ignoring ASCII case. A
directory `environments` that contains a `folder.yaml` is an ordinary folder of requests, as before.
The name `environments` is reserved: new folders never take it.

Names are looked up in this order, first match wins: script-local (`vars` in scripts; never stored),
the folders that hold the request (the nearest first), the active environment, the collection, the
globals. Within a variable the current value wins over
the stored one, and an empty current value (`""`) still wins. A secret that has no current value on
this machine does not stop the lookup: the next scope down that has a usable (non-secret) value
provides it, and Send is refused only when no scope does.

Current values live only in local files, which `.gitignore` keeps out of git:
`collection.local.yaml` (for the collection variables), `<folder>/folder.local.yaml` (for the
variables of that folder) and `environments/<slug>.local.yaml`:

```yaml
version: 1
values:
  base_url: http://localhost:8080
  token: s3cret
```

`values` is a map from variable name to current value, written sorted by name; `""` is a value. A
current value wins over the stored one. A value whose name no variable declares (a *local-only*
value, for example one a script set) is kept and resolves like any other; the environment editor
shows it as an italic row with Declare. Local files of environments that no longer exist are kept as
they are. Scripts (`env.set`, `collection.set`, `globals.set`) write current values here, never to a
tracked file. Typing a current value, switching environments or sending never changes a tracked
file. Global variables are not in a collection: they live in the app's configuration directory
(`globals.yaml`: `version`, `variables`, `values`). Files that cannot be parsed are reported, never
overwritten, and the other environments keep working.

## Scripts and .gitignore

`<slug>.pre.js` and `<slug>.test.js` hold the scripts as plain text next to the request file; they
are not part of the YAML. A folder's own scripts are `_folder.pre.js` and `_folder.test.js` in its
directory; the collection's are `_collection.pre.js` and `_collection.test.js` next to
`collection.yaml`. They run for every request below (collection first, then folders outermost
first). The app never creates a request or folder named `_folder` or `_collection`; a hand-made
request with that name keeps its `.request.yaml`, but those `.js` files are the folder's or
collection's, not the request's. `*.local.yaml` files (machine-specific values) are kept out of git
by the `.gitignore` the app creates with a new collection. A collection without a `.gitignore` gets
one (`*.local.yaml`) just before the app writes its first local file. An existing `.gitignore` is
never edited: if none of its lines covers `*.local.yaml` (the pattern, `**/*.local.yaml`, or the
exact path of the file), or a later `!` line undoes the cover, the app warns once per session that
current and secret values may be committed.

## How the app treats your files

- Loading skips an environment file or local file that cannot be parsed in the same way (named in a
  warning, never overwritten by a save).
- Loading skips a request file or `folder.yaml` that cannot be parsed (a bad `folder.yaml` skips the
  whole folder), a request whose `.pre.js` / `.test.js` exists but cannot be read, and a request
  whose slug equals a sibling folder's (ignoring ASCII case; "name clash with folder"); each is
  named in a warning. Sub-directories without `folder.yaml` and symbolic links are ignored.
  The script warnings follow one pattern: `Skipped <x.request.yaml>: could not read <x.pre.js>;
  the request is not loaded and its files are kept`, `Skipped <x.request.yaml>: <x.pre.js> is a
  symbolic link (not followed); the request is not loaded and its files are kept`, and for a
  folder `Skipped <folder/_folder.pre.js>: could not read it; the folder loads without it and the
  file is kept`.
- Saving the collection never writes `*.local.yaml`; current values are saved on their own, only
  when they changed, and an empty local file is never created.
- Saving writes only files whose content changed and never overwrites or deletes a file it could
  not read or parse (including a `collection.yaml` of a newer version, which fails the whole save).
  Such files are reported and the rest is still saved. It never deletes files it does not know,
  nor request files removed from the model, and it never creates a missing collection folder.
  It never writes `folder.yaml` into an existing, non-empty directory that has none.
  Two names that differ only in ASCII case in one folder (`Health` and `health`) are refused.
- Deleting is an explicit action and removes only what loading takes in. A request removes its
  `<slug>.request.yaml`, `.pre.js`, `.test.js`. A folder (whose `folder.yaml` must parse) removes
  its `folder.yaml`, its `_folder.pre.js` / `_folder.test.js`, the requests it loads with their
  scripts, and sub-folders under the same rule, then each directory that is empty. Everything else
  stays and is reported: files that do not parse, scripts without a readable request ("stray"
  scripts), notes, `*.local.yaml`, plain directories, sub-folders whose `folder.yaml` does not
  parse.
- Renaming a folder renames its directory, so everything in it moves along; renaming a request
  writes it under the new slug with its scripts, then deletes the old files.
- An empty script deletes its `.pre.js` / `.test.js`, but only for a request whose file existed
  before the save (a script next to a new request is yours); the same holds for a folder whose
  `folder.yaml` existed (the collection always counts as existing). A folder or collection script
  that cannot be read is reported when loading, kept as it is, and never overwritten. Script files
  are read and written byte for byte.
- A save keeps the permissions of the file it replaces.
- The app never writes through a symbolic link. A linked file whose content is unchanged is left
  alone, but a save that would change it fails with `Refusing to write through a symbolic link:
  <path>`. To save changes to such a file (for example a linked `collection.yaml`), replace the link
  with a copy of the file it points to.

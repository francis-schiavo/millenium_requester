# OpenAPI import and export

File › Import OpenAPI… reads an OpenAPI 3.0 or 3.1 file (YAML or JSON) into a collection. Export…
(File menu, toolbar, and the right-click menu of a collection or folder) writes a collection or one
folder as an OpenAPI 3.1 document. Swagger 2.0 is refused ("Swagger 2.0 is not supported; convert
the file to OpenAPI 3 first"); so is any other version ("OpenAPI X is not supported (only 3.0 and
3.1)"). There is no URL import. Nothing here sends a request or runs a script.

## Import wizard

Three pages: **Source** (choose the file; it is read off the UI thread), **Preview** (title,
version and counts of requests and folders, and the warnings), **Destination**:

- **New collection in:** a folder that does not exist or is empty. The app never writes into a
  folder that has other content.
- **Into the open collection:** adds the spec's folders and requests in one save. A variable that
  the collection already has keeps its value, and a name an environment declares takes the
  environment's value (the wizard lists both: `Kept the collection's value for: <names>.` and
  `The environment's value is used for: <names>.`). Every auth variable of the spec (a credential
  such as `bearer_token`, `password` or `api_key…`, and any other name its auth uses, such as
  `username`) whose name the collection already uses anywhere (its variables, an environment, a
  current value) is renamed with the first free `_<n>` suffix (`bearer_token_2`; importing the same
  spec again gives `_3`) and the imported auth uses the new name, so the collection's own
  credentials are never sent to the spec's server
  (`Renamed auth variables the collection already uses: bearer_token to bearer_token_2.`). The
  spec's servers are not added as environments (use a new collection to get them).

If writing a new collection fails part way, nothing is left behind: a folder that did not exist is
written under a temporary name next to it (`.mr-new-<random>`) and only renamed to the folder chosen
once everything is written, and an empty folder that already existed gets back to empty (the files
written and the directories created are removed; the folder itself stays). The wizard says `Could
not write the collection: <error>. Nothing was left in the folder.` and you can try again with the
same folder.

## What is imported

| Spec | Becomes |
|---|---|
| `info.title` | collection name (else the file name without extension) |
| first tag of an operation | a folder; no tag: the collection root |
| operation | a request named from `summary`, else `operationId`, else `METHOD /path` |
| `servers` | one environment per server (named from `description`, else the URL), each with `base_url`; the first is the collection variable `base_url` |
| path parameter | `{{name}}` in the URL (`{petId}` → `{{pet_id}}`, see Variable names) |
| required query parameter | `name={{name}}` in the URL query |
| optional query parameter | `name=<example>` in the URL query when it has an example; else left out |
| required header parameter | a header with value `{{name}}` |
| optional header parameter | a disabled header with the example (or empty) as its value |
| request body | example body (JSON, form, multipart or raw by media type) |
| `security` | auth, see below |

Parameter values come from the parameter's `example`, else its first `examples` entry, else the
schema's `example` or `default`. Only a required parameter (every path parameter is required) with
none of these gets a value generated from its schema (first `enum` value, or one made from the
type); without a `schema` it stays empty. Required parameters become collection variables (not
secret), so every placeholder of an imported request resolves. An optional query parameter is
written literally when the spec gives it an example, and left out otherwise, so no placeholder
stays unresolved. `Accept`, `Content-Type` and `Authorization` header parameters are skipped (the
body and the auth set those). Names are slugged to file-safe, unique names
(a tag called `environments`, `../x`, duplicates, non-ASCII, empty names); the display name is kept.

### Variable names

Every variable import creates is snake_case (lowercase letters, digits and `_`, starting with a
letter), the only names the app accepts. Import declares:

| Name | For |
|---|---|
| `base_url` | the server URL (collection variable and one per environment) |
| `bearer_token` | `http` bearer auth (secret) |
| `username`, `password` | `http` basic auth (`password` is secret) |
| `api_key`, `api_key_2`, … | `apiKey` auth, one per scheme (secret) |
| `client_id`, `client_id_2`, … | `oauth2` auth, one per scheme |
| `client_secret`, `client_secret_2`, … | `oauth2` auth with a `clientCredentials` flow, one per scheme (secret) |
| a parameter's name, converted | required path, query and header parameters |

A parameter name is converted like this: camelCase steps split into words (`petId` → `pet_id`,
`HTTPCode` → `http_code`); after lowercasing, every character outside `a`–`z` and `0`–`9` becomes
`_` (`X-Trace-Id` → `x_trace_id`, non-ASCII letters too); repeated `_` collapse and leading and
trailing `_` are dropped (`__a__b` → `a_b`); a name starting with a digit gets `v_` (`2fa` →
`v_2fa`) and a name with nothing left becomes `v`. A converted name that is one of the names above
becomes `param_<name>` (`{baseUrl}` → `{{param_base_url}}`); one that another parameter already
took gets `_2`, `_3`, … (`petId` and `pet_id` → `pet_id` and `pet_id_2`). The same parameter name
always gives the same variable. Query and header names stay as the spec writes them; only the
variable holding the value is converted. Server variables (`servers[].variables`) are expanded to
their defaults in the URL and create no variable of their own.

Body examples come from `example`, then `examples`, then the schema: `default`, `const`, first
`enum`, else generated from types (`allOf` merged; first `oneOf`/`anyOf`).

**Auth:** `http` bearer → Bearer with `{{bearer_token}}`; `http` basic → Basic with `{{username}}`
and `{{password}}`; `apiKey` in header or query → API key with `{{api_key}}` (`{{api_key_2}}` …).
`bearer_token`, `password` and `api_key…` are **secret** variables with no stored value;
`username` is a plain variable with an empty value. Set the values after import.
The first scheme of the first `security` requirement is used. OpenID Connect and cookie API keys
are not mapped.

`oauth2` → OAuth 2.0 ([oauth2.md](oauth2.md)) from the scheme's `authorizationCode` flow, else its
`clientCredentials` flow:

- Authorization Code: Auth URL from `authorizationUrl`, Token URL from `tokenUrl`, Client ID
  `{{client_id}}`, Client Secret empty (native apps are usually public clients; set one if your
  provider needs it).
- Client Credentials: Token URL from `tokenUrl`, Client ID `{{client_id}}`, Client Secret
  `{{client_secret}}` (a secret variable with no value).
- A relative URL is resolved against the first server URL (RFC 3986: `/oauth/token` with server
  `https://api.example.com/v1` gives `https://api.example.com/oauth/token`). When there is no
  absolute server it stays as written, with a warning. A URL that contains `{{` or a line break
  is left empty. A URL (after that resolution) that does not start with `http://` or `https://`
  (`file:`, `ftp:`, a protocol handler, ...) is not used: the field is left empty, with a warning.
- Scope: every scope that any security requirement in the spec lists for the scheme (top level and
  operations, alternatives included), without repeats, in first-seen order, joined by spaces.
- Placement: the scheme is set once on the collection, so one login covers the API. Operations
  that use the same scheme (with any scopes) inherit it and get no auth of their own; operations
  that use another scheme get that auth of their own, as for the other kinds.
- When the top-level `security` maps to no auth (it is missing, empty or names a scheme import
  does not map) but operations use an `oauth2` scheme, the first such scheme (in path and method
  order) goes on the collection all the same. Operations with no `security`, or with
  `security: []`, then get auth None, so they still send without a token.
- A second `oauth2` scheme gets `{{client_id_2}}` (and `{{client_secret_2}}`), and so on.
- Callback URL and Client auth keep their defaults.
- A scheme with only `implicit` or `password` flows is not mapped (`... (oauth2) is not
  supported; set the auth by hand`).

## Warnings

The import goes on and lists what it skipped. Messages, with the part of the spec they name:

- `Security scheme "<name>" is not defined`; `... (<type>) is not supported; set the auth by hand`;
  `Security requirement combines several schemes; only "<name>" is used`;
  `Security scheme "<name>" has a URL with "{{" or a line break; set it by hand`;
  `Security scheme "<name>" has a relative <Token URL|Auth URL> and no absolute server; set it by
  hand`;
  `Security scheme "<name>" has <an Auth URL|a Token URL> that is not http or https; set it by
  hand`
- `Cookie parameter "<name>" is not imported`; `Path parameter "<name>" is not declared`;
  `A parameter without name or location is not imported`
- `Header parameter "<name>" is not a valid header name; skipped` (header names must be HTTP
  tokens)
- Text that contains `{{` is never used, because it would run as a variable: such names and
  examples are skipped or left out with a warning.
- Values with a line break or NUL are dropped: `Example of "<name>" contains a line break; not used`
- `Example of parameter "<name>" is longer than 4 KB; not used`;
  `Example body of "<name>" is larger than 1 MB; not used`
- `Server URL "<url>" is relative; set base_url`; `No servers; set base_url`
- `Import examples cut at 128 MB` (the produced text of the whole import is capped)
- Reference problems (below) and example generation past its limits.

## References and files

`$ref` is followed inside the file, and to other files that lie inside the spec file's folder. It is
never followed to a URL (`https:…`, `//host`), to an absolute path, outside the folder (`..`), or
through a symlink; those become warnings and the node is left out. A split spec resolves each `$ref`
relative to the file that holds it. A chain of up to 64 `$ref`s is followed; a cycle is reported. On
Windows, `$ref` paths that differ only in ASCII letter case name the same file and load it once
(other letters are compared as written); warnings name the file as the first `$ref` to it wrote it.
Example generation stops at depth 8 or 10,000 values; deeper values are `null`. A required parameter
with no example gets one generated from its type, on purpose (so every placeholder resolves); an
optional one does not. An example cut short by running out of memory gives the warning
`Example cut short: not enough memory`, located at the schema being generated
(`<file>#<JSON pointer>`).

## Limits

A hostile or broken file gives an error or a warning, not a crash.

| Limit | Value | Message |
|---|---|---|
| one file | 64 MB | "The file is larger than 64 MB" |
| all files | 256 MB | "The spec and its referenced files are larger than 256 MB" |
| values (aliases count each time) | 2,000,000 | "The document is too large or too deeply nested (more than 2,000,000 values)" |
| nesting | 256 levels | same message |
| expanded strings | 512 MB | "The document expands to more than 512 MB" |
| files loaded | 256 | a warning; the rest are not loaded |
| parameter example | 4 KB | see Warnings |
| body example | 1 MB | see Warnings |
| text produced by one import | 128 MB | "Import examples cut at 128 MB" |

Out of memory is "Not enough memory to load the spec". A YAML alias bomb hits the value or string
limit. An unquoted `openapi: 3.10` is read as the
text `3.10` (not the number 3.1) and refused. A mapping key that is an alias or a collection has no
name of its own: it is stored as `<complex key 1>`, `<complex key 2>`, … in that mapping.

## Credentials

Import stores no credential value for auth: the auth fields are placeholders backed by secret
variables with no value (`username` and `client_id` are plain and empty). A spec's own example for a
parameter such as `X-Api-Key` is stored as given in a plain variable. Export never writes secret
values, auth values, current values, URL user info, or values of credential-looking names
(parameters, form fields and JSON body members,
`Body of "<name>": values of credential-looking fields were left out`). Raw bodies, and JSON bodies
that do not parse, are exported as typed: export cannot tell what in them is a credential.

## Export

OpenAPI 3.1.0, YAML (block style) or JSON (2-space indent). Folders become tags (nested folders
flatten into their top-level folder; a warning says so). Each request becomes an operation:

- **Servers:** from `{{base_url}}`-style prefixes and from literal URLs. For a prefix, each
  environment's stored (non-secret) value adds a server named after the environment; only when no
  environment has one is the collection variable's stored value used. When neither has a value
  there is no server: `Variable "<name>" has no stored value; no server added for it`. A secret
  variable, or one with a credential-looking name (see Parameters), counts as having no stored
  value. User info in a URL (`user:pass@`) is stripped, with a warning. Folder variables are not
  read for servers: only environments and the collection are. Import never creates folder
  variables.
- **Paths:** `{{id}}` in a path becomes `{id}` with a path parameter. Paths that differ only in
  parameter names merge; the first spelling wins.
- **Functions** (`{{Uuidv4}}`, `{{Timestamp}}`, ...) stay plain text: never a path parameter or a
  server variable (in a path key their braces are percent-encoded, as any literal brace is:
  `/items/%7B%7BUuidv4%7D%7D`). One warning lists those of the exported requests' URLs, enabled
  headers and bodies, each once:
  `Function placeholders are exported as plain text: {{Uuidv4}}, {{Timestamp}}`. It lists the
  first 10 in the order they appear, then ` and <N> more` for the rest (`..., {{Uuidv4}} and 15
  more`).
- **Parameters:** enabled query and header values become examples. A `{{x}}` value, a secret, a
  line break, or a value of a credential-looking name is exported without an example. A name is
  credential-looking when its ASCII letters and digits (any case, everything else dropped) contain
  `password`, `passwd`, `passphrase`, `secret`, `token`, `apikey`, `session`, `sessid`,
  `credential`, `signature`, `oauth`, `cookie`, `bearer`, `privatekey` or `jwt` (`accessToken`,
  `JSESSIONID`, `password1`), or when one of its words is `auth`, `authorization`, `key`, `pwd`,
  `pin`, `sid` or `otp` (`x-auth`, `keyId`; not `author` or `monkey`). Words split at anything that
  is not an ASCII letter or digit, before a capital that follows a lowercase letter or a digit, and
  before the last capital of a run (`APIKey` gives `api`, `key`). JSON body members and form
  fields use the same rule.
- **Bodies:** `requestBody` with an example. In a JSON body the values of credential-looking
  members (and everything below them) become `""`, with a warning. JSON that is not valid is
  exported as text with a warning, and a raw body as typed: neither is redacted. Form and multipart
  bodies list their fields (a credential-looking field has no example); file parts are binary.
- **Auth:** the effective auth (the request's, else its folders', else the collection's; for a
  folder export the folder's) becomes `securitySchemes` and `security`, never a value.
- **OAuth 2.0** becomes a `type: oauth2` scheme (`oauth2Auth`, `oauth2Auth2`, … one per grant,
  Token URL and Auth URL) with a `clientCredentials` or `authorizationCode` flow: `tokenUrl`,
  `authorizationUrl` (Authorization Code only) and `scopes` (every scope any auth using the scheme
  lists, each with an empty description). The `security` requirement lists the auth's own scopes.
  A URL that starts with `{{name}}` uses the variable's stored value, the first environment's
  that has one, else the collection's; secret variables and credential-looking names are never
  used. User info is stripped
  (`OAuth2 <Token URL|Auth URL> had credentials; they were left out`), query parameters with
  credential-looking names are dropped
  (`OAuth2 <Token URL|Auth URL>: values of credential-looking query parameters were left out`),
  and a URL still holding `{` or `}`, or empty, gives no security for that auth:
  `OAuth2 <Token URL|Auth URL> "<url>" is not usable; no security` (the URL shown without user
  info or credential-looking query parameters). Scopes holding `{{` are left
  out. The client ID, client secret, callback URL and tokens are never written.
- Names and keys longer than 1,000 characters are left out or the request is skipped with a
  warning (the loader refuses longer YAML keys). A request with a method OpenAPI lacks, or a
  repeated path and method, is skipped with a warning.

Export writes only the file you chose (the save dialog confirms an overwrite).

**Redaction.** A name that holds `token`, `secret`, `session` or one of the other strong words
above is always treated as credential-looking, even when it is harmless (`tokenizer`,
`sessionCount`). This is by design: the export never under-redacts, and a false positive only
costs an example value.

YAML export writes characters that YAML readers may drop or replace (U+FDD0–U+FDEF and the last
two code points of each plane, such as U+FFFE) as `\u` escapes in a double-quoted string, so they
survive an export and a re-import byte for byte, as in JSON.

## Round trip

Folder (one level), request names and methods, paths, parameters, headers, bodies' kinds and
examples, servers and auth kinds survive export then import. These do not: scripts, options,
variable values (except servers' stored values), environments beyond servers, deeper folder
nesting, disabled rows, comments and anything OpenAPI has no place for. An OAuth 2.0 auth comes back
with its grant, URLs and scopes, but with `{{client_id}}` (and `{{client_secret}}`) as Client ID
and Secret, and with Callback URL and Client auth at their defaults.

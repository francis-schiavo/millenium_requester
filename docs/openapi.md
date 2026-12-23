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
  the collection already has keeps its value (the wizard lists their names); the spec's servers are
  not added as environments (use a new collection to get them).

## What is imported

| Spec | Becomes |
|---|---|
| `info.title` | collection name (else the file name without extension) |
| first tag of an operation | a folder; no tag: the collection root |
| operation | a request named from `summary`, else `operationId`, else `METHOD /path` |
| `servers` | one environment per server (named from `description`, else the URL), each with `baseUrl`; the first is the collection variable `baseUrl` |
| path parameter | `{{name}}` in the URL |
| query parameter | `name={{name}}` in the URL query |
| header parameter | a header with value `{{name}}` |
| request body | example body (JSON, form, multipart or raw by media type) |
| `security` | auth, see below |

Parameter values come from `example`, `examples`, `default`, `enum` or the schema's type; a
required parameter always gets a value. Required parameters (and every path parameter) become
collection variables (not secret), so every placeholder of an imported request resolves and Send
works at once. An optional query parameter is written literally when the spec gives it an example,
and left out otherwise, so no placeholder stays unresolved. If a parameter name clashes with a name the importer uses (`baseUrl`,
`bearerToken`, `username`, `password`, `apiKey…`) or with another parameter's variable, the
variable is `param_<name>` or gets a numeric suffix. Names are slugged to file-safe, unique names
(a tag called `environments`, `../x`, duplicates, non-ASCII, empty names); the display name is kept.

Body examples come from `example`, then `examples`, then the schema: `default`, `const`, first
`enum`, else generated from types (`allOf` merged; first `oneOf`/`anyOf`).

**Auth:** `http` bearer → Bearer with `{{bearerToken}}`; `http` basic → Basic with `{{username}}`
and `{{password}}`; `apiKey` in header or query → API key with `{{apiKey}}` (`{{apiKey2}}` …).
Credential variables are **secret** variables with no stored value; set the value after import.
The first scheme of the first `security` requirement is used. OAuth2, OpenID Connect and cookie
API keys are not mapped.

## Warnings

The import goes on and lists what it skipped. Messages, with the part of the spec they name:

- `Security scheme "<name>" is not defined`; `... (<type>) is not supported; set the auth by hand`;
  `Security requirement combines several schemes; only "<name>" is used`
- `Cookie parameter "<name>" is not imported`; `Path parameter "<name>" is not declared`;
  `A parameter without name or location is not imported`
- `Header parameter "<name>" is not a valid header name; skipped` (header names must be HTTP
  tokens)
- Text that contains `{{` is never used, because it would run as a variable: such names and
  examples are skipped or left out with a warning.
- Values with a line break or NUL are dropped: `Example of "<name>" contains a line break; not used`
- `Example of parameter "<name>" is longer than 4 KB; not used`;
  `Example body of "<name>" is larger than 1 MB; not used`
- `Server URL "<url>" is relative; set baseUrl`; `No servers; set baseUrl`
- `Import examples cut at 128 MB` (the produced text of the whole import is capped)
- Reference problems (below) and example generation past its limits.

## References and files

`$ref` is followed inside the file, and to other files that lie inside the spec file's folder. It is
never followed to a URL (`https:…`, `//host`), to an absolute path, outside the folder (`..`), or
through a symlink; those become warnings and the node is left out. A split spec resolves each
`$ref` relative to the file that holds it. A chain of up to 64 `$ref`s is followed; a cycle is
reported. Example generation stops at depth 8 or 10,000 values; deeper values are `null`.

## Limits

A hostile or broken file gives an error or a warning, not a crash.

| Limit | Value | Message |
|---|---|---|
| one file | 64 MB | "The file is larger than 64 MB" |
| all files | 256 MB | "The spec and its referenced files are larger than 256 MB" |
| values (aliases count each time) | 2,000,000 | "The document is too large or too deeply nested (more than 2,000,000 values)" |
| nesting | 1,000 levels | same message |
| expanded strings | 512 MB | "The document expands to more than 512 MB" |
| files loaded | 256 | a warning; the rest are not loaded |
| parameter example | 4 KB | see Warnings |
| body example | 1 MB | see Warnings |
| text produced by one import | 128 MB | "Import examples cut at 128 MB" |

Out of memory is "Not enough memory to load the spec". A YAML alias bomb hits the value or string
limit.

## Credentials

Import stores no credential value: credentials are placeholders backed by secret variables with no
value. Export never writes secret values, typed credentials or current values.

## Export

OpenAPI 3.1.0, YAML (block style) or JSON (2-space indent). Folders become tags (nested folders
flatten into their top-level folder; a warning says so). Each request becomes an operation:

- **Servers:** from `{{baseUrl}}`-style prefixes (the variable's stored value, or each
  environment's value) and from literal URLs. User info in a URL (`user:pass@`) is stripped, with a
  warning. A variable with no stored value adds no server.
- **Paths:** `{{id}}` in a path becomes `{id}` with a path parameter. Paths that differ only in
  parameter names merge; the first spelling wins.
- **Parameters:** enabled query and header values become examples. A `{{x}}` value, a secret, a
  line break, or a value of a credential-looking name (`auth`, `token`, `secret`, `passw`, `key`,
  …) is exported without an example.
- **Bodies:** `requestBody` with an example. JSON that is not valid is exported as text with a
  warning. Form and multipart bodies list their fields; file parts are binary.
- **Auth:** the effective auth (the request's, else its folders', else the collection's; for a
  folder export the folder's) becomes `securitySchemes` and `security`, never a value.
- Names and keys longer than 1,000 characters are left out or the request is skipped with a
  warning (the loader refuses longer YAML keys). A request with a method OpenAPI lacks, or a
  repeated path and method, is skipped with a warning.

Export writes only the file you chose (the save dialog confirms an overwrite).

## Round trip

Folder (one level), request names and methods, paths, parameters, headers, bodies' kinds and
examples, servers and auth kinds survive export then import. These do not: scripts, options,
variable values (except servers' stored values), environments beyond servers, deeper folder
nesting, disabled rows, comments and anything OpenAPI has no place for.

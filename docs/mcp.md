# AI agents (MCP server)

`millenium_requester --mcp <collection-dir>` runs the app without a window as an
[MCP](https://modelcontextprotocol.io) server on standard input and output, for one collection
folder. An AI agent (Claude Code, or any MCP client) then builds the collection through the
app's own code: the same files, names, validation and script sandbox as the window. The agent
cannot send requests unless you allow it in Preferences.

The server opens no socket and no listener and makes no connection of its own. Only
`send_request` and `run_folder` reach the network, and only to the URLs of your requests, when
you allowed it.

## Set it up

For Claude Code:

```sh
claude mcp add millenium -- millenium_requester --mcp /path/to/collection
```

Other clients take the same command (`millenium_requester`, arguments `--mcp` and the folder).
The folder may be empty: the agent then calls `create_collection` first. Until then every other
tool fails with `No collection: <why>`.

The app can be open on the same collection at the same time: it sees the agent's writes as
outside changes and reloads, as it does for an edit in a text editor.

## Tools

| Tool | What it does |
|---|---|
| `get_collection` | The tree (folders and requests with method and URL), variable names, environments. |
| `get_request`, `get_folder` | One request (with its scripts) or one folder (`[]`: the collection settings). |
| `get_file_format_help`, `get_scripting_help` | The bundled [File format](file-format.md) and [Scripting API](scripting-api.md) pages. |
| `create_collection` | Makes a collection in the empty folder (`A collection already exists here` otherwise). |
| `create_folder`, `create_request` | Add a folder or a request under a folder. |
| `update_request`, `update_folder`, `update_collection` | Change fields; omitted fields are kept. |
| `rename_item`, `move_item`, `delete_item` | As the tree does; `The collection itself cannot be deleted`. |
| `set_script` | Sets the pre-request (`pre`) or test (`tests`) script of an item. |
| `set_variable`, `delete_variable`, `rename_variable` | Variables of the collection, an environment or a folder. |
| `create_environment`, `rename_environment`, `delete_environment` | Environments. |
| `create_resource_folder` | **New Resource** (five REST requests with scripts) from a path; the path's folders are made under `parent` (default: the collection root), reusing those of the same name; the resource folder itself is always new. |
| `import_openapi` | Imports a spec (a file inside the collection folder, or the text itself). |
| `check_script` | Runs a script in the sandbox against values the agent gives; no network. |
| `send_request`, `run_folder` | Send one request or run a folder, only when allowed (below). |

Items are named by their path of slugs from the root, for example `["pets", "list-pets"]`; `[]` is
the collection. A tool that fails returns one line, the same message the window would show.

## What the agent never gets or stores

- **No secret or current values.** Read tools show variable names, whether they are secret, and
  the stored values of plain variables (what the tracked files hold); never a secret's value nor
  any current value. `set_variable` without `secret` keeps a variable's flag, and a secret cannot
  be made plain: `Variable "<name>" is secret; only the user can make it plain`.
- **No credentials.** Requests are shown with typed passwords, tokens, API keys, client secrets,
  passphrases, `Authorization`, `Proxy-Authorization` and `Cookie` header values, and the password
  in a URL or proxy URL (`https://user:password@host`) emptied. An agent cannot type one either:
  it gets
  `Credentials are not stored by agents: declare a secret variable and use {{name}} in "<field>"`
  and uses a `{{variable}}` instead. An empty credential field in an update, or a URL with the
  password left out as read, keeps what is on disk, so a read-then-write round trip never loses
  your password. A refused `create_request` creates nothing. `import_openapi` leaves out typed
  credentials in the spec, with the note
  `Typed credentials in the spec were left out: use secret variables`.
- **No local files.** No tool writes a current value, a `*.local.yaml` file, the globals, the
  cookie jars or the history. An environment or folder that holds values you typed in the app
  cannot be deleted by an agent:
  `Environment "<slug>" holds values typed in the app; delete it in the app` and
  `Folder <path> holds values typed in the app; delete it in the app`. `rename_environment`
  changes only the name; the slug, and with it the app's active choice and cookies, stays.
- **No files outside the folder.** `import_openapi` reads only files inside the collection
  folder: `The file must be inside the collection folder`.

## Sending

Sending is off until you tick **Tools › Preferences… › Let AI agents send requests**. Until then
`send_request` and `run_folder` answer
`Sending is off. Ask the user to turn on Preferences › Let AI agents send requests`. The switch
is read at every call, so turning it off stops the next send.

The agent sees responses and everything your scripts print, including any secret they print.

With sending on, a send works as in the window (variables, auth, scripts, cookies) with these
differences:

- The environment is the one active in the app for this collection, unless the call names
  `environment` (its slug; `No environment "<slug>"` when there is none).
- Variables the scripts set are not saved. Received cookies are not stored, and nothing goes into
  the history.
- OAuth 2.0 uses the tokens the app saved. A Client Credentials token the agent's send fetches is
  kept only while the server runs. The agent never uses a refresh token (a provider that rotates
  them would void the app's) and cannot log in: an Authorization Code auth without a valid token
  gives `No usable OAuth 2.0 token; press Get New Access Token in the app first` (send it once in
  the app to refresh).
- `send_request` returns status, headers, timings, test results, console lines and the body up to
  256 KiB, then `[truncated: <N> bytes in all]` in `bodyNote`. The request as sent (with
  resolved secrets) is never returned.
- `run_folder` returns, per request in tree order, the status (or the error) and test results.
  As in the runner, variables the scripts set and cookies received reach the later requests of
  the run; they live in memory only and are gone when it ends. The switch is checked when the run
  starts.
- Response headers come back as received, `Set-Cookie` included.

## check_script

`check_script` runs a script in the same sandbox and limits as a send (Preferences › Scripts),
with no network and none of the collection's values. Its arguments: `kind` (`pre` or `tests`),
`text`, `variables` (name to value; the script reads them with `env.get`) and, for tests,
`response` (`status`, `headers`, `body`; default `200` with the JSON body `{}`). It returns `ok`,
the first `error` (`message`, `line`), the console lines and the test results.

## Protocol

JSON-RPC 2.0, one message per line on stdin and stdout (UTF-8, `\n`; a `\r` before it is dropped);
stdout carries nothing else. Protocol version `2025-06-18`, server name `millenium-requester`.
Methods: `initialize`, `notifications/initialized`, `ping`, `tools/list`, `tools/call`. Errors:
`-32700` (`Parse error`, or `Line too long` past 16 MiB), `-32600`, `-32601`, `-32602`. The server
stops when its input ends.

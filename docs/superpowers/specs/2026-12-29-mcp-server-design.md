# Built-in MCP server: design

Date: 2026-12-29. Status: reviewed; awaiting the maintainer's approval.

## Intent

Let an AI agent the user already runs (Claude Code, an IDE agent, any MCP client) build
**well-organised collections** for Millenium Requester: folders, requests, environments, variables,
pre-request scripts and tests. Today an agent can only hand-write the YAML files of
`docs/file-format.md`, with nothing to stop bad slugs, non-snake_case variables, secrets in tracked
files or scripts that do not compile. The MCP server gives it tools that go through the app's own
storage, validation and scripting code, so what it writes is what the app itself would write.

Sending requests (to check that the tests pass) is optional and **off until the user turns it on**.

## Goals

- An MCP server built into the app binary, started by the agent as `millenium_requester --mcp
  <collection-dir>`, speaking MCP over stdio (JSON-RPC 2.0, newline-delimited). No window opens.
- Tools to read and change one collection: structure, requests, folders, environments, variables,
  scripts, OpenAPI import.
- Script tools check that a script compiles (and, for tests, that it runs against a sample response)
  inside the existing sandbox, so the agent gets errors back before the user sees them.
- Optional send and run tools, gated by a user preference the agent cannot set through MCP.
- Changes the agent makes show up in the app if it is open, through the existing file watcher.

## Non-goals

- An AI chat or assistant inside the app.
- Any connection to an AI provider. The app never calls an LLM; the agent is the user's own program.
- An MCP server over HTTP or a socket (not needed: stdio covers local agents; see Approaches).
- Editing more than one collection per server process (the agent can start one per collection).
- Driving the GUI (opening tabs, clicking) from MCP.

## Anti-goals (a failure even if it works)

- Any network traffic other than the user's own requests, and those only when the user allowed it.
- An agent reading secret values or current values of secrets through MCP.
- An agent writing a secret or credential into a tracked file (`collection.yaml`, request files,
  `environments/<slug>.yaml`).
- The server deleting or overwriting a file the app did not write, or breaking any storage rule of
  `AGENTS.md` (atomic writes, slugs from `namesInUse`, files written only when their meaning changes).
- Scripts running on open or on edit outside the explicit check/send/run tools.

## Constraints (from the project)

- Privacy rule, as the maintainer states it: no outside sockets that serve someone else (accounts,
  metrics, telemetry, update checks or anything that threatens privacy). Local, user-started servers
  are fine. Stdio opens no socket at all.
- No Qt in `mr_core`, `mr_storage`, `mr_http`, `mr_scripting`, `mr_openapi`.
- Send and Copy as curl share `detail::prepareRequest` (`src/ui/src/send_prepare.h`); the send
  pipeline (`send_pipeline.h`) and run plan (`run_plan.h`) live in `mr_ui` and use Qt types. Send
  tools must reuse them, not copy them.
- Variable names snake_case; precedence script-local, environment, collection, global.
- History stores requests with typed credentials emptied (`docs/history.md`).
- Every public function documented with `///`; every quoted limit and message matches the code.
- Windows build is a GUI-subsystem exe (`src/app/cli.h`); stdio must work when the agent spawns it
  with pipes.

## Approaches

| | Approach | Trade-offs |
|---|---|---|
| **A (picked)** | Headless stdio server in the app binary (`--mcp <dir>`). | No socket; works with the app closed; reuses storage, scripting, import, send code; the open app sees changes through its watcher. No live per-send approval dialog. |
| B | Server inside the running GUI, over a local socket. | Live view and a per-send "allow?" dialog. Needs the app open, a listener, and careful threading with the session's autosave. Much more work. |
| C | No server: an agent guide plus a `--validate` command. | Cheapest. Nothing guards slugs or secrets; the agent can never send or check scripts. |

The maintainer picked A. B stays possible later now that the privacy rule is stated plainly
(local listeners are allowed).

## Design

### Process and wiring

- `parseCli` gains `--mcp <collection-dir>` (`CliAction::Mcp`). The process makes a
  `QCoreApplication` (no GUI), loads the collection with `storage::loadCollection`, and serves MCP
  on stdin/stdout until stdin closes. Logs go to stderr only; stdout carries only JSON-RPC.
- New module `mr_mcp` (`src/mcp`): the JSON-RPC/MCP framing (Qt-free files) and the tool handlers,
  which use `mr_ui`'s `CollectionSession`, send pipeline and run plan (see "Working next to the
  open app"). No copy of request preparation.
- MCP methods: `initialize`, `tools/list`, `tools/call`, `ping`; server name `millenium-requester`
  and the app version. Resources and prompts: not in the first version.
- A missing or unreadable collection dir: `--mcp` with `create` semantics is not offered; the
  agent uses the `create_collection` tool on an empty or new directory instead.

### Tools (first version)

Read:
- `get_collection`: tree of folders and requests (slug, name, method, URL), collection auth kind,
  environment names, variable names per scope. Never values of secrets; no current values at all.
- `get_request`, `get_folder`: one item as structured JSON (the model in `core/model.h`), with
  credential fields shown as empty or as their `{{placeholder}}` text.
- `get_file_format_help`, `get_scripting_help`: return `docs/file-format.md` and
  `docs/scripting-api.md` text (bundled, like the manual).

Write (each goes through `mr_storage`, atomic, slugs from `namesInUse`):
- `create_collection`, `create_folder`, `create_request`, `update_request`, `update_folder`,
  `move_item`, `rename_item`, `delete_item` (only items the app wrote; same rules as the tree's
  Delete).
- `set_variable` (scope: collection or environment; `secret: true` declares a secret with no
  stored value), `delete_variable`, `rename_variable`, `create_environment`,
  `rename_environment`, `delete_environment`, `update_collection` (the root's auth, options and
  description fields). Stored values only: no tool writes a current value or `*.local.yaml`.
  *(Builder-check call: globals are left out, because the app reads `globals.yaml` once at start
  and its Globals dialog would overwrite an agent's change; the missing rename/delete and root
  tools are added so a whole collection can be built.)*
- `create_resource_folder` (path, parent, optional id field): the five REST requests of
  `2026-12-30-resource-folder-design.md`, through the same generator.
- `set_script` (pre-request or tests, on request, folder or collection).
- `import_openapi` (a spec file path inside the collection directory or given as text; same rules as
  the import wizard: no URL fetch, no credential values).

Every write refuses what the app refuses (non-snake_case names, bad slugs) with the app's own
one-line message. The app itself stores typed credentials as typed (`docs/file-format.md`); the
agent may not: a value for a field `storage::redactRequestCredentials` would empty (auth secrets,
client key passphrase, `Authorization` / `Proxy-Authorization` / `Cookie` values) is refused unless
that function would keep it (only `{{placeholders}}`, or a scheme word then a placeholder, such as
`Bearer {{token}}`). The error tells the agent to declare a secret variable. Usernames and client
IDs are not credentials. *(Builder-check call: reuse that one rule, no new classifier.)*

Credential fields are write-only and patch-style: `update_request`, `update_folder` and
`update_collection` change only the fields the call names, and an omitted or empty credential field
keeps what is on disk. So a `get_request` → `update_request` round trip never erases a password the
user typed. *(Builder-check call.)*

Check:
- `check_script`: compiles a script in the sandbox; for a tests script, runs it against a sample
  response the agent may supply. Returns errors with line numbers, console output, test results.
  No network; sandbox limits as for a normal run. Variables the script reads come only from the
  call (agent-supplied names and values); no stored, current or secret value of the collection is
  loaded. *(Builder-check call.)*

Send (only when allowed, see below):
- `send_request`: sends one request through the send pipeline (scripts, auth, cookies, active
  environment). Returns status, headers, timings, test results and the body up to a cap (proposed
  256 KB, truncated with a note). Never returns the resolved request (`PipelineResult::sent`).
  Script output (console lines, script errors, test names and messages) is returned in full,
  unfiltered: the maintainer chose this so the agent can debug its own scripts.
- `run_folder`: runs a folder or the collection like the runner window; returns per-request status
  and test results, no bodies.

When sending is off, the send tools are still listed but answer with an error that says how to turn
it on (Preferences), so the agent can tell the user.

### The send switch

- Preference **Let AI agents send requests** in the Preferences dialog, off by default, stored in
  `QSettings` (the app's normal settings file). The `--mcp` process reads it at start and at each
  send call.
- No MCP tool changes it. It is a guard against surprise, not a sandbox: an agent with shell access
  could edit the settings file; the docs say so.
- One switch for the whole app. It also covers OAuth2 token requests an MCP send makes.

### Secrets and what the agent sees

- Never returned through MCP: values of secret variables, any current value, tokens
  (`tokens.local.yaml`), cookie values, client key passphrases.
- `send_request` and `run_folder` return responses and script output as they are. A server that
  echoes a secret, or a script that prints one (`console.log(env.get(...))`, a test name), shows
  it to the agent. This is the maintainer's choice, on the condition that the user is told plainly:
  the preference's label is followed by a one-line warning in the dialog ("The agent sees
  responses and everything your scripts print, including any secret they print."), and
  `docs/mcp.md` and the manual chapter repeat it.
- Request text returned by read tools goes through `storage::redactRequestCredentials`.

### App-level state during MCP sends *(builder-check calls)*

- Environment: the one remembered for the collection in `QSettings`; an optional `environment`
  argument overrides it for that call only (not remembered).
- Cookies: the jar is read, never written (the open app owns it and saves it from memory).
- History: MCP sends are not added (two processes trimming the same file can lose entries).
- Script edits to current values during an MCP send or run are discarded, never written.
- OAuth2: stored tokens are used. Fetching a new token (client credentials, refresh) is a network
  request under the same send switch; the new token is not saved. `--mcp` never starts the
  callback listener or opens a browser: an Authorization Code auth without a usable token fails
  with a message telling the user to press Get New Access Token in the app.

### Working next to the open app

- Writes go through a headless `CollectionSession` (`mr_ui`, a `QObject` that needs only
  `QCoreApplication`), so the stamp checks, slug reservation, rename-by-directory, folder import
  and environment operations are the app's own, not a second copy. `mr_mcp` therefore links
  `mr_ui`; the protocol framing stays in Qt-free files. Autosave is off; each tool call saves
  once. *(Builder-check call: reuse over moving the session logic into `mr_storage`.)*
- The open app's session watcher reloads the files as outside changes. Unsaved edits in the app
  follow the existing outside-change handling. No lock file, no IPC.

### Rule and doc changes

- `AGENTS.md`: reword the network rules to the privacy rule (no outside connections other than the
  user's own requests and the OAuth2 token requests they configured; local servers only when the
  user starts them, on 127.0.0.1 or stdio). Add an `mr_mcp` row to the module map and a rule for
  the send switch and the secrets list above.
- New `docs/mcp.md`: how to add the server to an agent (example config for Claude Code), the tool
  list, the send switch, what the agent can and cannot see. A manual chapter page links to it.

## Testing

- `tests/mcp/`: JSON-RPC framing; each tool against a temp collection; refusals (bad names,
  credentials, paths outside the collection); secrets never in any tool result; send tools refused
  when the switch is off; send and run against `tests/support/test_server.h`.
- An end-to-end test that spawns the binary with `--mcp`, pipes `initialize` and a `create_request`,
  and checks the files on disk.

## Left to the builder

- Exact JSON schemas of the tools (follow `core/model.h` field names).
- Whether the MCP framing uses nlohmann/json directly (proposed: yes, no new dependency).
- The response body cap value, documented with the code.

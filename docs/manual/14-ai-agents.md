# AI agents

An AI coding agent such as Claude Code can build a collection for you: folders, requests, scripts,
tests, variables and environments, written through the app's own code so the files are the same as
the ones you make by hand. The app runs as an *MCP server* for one collection folder; the agent
talks to it, and you open the collection in the app as usual to see the result.

## Connect an agent

1. Pick the collection folder (or an empty folder for a new one).
2. Add the server to your agent. For Claude Code:

   ```sh
   claude mcp add millenium -- millenium_requester --mcp /path/to/collection
   ```

3. Ask the agent for what you want, for example "add a folder for the pets API with a test for
   each request".

The app may stay open on the same collection: it reloads when the agent changes a file.

## What the agent can and cannot do

The agent reads and changes the collection's structure: requests, folders, scripts, variable
names, environments, New Resource and OpenAPI import. It can try a script with `check_script`,
which runs it in the sandbox against sample values, with no network.

It never sees or stores a credential or the value of a variable. It is told to use a secret
variable instead, for example `{{api_token}}`, whose value you then type in the app. It never
writes current values, cookies, history or your globals.

## Let the agent send requests

By default the agent cannot send anything. To let it, tick **Tools › Preferences… › Let AI agents
send requests**. Read the line under it first:

> The agent sees responses and everything your scripts print, including any secret they print.

Its sends use your variables, auth and the active environment, but what the scripts set is not
saved, and cookies and history are not written. An OAuth 2.0 Authorization Code login stays with
you: press **Get New Access Token** in the app first.

Every rule, tool and message is in [AI agents (MCP server)](../mcp.md).

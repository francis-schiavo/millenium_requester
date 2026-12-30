# Skins and preferences

The app looks like Windows 2000 out of the box, but you can switch to a modern look, a dark one or
a high-contrast one, make your own, and change the font. **Tools › Preferences…** also holds
limits and settings you may want to change. This chapter lists them all.

## Switch the skin

Choose **View › Skin** and pick one. The whole window changes at once, the code editors' colours
included; there is no restart. The choice is remembered.

| Skin | Looks like |
|---|---|
| **Windows 2000** | Grey bevels and square buttons (the default). |
| **Modern Light** | A flat, light look. |
| **Modern Dark** | A flat, dark look with dark editors. |
| **High Contrast** | Strong colours for readability, with dark editors. |

## Make your own skin

A skin is a folder with a `skin.json` file (its name, the Qt style, colours, a font and optionally
a stylesheet) inside the `skins` folder of the app's config folder, for example
`~/.config/MilleniumRequester/Millenium Requester/skins/` on Linux. Create the folder yourself,
copy a built-in skin as a start, and restart the app: skins are read only when it starts. Your
skins appear in **View › Skin** after the built-in ones.

A broken skin never stops the app: it is skipped, or the bad part ignored, and the status bar
says why at start, for example `Skin "solarized": skin.json is not valid JSON`. If the skin you
chose is gone, the app starts with Windows 2000.

A skin can colour the method words (GET, POST, ...) with a `"methods"` object, for example
`"methods": {"GET": "#17702f", "PURGE": "teal"}`. Without it the skin gets a light or dark set to
match its `Base` colour; `{}` turns the colours off, as in High Contrast.

A `"variables"` object colours the `{{...}}` placeholders by kind: `global`, `collection`,
`environment`, `local`, `function` and `unresolved`, for example
`"variables": {"function": "#a3216f"}`. A kind you leave out keeps the default for the skin's
`Base` colour.

Treat a skin from someone else like any file you download: its stylesheet can load images from
your disk. Every field, the folder on each system, the limits and every message are in the
[Skins reference](../skins.md).

## Preferences

**Tools › Preferences…** has four groups. Changes apply when you press OK.

**Appearance**

| Setting | Values | Default |
|---|---|---|
| **Font:** | `(skin default)` or any installed font | `(skin default)` |
| **Size:** | `(skin default)` or 6 to 24 points (a smaller number counts as 6) | `(skin default)` |
| **Highlight bodies up to:** | 1 to 8 MB | 2 MB |

The font and size apply to the whole app and win over the skin's. A response body larger than the
highlight limit is shown plain, without highlighting or pretty printing, until you press
**Highlight anyway**; this keeps the app quick with big responses.

**Scripts**

| Setting | Values | Default |
|---|---|---|
| **Time limit per script:** | 1 to 300 s | 5 s |
| **Memory limit per script:** | 8 to 1024 MB | 64 MB |

The limits apply to each script on its own, not to a whole send; what counts towards the memory
limit is explained in [Limits](../scripting-api.md#limits).

**Mock server**

| Setting | Values | Default |
|---|---|---|
| **Mock server port:** | 1024 to 65535 | 8086 |

The port that **Tools › Mock Server** listens on, on 127.0.0.1 only. A changed port is used the
next time you start the mock server; a running one keeps its port until you stop and start it.
Change `base_url` in the sample collection's environment to match
([Change the port](13-samples-and-mock-server.md#change-the-port)).

**AI agents (MCP)**

| Setting | Values | Default |
|---|---|---|
| **Let AI agents send requests** | on or off | off |

Whether an AI agent connected through `--mcp` may send requests and run folders. The line under
it says what that means:

> The agent sees responses and everything your scripts print, including any secret they print.

See [AI agents](14-ai-agents.md).

## What else is remembered

Without a setting for it, the app also remembers the collections and tabs you had open, the last
10 collections in **File › Recent Collections**, and the active environment of each collection.
These are app settings on this computer, not part of a collection.

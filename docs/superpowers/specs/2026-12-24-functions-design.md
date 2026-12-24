# Functions in `{{…}}` and scope colours — design

Approved by the maintainer on 2026-12-24 (decisions given across several messages; "tree name,
agreed on everything else").

## Intent

Let a request carry values that are computed at send time (a fresh UUID, the current time, the
name of the folder it sits in) with the same `{{…}}` syntax as variables, and make the editor show
at a glance where each `{{…}}` comes from.

## Goals

1. **Function placeholders.** `{{Name}}`, `{{Name(args)}}` and `{{Namespace.Name(args)}}` work
   wherever a `{{variable}}` works today: URL, header names and values, body text, auth fields
   and text options (everything `core::resolveRequest`, `core::resolveAuth` and the option
   resolution in `send_prepare` cover).
   - Function names and namespaces are PascalCase (`^[A-Z][A-Za-z0-9]*$` per dotted part).
     Variables stay snake_case (`^[a-z][a-z0-9_]*$`), so the two never collide: the first
     character decides.
   - Arguments: strings in double quotes (`"iso"`; `\"` and `\\` escapes), numbers plain
     (`2`, non-negative integers are enough for the functions below). Spaces around arguments and
     commas are allowed. `{{Name}}` and `{{Name()}}` are the same call.
   - A dot separates namespaces. No namespaced function exists yet; the parser accepts the form
     so namespaces can be added later.
2. **The first functions.**
   - `Uuidv4` — a random version-4 UUID, lower-case, `8-4-4-4-12`. A new value at every
     occurrence, also within one request.
   - `ParentDir(n)` — the **tree name** (display name, not the on-disk slug) of the folder `n`
     levels above the request: `0` is the folder holding the request, `1` the one above, and so
     on. At the top of a collection the folder is the collection itself, so its name is the
     collection name. Above the collection, or in a request with no collection (an `Untitled`
     scratch tab or a History tab), it is an error.
   - `Timestamp(format)` — the current time. Formats: `"http_date"`
     (`Thu, 24 Dec 2026 15:04:05 GMT`), `"iso"` (`2026-12-24T15:04:05Z`), `"iso_ms"`
     (`2026-12-24T15:04:05.123Z`), `"iso_local"` (`2026-12-24T16:04:05+01:00`), `"date"`
     (`2026-12-24`), `"unix"` (seconds), `"unix_ms"` (milliseconds). No argument means `"unix"`.
     All `Timestamp` calls of one send use the same instant.
3. **Errors stop Send like an unresolved variable.** An unknown function, a wrong argument count or
   type, an unknown format or a `ParentDir` that goes too high is not sent; the message names the
   placeholder and the reason, in the style of the existing `Unresolved variable: a, b` message.
   The editor shows such a placeholder in the unresolved style (red, underlined) with the reason in
   its tooltip.
4. **Copy as curl leaves functions as typed** (`{{Uuidv4}}` stays in the command). Variables keep
   resolving there as today. A function error does not stop Copy as curl.
5. **Scripts can call the functions** as globals with the same names and arguments:
   `Uuidv4()`, `ParentDir(2)`, `Timestamp("iso")`. Wrong use throws a JS error with the same
   reason text. `ParentDir` uses the request the script runs for (folder scripts: the request being
   sent). This adds no host access: the functions read only the clock, randomness and the request's
   own place in the collection (AGENTS.md sandbox rule; `SandboxHasNoHostAccess` must still pass).
   `docs/scripting-api.md` documents them.
6. **Suggestions.** The `{{` suggestion list offers the functions next to the variables, with a
   one-line description each, and inserts `Name(` with the cursor inside the brackets when the
   function takes arguments.
7. **Colours by kind.** Placeholders are coloured by what they resolve to: global, collection,
   environment, a local-only current value (set by a script, no declaring scope), a function, and
   unresolved/error (keeps its underline). Colours come from the skin: a new optional
   `"variables"` object in `skin.json` with those six keys, defaults for light and dark skins
   chosen by the same `Base` lightness rule as the method colours, tuned built-in values per skin
   (`high-contrast` keeps strong colours, not none), the same warning rules and limits style as
   `"methods"`. The tooltip keeps saying the scope in words, so colour is never the only cue.
8. **Docs and tests.** Manual chapter on variables (and the scripting tutorial) gains a Functions
   section; `docs/skins.md` documents `"variables"`; the README roadmap entry is replaced by a
   "What works" line. Tests cover parsing, each function and format, errors, curl, scripts,
   suggestions and colours.

## Non-goals

- Running functions inside variable values (a variable whose value is `{{Uuidv4}}` is sent as that
  text, as today: resolution stays single-pass).
- User-defined functions, more functions than the three above, namespaced functions.
- Colour editing in Preferences.

## Anti-goals

- A function name that could ever be read as a variable, or the reverse.
- Any function that reaches outside the request's own data (files, network, environment).
- A malformed or hostile placeholder (`{{Timestamp("` with no end, 10,000 arguments, a 1 MB string
  argument) that crashes, hangs, or produces a huge message.

## Constraints

- `mr_core` stays std + nlohmann/json only (UUID randomness and time formatting in std; time
  zone for `iso_local` from the C/C++ standard library).
- AGENTS.md rules: docs quote the code's messages exactly; `///` on public symbols; skins are
  untrusted input; scripts have no host access; history stores requests as typed.
- Single-pass resolution and existing variable behaviour stay byte-for-byte the same for
  snake_case names.

## Approaches

1. **Extend the core resolver (chosen).** The placeholder parser recognises function calls, a
   small function registry in `mr_core` evaluates them with a context (request path names, clock,
   random source; injectable for tests); `resolveRequest` gains a mode flag for "leave functions"
   (Copy as curl). One code path for send, curl, highlighting and scripts.
2. A pre-pass in the UI that replaces functions before variable resolution. Simpler to start, but
   highlighting, scripts and curl would each need their own copy of the parsing.
3. Functions as reserved variables pushed into the scopes. Cannot take arguments or give a new
   UUID per occurrence.

## Calls made after the builder check (controller's calls, for the maintainer to check)

1. **One instant per send.** The pre-request scripts' `Timestamp()`, the request's
   `{{Timestamp(…)}}` placeholders and an OAuth 2.0 token request made for that send all use the
   same instant, so a script can sign exactly the value a header sends. In a folder or collection
   run each request gets its own instant.
2. **No functions in OAuth 2.0 fields.** A function in an OAuth 2.0 auth field would make every
   send fetch a new token (the fields would never match the stored token). It is an error at
   Send and at Get New Access Token, with its own message; the editor marks it like other errors.
3. **`}}` ends a placeholder, also inside quotes.** A quoted argument cannot contain `}}`, so the
   shared placeholder finder (`core::findPlaceholders`, used by history masking, renames,
   OpenAPI export and the highlighters) keeps its rules; a call then reads as malformed (an
   unterminated string) and is an error.
4. **OpenAPI export keeps function placeholders as literal text** (they never become path
   parameters or server variables) and adds one export warning naming them.

## Left to the builder

- Exact message texts (one per error kind), in the existing style, quoted in the docs.
- How the context reaches the resolver (struct of the folder names from the request up to the
  collection, the instant, a random generator).
- The six colours per built-in skin (contrast ≥ 4.5:1 against the editor background) and the
  `"variables"` warning texts.
- How the suggestion list shows functions (a "Functions" group or a marker).

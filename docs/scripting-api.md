# Scripting API

Requests, folders and collections can have a **pre-request script** (runs before the request is
sent) and **tests** (run after a response arrived). Both are plain JavaScript (QuickJS-ng v0.18.0:
modern ECMAScript as that version implements it) in the *Pre-request Script* and *Tests* tabs of a
request, in a folder's or the collection's properties, or in the files described in
[file-format.md](file-format.md#scripts-and-gitignore). The results appear in the response's *Test
Results* and *Console* tabs. The API is the app's own: it is not compatible with Postman's.

A script is a global script, not a module: no `import`, no `require`, no top-level `await`
(`async` functions and promises work).

## When scripts run

- **Never** when a collection is opened, imported or edited, and never for **Copy as curl** (its
  tooltip says so). They run only when you press Send, or run a folder or collection.
- **Order**, for both hooks: collection, then the request's folders from the outermost to the
  innermost, then the request. A script that throws in a pre-request hook stops the later ones and
  the request is not sent (`Pre-request script error (<script>, line N): <message>`). Test scripts
  all run, even after one failed; a script that throws adds a failed `Script error` result.
- **Each script gets a fresh JavaScript runtime.** Nothing survives from one script to the next
  except what the API stores: `vars` (until the end of this send) and the current values of
  `env`, `collection` and `globals`.
- A request that is not sent (unresolved variable, pre-request error, Cancel during a script) does
  not run its tests and is not added to History. History records only requests that were sent.
  It still reports the `test()` results its pre-request scripts recorded.
- **Run Folder / Run Collection** (context menu of the tree) runs every request below the folder in
  the tree's display order, depth-first, with the environment that is active and the cookie jar of
  that collection and environment as they were when Run was pressed. Runs are not recorded in
  History. **Stop** marks the request in progress *Cancelled* and the rest *Not run*; edits made
  by requests that finished are kept.

## `req`

The request. In a pre-request script it is the request *as typed* (`{{placeholders}}` are still
there; they are resolved after the scripts). In tests it is the request that was sent (resolved,
authentication applied) and read-only: every setter throws `TypeError: req is read-only in tests`.
Scripts never see an OAuth 2.0 access token: the `Authorization` header the OAuth 2.0 auth adds
reads `Bearer ••••••` in tests (a header you typed yourself shows as typed).

| Member | Meaning |
|---|---|
| `req.method` | The method, e.g. `"GET"`. Assignable (pre-request). |
| `req.url` | The URL. Assignable (pre-request). |
| `req.headers.get(name)` | Value of the first enabled header called `name` (case-insensitive), or `undefined`. |
| `req.headers.set(name, value)` | Replaces every header called `name` by one enabled header (in the place of the first), or adds one. |
| `req.headers.remove(name)` | Removes every header called `name`. |
| `req.headers.all()` | Array of `{name, value}` of the enabled headers. |
| `req.body.get()` | JSON and raw bodies: the text. URL-encoded form: the encoded string of the enabled fields. Anything else (none, multipart, file): `null`. |
| `req.body.set(text)` | Sets the text. A JSON body stays JSON; any other kind becomes raw (a form gets `application/x-www-form-urlencoded`, no body gets `text/plain`). |

```js
req.method = 'POST';
req.headers.set('X-Request-Id', crypto.randomUUID());
req.body.set(JSON.stringify({ name: 'Rex', at: new Date().toISOString() }));
```

## `res` (tests only)

| Member | Meaning |
|---|---|
| `res.status` | Status code (number). |
| `res.statusText` | Reason phrase. |
| `res.headers.get(name)` | Value (case-insensitive); several headers of that name are joined with `", "`; `undefined` when absent. |
| `res.headers.all()` | Array of `{name, value}`, one per header line. |
| `res.body` | The body as text. Invalid UTF-8 shows as U+FFFD. A body larger than **half the memory limit** (32 MB at the default) throws `response body is too large for the script memory limit`. |
| `res.json()` | `JSON.parse(res.body)`; throws `SyntaxError` for HTML or other non-JSON. |
| `res.time` | Total time in milliseconds. |
| `res.timings` | `{dns, connect, tls, firstByte, total}` in milliseconds. |

```js
test('created', () => {
  expect(res.status).toBe(201);
  expect(res.json().name).toBe('Rex');
});
```

## `env`, `collection`, `globals`, `vars`, `folder`

Five variable stores with the same three methods. Names and values are strings (`set` converts its
arguments with `String`).

| Call | Meaning |
|---|---|
| `get(name)` | The effective value, or `undefined`. |
| `set(name, value)` | Sets the value for this store. |
| `unset(name)` | Removes the *current* value; the stored value (if there is one) shows again. |

| Store | What it is |
|---|---|
| `env` | The active environment. With **no active environment** `env.get` returns `undefined` and `env.set` / `env.unset` throw `Error: no environment is active`. |
| `collection` | The collection's variables. |
| `globals` | The app-level globals. |
| `vars` | Script-local: lives until the end of this send, is visible to the tests of the same send, is never saved and has no stored values. |
| `folder` | The variables of the folders above the request. `get` returns the value from the nearest folder that has one. `set` and `unset` write to the nearest folder that declares the name, else the nearest folder that already holds a local-only value for it, else (`set` only) the folder holding the request; `unset` of a name no folder holds does nothing. For a request at the top of the collection (no folder above it) or in a scratch tab, `folder.get` returns `undefined` and `folder.set` / `folder.unset` throw `Error: no folder holds this request`. |

Values set through `env`, `collection`, `globals` and `folder` are **current values**: they are
written to `*.local.yaml` (a folder's: its `folder.local.yaml`; globals: the app's `globals.yaml`), never to a tracked file, and they win over the
stored value. Setting a name that no scope declares creates a *local-only* value: it resolves in
`{{name}}`, and the environment editor shows it as an italic row with **Declare** (to make it a
real variable) and a delete command. A secret variable can be set too (its value is only ever
local). In a **scratch tab** (no collection) `collection.set` applies only for the rest of that
send and is not saved.

Variable names are snake_case, with at most one namespace before a colon (`categories:last_id`):
`^[a-z][a-z0-9_]*(:[a-z][a-z0-9_]*)?$`. `set` and `unset` on `env`, `collection`,
`globals`, `vars` and `folder` throw `Error: Variable name "<name>" is not snake_case` for any other name,
before changing anything; `get` of such a name returns `undefined`.

When a name exists in several stores, `{{name}}` takes: script-local (`vars`), the folders above
the request (nearest first), environment, collection, globals. A script sees its own edits at once; they are saved when the send ends, and
the edits of a script that threw are kept up to the error.

```js
const login = req.url.includes('/login');
if (!login && !env.get('token')) throw new Error('log in first');
env.set('last_run', new Date().toISOString());
vars.set('attempt', '1');
```

## `test` and `expect`

`test(name, fn)` runs `fn` and records a result: it passes when `fn` returns normally, fails when
it throws. If `fn` returns a promise (an `async` function) the test passes when it resolves and
fails when it rejects; a test whose promise never settles fails with `test did not finish`.
`test` also works in pre-request scripts. At most **10,000 tests per script**; the next call
throws `RangeError: too many tests in one script run`. Names are cut at 1,000 bytes and failure
messages at 4,000.

`expect(value)` returns the matchers below; `expect(value).not` has the same matchers, negated. A
failed matcher throws an `AssertionError` with a message such as `expected 404 to be 200`.

| Matcher | Passes when |
|---|---|
| `toBe(x)` | `Object.is(value, x)`. |
| `toEqual(x)` | Deep equality (below). |
| `toContain(x)` | A string contains the string `x`, or an array has an element `Object.is`-equal to `x`. Any other `value` (or a non-string `x` for a string) throws `TypeError`. |
| `toMatch(x)` | A string matches the regular expression `x` (its `g` and `y` flags are ignored), or, when `x` is not a `RegExp`, contains `String(x)` as a **substring** (not parsed as a pattern). A non-string value throws `TypeError`. |
| `toBeTruthy()`, `toBeFalsy()` | Truthiness. |
| `toBeDefined()`, `toBeUndefined()`, `toBeNull()` | `!== undefined`, `=== undefined`, `=== null`. |
| `toBeGreaterThan(n)`, `toBeGreaterThanOrEqual(n)`, `toBeLessThan(n)`, `toBeLessThanOrEqual(n)` | Comparison; both sides must be a number or bigint, otherwise `TypeError`. |
| `toHaveLength(n)` | `value.length === n`; a value without a numeric `length` throws `TypeError`. |
| `toHaveProperty(path)`, `toHaveProperty(path, v)` | The path (`'a.b[0].c'` or an array of keys) exists; with `v`, its value also deep-equals `v`. `null` and `undefined` throw `TypeError`. |

**`toEqual`** compares plain objects and arrays by own enumerable keys (symbols included), typed
arrays element by element, `DataView` and `ArrayBuffer` byte by byte, `Date` by time, `RegExp` by
source and flags, `Map` by deep-equal keys and values, `Set` by deep-equal members (each member
matches one member of the other set), `Error` by `name` and `message`, boxed primitives by value,
`NaN` equal to `NaN`, `0` not equal to `-0`; objects with different prototypes or different kinds
are never equal; cycles are handled. Functions are equal only if identical.

```js
test('list of pets', () => {
  const pets = res.json();
  expect(pets).toHaveLength(2);
  expect(pets[0]).toHaveProperty('name', 'Rex');
  expect(res.headers.get('content-type')).toMatch(/json/);
  expect(res.status).not.toBe(500);
});

test('fast enough', async () => {
  expect(res.time).toBeLessThan(500);
});
```

## `console`

`console.log`, `.info`, `.warn` and `.error` write to the *Console* tab (arguments joined with
spaces; objects as JSON text). A line is cut at 10,000 bytes; after 1,000 lines per script one
`… console output truncated` line is added and the rest is dropped. The tab can copy its text.

```js
console.log('status', res.status);
```

## `crypto` and `base64`

All arguments must be **strings** (anything else throws `TypeError`); the text is hashed as UTF-8.
Results are lowercase hexadecimal.

| Call | Result |
|---|---|
| `crypto.md5(text)`, `crypto.sha1(text)`, `crypto.sha256(text)`, `crypto.sha512(text)` | The digest as hex. |
| `crypto.hmac(algorithm, key, text)` | HMAC as hex; `algorithm` is `'md5'`, `'sha1'`, `'sha256'` or `'sha512'` (any case), otherwise `TypeError: unknown algorithm`. |
| `crypto.randomUUID()` | A random version 4 UUID. |
| `base64.encode(text)` | Standard base64 (RFC 4648) with padding of the UTF-8 text. |
| `base64.decode(text)` | The text for standard base64. **Strict**: padding is required and whitespace is not allowed; anything else throws `Error: invalid base64`. Bytes that are not UTF-8 show as U+FFFD. |

```js
const sig = crypto.hmac('sha256', env.get('secret') ?? '', req.body.get() ?? '');
req.headers.set('X-Signature', sig);
req.headers.set('Authorization', 'Basic ' + base64.encode('user:pass'));
```

`Date`, `Math`, `JSON`, `RegExp`, `Map`, `Set`, `Promise` and the other standard built-ins are
those of QuickJS. There is no `setTimeout`, so a script cannot wait.

## Functions

The same functions as `{{Uuidv4}}`, `{{ParentDir(n)}}` and `{{Timestamp("format")}}` in placeholders
are globals, available in pre-request scripts and tests:

| Call | Result |
|---|---|
| `Uuidv4()` | A new random version 4 UUID at every call. Takes no arguments. |
| `ParentDir(n)` | The tree name of the folder `n` above the request (`0` = the folder holding it; the collection itself is the top folder). `n` is a whole number from 0 to 999999999. |
| `Timestamp(format)` | The instant of this send in `format`: `"http_date"`, `"iso"`, `"iso_ms"`, `"iso_local"`, `"date"`, `"unix"` or `"unix_ms"`. No argument means `"unix"`. |

Every `Timestamp` of one send gives the same instant. JavaScript numbers are accepted as numbers
only when they are whole and from 0 to 999999999; strings are accepted as strings; any other
argument (or too many) fails with the function's own "takes ..." reason. A failing call throws an
`Error` whose message is the reason:

- `Uuidv4 takes no arguments`
- `ParentDir takes one number, for example ParentDir(0)`
- `ParentDir needs a request in a collection`
- `ParentDir(<n>) is above the collection`
- `Timestamp takes one format, for example Timestamp("iso")`
- `Unknown Timestamp format "<f>"; use http_date, iso, iso_ms, iso_local, date, unix or unix_ms`
  (in `<f>` control characters become spaces, and it is cut at 60 characters with `…`)

```js
req.headers.set('X-Request-Id', Uuidv4());
req.headers.set('X-Folder', ParentDir(0));
req.headers.set('Date', Timestamp('http_date'));
```

The functions only read the folder names and the clock of the send; they give scripts no host
access. When the host gives no context (`PreRequestInput::functions` and `TestsInput::functions`
default-constructed), `ParentDir` throws `ParentDir needs a request in a collection` and
`Timestamp` uses the time the run starts.

## Limits

Every script run (one script, not a whole send) is limited to **5 seconds** of wall time and
**64 MB** of memory: the JavaScript heap plus what the script makes the app keep (variables set
with `env`/`collection`/`globals`/`vars`, the request it changed, test results, also from the
earlier scripts of the same send). Host memory counts across the pre-request scripts of one send
and across its test scripts, not from the pre-request scripts to the tests. Repeated `set`s of one
name keep only the last value. Change them in **Tools › Preferences** (1–300 s, 8–1024 MB).

| What happened | Message |
|---|---|
| Time ran out | `Script stopped after 5 s (limit in Tools › Preferences)` |
| Memory ran out | `Script ran out of memory (64 MB limit)` |
| Infinite recursion | `InternalError: stack overflow` |
| A host function failed | `InternalError: host function failed` (ends the run; cannot be caught) |
| Cancel (Send pressed again, or Stop in a run) | `Cancelled` |
| A promise was rejected and nobody handled it | `Unhandled promise rejection: <reason>` ends the run with an error |
| A value that is not an `Error` was thrown | `Uncaught <value>`: `Uncaught 42`, `Uncaught {"a":1}` |

A thrown or rejected value that is not an `Error` is shown as itself (a primitive) or as JSON (plain
objects and arrays of data). No script code runs to describe it: an object with getters, `toJSON`,
a cycle, a bigint or a class shows as `Uncaught exception (non-Error object)` (or
`Unhandled promise rejection: (non-Error object)`).

- A timeout or a cancel **cannot be caught** by `try`/`catch`; the script just stops.
- After the memory limit is hit the run ends **even if the script caught the error**.
- Residual limit: the time limit and Cancel are checked every few built-in calls, so a loop of long
  calls that allocate nothing stops a few dozen calls late (with a 1 s limit,
  `for(;;) s.indexOf('y')` stops after about 1.1 s over a 3 MB string, 2.7 s over 30 MB and 6 s over
  60 MB), and one single call (a huge regular expression match or sort) runs until it returns.
  `crypto` and `base64` work natively: a digest or base64 of a very large string is not counted
  against the memory limit.
- The response body is also refused above half the memory limit (see `res.body`).

## Sandbox

A script has no file system, no network, no process access, no modules, no timers and no way to
reach anything of the app but the API above (`require`, `process`, `fetch`, `XMLHttpRequest`,
`setTimeout` and `WebAssembly` are `undefined`; `import()` is rejected). The only network access
is the user's own request, sent by the app. Opening a collection from someone else runs nothing.
A pre-request script can change where a request goes (req.url) and what it carries. Read the scripts
of a collection you received before you send its requests.

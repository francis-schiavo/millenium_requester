# Scripting tutorial

Scripts are short pieces of JavaScript that run around a request. With them you can check that a
response is right (tests), save a value from one response and use it in the next request, add a
header or a signature before a request goes out, and print what is going on. This tutorial builds
those up step by step. Every detail is in the [Scripting API](../scripting-api.md) reference.

## Where scripts go

![The Tests tab of a request with a test script, and the response it checked below](images/scripting-tests-tab.png)

Each request has two script tabs:

- **Pre-request Script** runs just before the request is sent. It can change the request.
- **Tests** runs after the response arrived. It checks the response and can save values.

Folders and the collection have the same two tabs in their **Properties...**; their scripts run for
every request below them (collection first, then folders, then the request).

Above each script editor, the **Insert example** button offers ready-made scripts. Choosing one
puts its text at the cursor; it does not run it. The examples in this tutorial are the same ones,
under the same titles.

Scripts run only when you press **Send** or run a folder or collection (**Run Folder...**,
**Run Collection...**). They never run when you open, import or edit a collection, and never for
Copy as curl. See [When scripts run](../scripting-api.md#when-scripts-run).

## Your first test

Open a request, go to its **Tests** tab and insert this example:

### Check the status

```js
// Pass when the server answered 200
test('status is 200', () => {
  expect(res.status).toBe(200);
});
```

Press Send. The response's **Test Results** tab now shows `status is 200` as passed. If the server
answers something else, the test fails with a message such as `expected 404 to be 200`.

`test(name, fn)` records one result: it passes when `fn` finishes and fails when it throws.
`expect(value)` gives you checks such as `toBe`, `toEqual`, `toContain` and `toBeLessThan`; each
has a `.not` form. The full list is in [test and expect](../scripting-api.md#test-and-expect).

One script can hold several tests:

```js
test('the answer is JSON', () => {
  expect(res.headers.get('content-type')).toMatch(/json/);
  expect(res.status).not.toBe(500);
});
```

### Check the response time

```js
// Fail when the response took 500 ms or more
test('responds in under 500 ms', () => {
  expect(res.time).toBeLessThan(500);
});
```

`res.time` is the total time in milliseconds; `res.timings` has the phases.

## Read the JSON body

`res.body` is the body as text, and `res.json()` parses it as JSON.

### Read a JSON field

```js
// Parse the JSON body and check one of its fields
test('body has an id', () => {
  const body = res.json();
  expect(body).toHaveProperty('id');
  console.log('id is', body.id);
});
```

`toHaveProperty` also takes a path and a value: `expect(body).toHaveProperty('items[0]', 1)`
checks the first element of `items`. If the body is not JSON (an HTML error page, for example),
`res.json()` throws a `SyntaxError` and the test fails. Everything about `res` is in
[res](../scripting-api.md#res-tests-only).

```js
test('items is a list of two', () => {
  const body = res.json();
  expect(body.items).toHaveLength(2);
  expect(body).toHaveProperty('items[0]', 1);
});
```

## Save a value into a variable

Often one request returns something the next one needs, such as the id of what it created. A
test script can save it into a variable of the active environment:

### Save a value into a variable

```js
// Keep the id from the response; later requests use it as {{user_id}}
env.set('user_id', res.json().id);
```

`env.set` needs an active environment: pick one in the **Environment:** list first (see
[Variables and environments](04-variables-and-environments.md)). With `No environment`, the script
fails with `Error: no environment is active`. Use `collection.set` to save into the collection
variables instead, or `globals.set` for the globals.

Values set with `env` and `collection` are saved as the variable's *current value*, in the
collection's `*.local.yaml` files and never in a tracked file (`globals.set` saves into the app's
own globals file). Variable names must be snake_case (`user_id`, not `userId`).

## Use it in the next request

Now any request can use the saved value as a placeholder. Type it into the URL of the next
request:

```text
{{base_url}}/users/{{user_id}}
```

Send that request after the first one and it goes to the id the first one returned. A token works
the same way:

### Chain a token to the next request

```js
// Save the token from the response; the next request sends {{auth_token}}
test('response has a token', () => {
  const token = res.json().token;
  expect(token).toBeDefined();
  env.set('auth_token', token);
});
```

Put this in the Tests tab of your login request. Declare `auth_token` as a **Secret** variable in
the environment, so the Environments dialog masks it. In the requests that need the token, set the
Auth tab to **Bearer token** with **Token:** `{{auth_token}}`, or better, set it once on their
folder (see [Auth](05-auth.md)).

To read a variable in a script, use `env.get('name')` (or `collection.get`, `globals.get`). It
returns `undefined` when the name has no value. See
[env, collection, globals, vars, folder](../scripting-api.md#env-collection-globals-vars-folder).

## Change the request before it is sent

A pre-request script sees the request as you typed it, as `req`, and can change it. The changes
apply to this send only; your saved request stays as it is.

### Set a header

<!-- pre-request -->
```js
// Add a header to this request before it is sent
req.headers.set('X-Request-Id', crypto.randomUUID());
```

The functions `Uuidv4()`, `ParentDir(n)` and `Timestamp(format)` are also available, for example
`req.headers.set('Date', Timestamp('http_date'))`; see [Functions](../scripting-api.md#functions).

### Set a variable

<!-- pre-request -->
```js
// Store a value in the active environment; requests use it as {{run_started}}
env.set('run_started', new Date().toISOString());
```

The request's `{{placeholders}}` are filled in after the pre-request scripts, so a variable that a
script sets is used in this very request.

A value you need only during this send goes into `vars`. It is never saved, wins over every other
scope, and the tests of the same send can read it:

<!-- pre-request -->
```js
vars.set('attempt', '1');
console.log('sending', req.method, req.url, 'attempt', vars.get('attempt'));
```

More about `req` (method, URL, headers, body) is in [req](../scripting-api.md#req).

## Sign a request

Some APIs want a signature of the body, made with a shared key. Create a **secret** variable
`signing_key` in your environment, put the key in its current value, and insert this into the
Pre-request Script tab:

### Sign with HMAC

<!-- pre-request -->
```js
// Sign the body with HMAC-SHA256 under the signing_key variable
const signature = crypto.hmac('sha256', env.get('signing_key') ?? '', req.body.get() ?? '');
req.headers.set('X-Signature', signature);
```

The request goes out with an `X-Signature` header that holds the HMAC-SHA256 of the body in hex.
`env.get('signing_key') ?? ''` means: the key, or an empty text when the variable is not set. So
when `signing_key` has no value, the request is signed with an empty key, which the server will
reject. If you would rather not send at all, stop the script instead:

<!-- pre-request -->
```js
const key = env.get('signing_key');
if (key === undefined) throw new Error('set signing_key first');
req.headers.set('X-Signature', crypto.hmac('sha256', key, req.body.get() ?? ''));
```

A pre-request script that throws stops the send, and the response pane shows
`Pre-request script error (<script>, line N): <message>`. `crypto` also has `md5`, `sha1`,
`sha256`, `sha512` and `randomUUID`, and `base64` encodes and decodes; see
[crypto and base64](../scripting-api.md#crypto-and-base64).

## Find out what is going on

`console.log` (and `console.info`, `.warn`, `.error`) write to the response's **Console** tab.
Objects are written as JSON:

```js
console.log('status', res.status, res.statusText);
console.log('content type', res.headers.get('content-type'));
console.log('body', res.json());
```

When something goes wrong:

- A test that fails shows its message in **Test Results**.
- A test script that throws outside a `test()` adds a failed `Script error` result with the error
  message. The other test scripts still run.
- A pre-request script that throws stops the request (see above).

A line is cut at 10,000 bytes, and after 1,000 lines a script's output ends with
`… console output truncated`. See [console](../scripting-api.md#console).

## What scripts cannot do

Scripts run in a sandbox. They have no access to files, the network, other programs, modules or
timers: there is no `require`, `fetch`, `XMLHttpRequest` or `setTimeout`. The only request that
goes out is the one you send. Scripts also never see an OAuth 2.0 access token: in tests, the
`Authorization` header that OAuth 2.0 adds reads `Bearer ••••••`. See
[Sandbox](../scripting-api.md#sandbox).

Opening a collection never runs its scripts. Still, read the scripts of a collection you received
before you send its requests: a pre-request script can change where a request goes.

## Limits

Each script may run for **5 seconds** and use **64 MB** of memory. A script that takes longer
stops with `Script stopped after 5 s (limit in Tools › Preferences)`; one that uses too much
memory stops with `Script ran out of memory (64 MB limit)`. You can change both in
**Tools › Preferences…** (1 to 300 seconds, 8 to 1024 MB). Every limit and message is listed in
[Limits](../scripting-api.md#limits).

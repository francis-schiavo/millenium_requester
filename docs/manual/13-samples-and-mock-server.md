# Samples and the mock server

The app comes with a sample collection: 25 requests that show requests, bodies, auth, variables,
scripts, cookies and redirects, each with a test that checks the answer. They all send to the
*mock server*, a small server built into the app that runs on your own computer. Start it, send
the samples, and change them to see what happens; nothing leaves your machine.

## Open the sample collection

1. Choose **File › Open Sample Collection...**.
2. Pick an empty folder, or create one in the dialog. The samples are copied into it and opened.
   A folder that already holds files (even hidden ones) is refused with
   `Choose an empty folder for the samples`, and nothing is written.
3. The first sample, **GET a JSON document**, opens in a tab and the `Mock server` environment
   is active. The status bar says
   `Opened the sample collection; start Tools › Mock Server to send its requests`
   (or `Opened the sample collection` when the mock server already runs).

The copy is an ordinary collection: edit it, add requests, put it in git. Choosing **Open Sample
Collection...** again makes a fresh copy in another empty folder; it never touches an earlier one.

## What each folder shows

Each request explains itself in the first lines of its test script (the **Tests** tab). Send
it, then look at **Test Results** under the response.

| Folder | Requests | What it shows |
|---|---|---|
| **1 Basics** | GET a JSON document, POST / PUT / PATCH with a JSON body, DELETE, A 404 status | Methods, the response view, and that a test can expect an error status. |
| **2 Query params and headers** | Query parameters, Request headers | The **Params** table kept in sync with the URL; a header row that is unticked is kept but not sent. |
| **3 Bodies** | JSON body, URL-encoded form, Multipart form, Raw text body | Every body kind, and what the server received. |
| **4 Auth** | Basic auth, Bearer token, API key, OAuth 2.0 Client Credentials, OAuth 2.0 Authorization Code | Each auth kind; see [Try OAuth 2.0 with the mock](#try-oauth-20-with-the-mock). |
| **5 Variables and scripts** | Create a pet, Get the pet, Pre-request script | A test script saves the new pet's id in `pet_id`; the next request uses `{{pet_id}}`. A pre-request script adds a header. |
| **6 Cookies and redirects** | Set a cookie, Read the cookies, Delete the cookie, Follow redirects, Do not follow redirects | The collection's cookie jar (**Tools › Cookies…**) and the **Follow redirects** option. |

Every URL starts with `{{base_url}}`. The `Mock server` environment sets it to
`http://127.0.0.1:8086`, and the collection has the same value, so the URLs work with no
environment active too. Only **5 Variables and scripts** needs the environment: **Create a pet**
saves `pet_id` in it (`env.set` fails when no environment is active) and **Get the pet** reads it.
Run a whole folder with **Run Folder...** to see the tests of every request at once
([Run Folder and Run Collection](07-run-folder.md)).

## Start the mock server

Choose **Tools › Mock Server**. The menu item is ticked and the status bar shows
`Mock server: http://127.0.0.1:8086`. Choose it again to stop the server.

The mock server is off when the app starts, never starts by itself, and stops when you quit. A
request still waiting on it when you stop it (a `/delay`, say) gets `503`. While it is stopped, a
sample gives `Could not connect to 127.0.0.1: …` in the response pane: start the server and send
again.

## Change the port

The mock server listens on port 8086. To use another, open **Tools › Preferences…** and change
**Mock server port:** (1024 to 65535; see [Preferences](10-skins-and-preferences.md#preferences)).
The new port is used the next time you start the server. Then change `base_url` in the
`Mock server` environment (**Environment › Manage Environments…**) to the same port, for example
`http://127.0.0.1:9090`, or the samples keep sending to 8086.

## Routes

Every route answers every method (`GET`, `HEAD`, `POST`, `PUT`, `PATCH`, `DELETE`, `OPTIONS`,
`TRACE`) unless the table says otherwise; `HEAD` works wherever `GET` does. Any other path gets
`404` with a JSON body whose `routes` lists the routes below, written the same way.

| Route | Methods | Answer | Limit |
|---|---|---|---|
| `/anything`, `/anything/{path}` | all | A JSON echo of the request: `method`, `url`, `args` (the query), `headers`, `body`, `json` (the body parsed, for a JSON content type), `form` (form and multipart text fields) and `files` (multipart file parts). | |
| `/status/{code}` | all | That status; an error status has `{"error":"<reason>"}` as its body. | 100 to 599 |
| `/delay/{s}` | all | The `/anything` echo after `s` seconds. At most 4 wait at once: another one gets `503` with `{"error":"Too many delayed requests at once (at most 4); try again later"}` at once. | 0 to 10 |
| `/bytes/{n}` | all | `n` bytes of `application/octet-stream`, the same bytes every time. | 0 to 1048576 (1 MB) |
| `/json`, `/xml`, `/html` | all | A fixed document of that type. | |
| `/basic-auth/{user}/{pass}` | all | `200` when the Basic auth user name and password match the path, else `401`. | |
| `/bearer` | all | `200` with the token for any `Authorization: Bearer <token>`, else `401`. Any token is accepted, not only one from `/oauth/token`. | |
| `/api-key` | all | `200` for the header `X-API-Key: mock-key`, `403` for another key, `401` without the header. | |
| `/cookies` | all | The cookies the app sent, as `{"cookies": {...}}`. | |
| `/cookies/set?{name}={value}` | all | `302` to `/cookies`, setting each cookie in the query. | |
| `/cookies/delete?{name}` | all | `302` to `/cookies`, expiring each cookie named in the query. | |
| `/redirect/{n}` | all | `302` to `/redirect/{n-1}`; `/redirect/1` goes to `/anything`. | 1 to 10 |
| `/redirect-to?url={path}` | all | `302` to that path. Only a path on the mock server, such as `/json`; a full URL gets `400`. | |
| `/oauth/authorize` | `GET` | The OAuth 2.0 login page, except that it approves at once: `302` back to the app with a code. | |
| `/oauth/token` | `POST` | An OAuth 2.0 token: `expires_in` 3600, `token_type` `Bearer`. | |
| `/pets` | `GET`, `POST` | `GET` lists the pets; `POST` a JSON object with a `name` (and an optional `tag`) adds one: `201` with `Location: /pets/<id>`. | 1000 pets |
| `/pets/{id}` | `GET`, `PUT`, `DELETE` | Reads, replaces or deletes one pet; an unknown id gets `404` (`No pet with id <id>`). | |

A pet `name` is 1 to 200 characters, a `tag` at most 200. The pets are kept in memory only: every
start of the server begins with none, and ids start at 1 again. With 1000 pets, adding another
gives `409` (`The mock server holds at most 1000 pets; delete some or restart it`).

Bad input gets a `4xx` with a JSON body `{"error":"..."}` that says what is wrong, for example
`The delay must be a whole number of seconds from 0 to 10`. Also refused:

- a request body over 1 MB: `413` (`The request body is larger than 1 MB`);
- a body sent in chunks (`Transfer-Encoding: chunked`) instead of with a `Content-Length`: `411`
  (`Send a Content-Length; chunked bodies are not accepted`), and the connection is closed (a
  `POST`, `PUT` or `PATCH` with neither header has no body);
- JSON nested deeper than 64 levels: `400` (`JSON nested deeper than 64 levels`);
- a method the server does not know, such as `PROPFIND`: `400` (`Bad Request`).

## Try OAuth 2.0 with the mock

The mock server knows one OAuth 2.0 client: **Client ID:** `mock-client`, **Client Secret:**
`mock-secret`. The two samples in **4 Auth** are set up with it; to try your own, set an
OAuth 2.0 auth with these values, **Token URL:** `{{base_url}}/oauth/token` and, for
Authorization Code, **Auth URL:** `{{base_url}}/oauth/authorize`. How OAuth 2.0 works in the app
is in [Auth](05-auth.md#oauth-20).

- **Client Credentials:** press Send. The app fetches a token from `/oauth/token` by itself and
  sends it to `/bearer`, which shows it back.
- **Authorization Code (PKCE):** press **Get New Access Token** in the Auth tab. Your browser opens
  the mock's `/oauth/authorize`, which asks nothing and sends the browser straight back to the app.
  The token is saved; then press Send. The **Callback URL:** is
  `http://127.0.0.1:0/callback`, so the app picks a free port for the reply.

Tokens last 3600 seconds (an hour); the mock issues refresh tokens for Authorization Code, so the
app renews the token by itself. The mock forgets its codes and refresh tokens when it stops. A
saved access token still works after a restart (`/bearer` accepts any token), but once it expires
the refresh is refused and Send stops with `No access token: press Get New Access Token in the
request auth`: press **Get New Access Token** again. Client Credentials needs nothing: Send
fetches a new token by itself. A wrong client id or secret is refused with `Token request failed:
invalid_client: The mock server's client is mock-client with the secret mock-secret`.

## What the mock server does not do

- It listens on `127.0.0.1` only: other computers cannot reach it.
- It runs no scripts, reads and writes no files, and makes no connections of its own. Everything
  it keeps (pets, codes, tokens) is in memory and is gone when it stops.
- It speaks plain `http://`, not `https://`.

## When something goes wrong

| Message | What to do |
|---|---|
| `Port 8086 is in use; change it in Preferences` | Another program, or a second copy of the app, uses the port. The message appears in a box and on the status bar, and **Tools › Mock Server** stays unticked. Pick another **Mock server port:** and change `base_url` to match; see [Change the port](#change-the-port). |
| `Port 80 needs administrator rights; change it in Preferences` | Ports below 1024 need administrator rights. Pick a **Mock server port:** above 1024 and change `base_url` to match. |
| `Cannot start the mock server: <reason>` | The server could not start for another reason, named in the message. |
| `Choose an empty folder for the samples` | **Open Sample Collection...** needs a folder with nothing in it. Pick or create an empty one. |
| `Choose an empty folder for the samples (it holds .samples-<random> from an earlier attempt; delete it first)` | An earlier copy into this folder was interrupted and left its working folder (`.samples-<random>`) behind (the message names it). Delete that folder, or pick another empty one. |
| `Could not copy the samples: <reason>` | The copy failed, for example in a folder you cannot write to. The files it copied are removed again; anything else in the folder stays. Pick another folder. |
| `Could not connect to 127.0.0.1: …` | The mock server is not running, or runs on another port than `base_url`. Start it with **Tools › Mock Server**, or fix the port. |

On macOS and Windows the mock server can start on a port that another program already holds for
all addresses (`0.0.0.0`): no "in use" message appears, and the mock takes that program's local
traffic on the port. If the other program stops getting requests from your computer while the mock
runs, or the samples get answers that are not the mock's, stop the mock server and give it another
port.

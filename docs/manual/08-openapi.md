# OpenAPI import and export

Many APIs describe themselves in an OpenAPI file (often called `openapi.yaml` or `swagger.json`).
Import turns such a file into a collection with one request per operation, so you do not type them
by hand. Export goes the other way: it writes your collection as an OpenAPI file you can give to
others. This chapter walks through both; the exact rules are in the
[OpenAPI reference](../openapi.md).

## Import a file

1. Choose **File › Import OpenAPI…** (or **Import OpenAPI…** on the toolbar).
2. **Source**: press **Browse…** and pick an OpenAPI 3.0 or 3.1 file, YAML or JSON. The app reads
   it and says `Reading…` while it does.
3. **Preview**: the API's title and version, how many requests and folders it will make, and the
   **Warnings:** about what it skipped.
4. **Destination**: choose one of
   - **New collection in:** an empty folder (or one that does not exist yet). The app never writes
     into a folder that holds anything else.
   - **Into the open collection**: adds the requests to the collection you have open, in one
     save. Variables the collection already has keep their values.
5. Finish. The new requests appear in the tree.

Import only reads files: it never sends a request, never fetches a URL and never runs a script.
There is no import from a URL; download the file first. A Swagger 2.0 file is refused with
`Swagger 2.0 is not supported; convert the file to OpenAPI 3 first`.

## What you get

- Each **tag** becomes a folder and each **operation** a request in it, named from its summary
  (else its `operationId`).
- Each **server** becomes an environment with a `base_url` variable, and request URLs start with
  `{{base_url}}`. Pick the server in the **Environment:** list.
- Path parameters become variables: `/pets/{petId}` becomes `{{base_url}}/pets/{{pet_id}}`, with
  a collection variable `pet_id` for you to fill in. Variable names are always snake_case.
- Bodies get an example built from the spec.
- **Security** becomes the collection's Auth (an operation with other security gets its own):
  Bearer, Basic, API key or OAuth 2.0. No credential is stored: the auth fields hold variables
  without a value, and `bearer_token`, `password`, `api_key` and `client_secret` are **secret**
  variables, so you set your own values and they never go into git; see
  [Keep secrets out of git](04-variables-and-environments.md#keep-secrets-out-of-git).

The whole mapping is in [What is imported](../openapi.md#what-is-imported).

## Warnings

Import goes on when part of a file cannot be used and lists what it left out on the Preview page,
for example `Cookie parameter "session" is not imported` or `No servers; set base_url`. Read them
and fix those requests by hand. Every message is in [Warnings](../openapi.md#warnings).

A file may point to other files (`$ref`). Import follows them only inside the folder of the file
you chose, never to a URL or outside it; see
[References and files](../openapi.md#references-and-files).

## Export a collection or folder

1. Choose **File › Export…**, **Export…** on the toolbar, or right-click a collection or folder in
   the tree and choose **Export…**.
2. Pick the **Format:** `YAML` or `JSON` and press **Export…**. (The third format,
   `Collection (zip)`, is not OpenAPI: see
   [Share it as a zip](03-collections-and-files.md#share-it-as-a-zip).)
3. Choose where to save. The file name starts as `<slug>.openapi.yaml` (or `.json`): the
   folder's slug, or the slug of the collection name, so the collection "Pets API" gives
   `pets-api.openapi.yaml`. You are asked before an existing file is replaced.

The file is OpenAPI 3.1. Folders become tags, and the stored values of the variable a URL
starts with (such as `{{base_url}}`) become servers, one per environment. When something cannot be
exported the app says `Exported to <file>, but not everything could be exported:` and lists why.

## Export keeps your secrets

Export never writes a secret value, an auth value (password, token, API key, client secret), a
current value, a user name and password in a URL, or the value of a field whose name looks like a
credential (`password`, `token`, `api_key`, `Authorization`, ...). One exception: a **Raw** body,
or a JSON body that is not valid JSON, is written as you typed it, because export cannot tell what
in it is a credential. Check those before you share the file. See
[Credentials](../openapi.md#credentials).

## Import, then export again

Requests, folders (one level), parameters, headers, bodies, servers and auth kinds survive a round
trip. Scripts, options, variable values, nested folders and disabled rows do not; see
[Round trip](../openapi.md#round-trip).

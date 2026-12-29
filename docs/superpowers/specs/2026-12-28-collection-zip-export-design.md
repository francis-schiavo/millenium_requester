# Collection zip export: design

## Intent

Share a collection without git: Export writes a `.zip` that holds the collection folder, minus
everything that belongs to the user alone. The receiver unzips it and opens it with Open
Collection.

## Goals

- Export dialog `Format:` gains `Collection (zip)` next to `YAML` and `JSON`; it saves
  `<slug>.zip` (the save dialog confirms an overwrite and adds `.zip` to a name without one).
- The zip holds what `storage::writeNewCollection` writes for a copy of the open model:
  `collection.yaml`, `.gitignore`, `folder.yaml`s, `*.request.yaml`, scripts, `environments/`.
  Unsaved edits are included, as in the OpenAPI export.
- Credentials are left out:
  - no `*.local.yaml` (current values, secret values, OAuth tokens): `writeNewCollection`
    writes none, and secret variables have no stored value;
  - typed credentials are emptied, by the history rule (`docs/history.md`): the auth password,
    bearer token, API key value, OAuth 2.0 client secret and client key passphrase, and the value
    of an `Authorization`, `Proxy-Authorization` or `Cookie` request header. A value made only of
    `{{placeholders}}` (`Bearer {{token}}`) is kept. This applies to every request and to the
    auth and settings of every folder and the collection.
- A folder export makes a collection named after the folder: the original collection's
  variables, environments, auth and settings, with only that folder (its own auth, settings and
  scripts kept) as its single top-level item.

## Non-goals

- Import of a zip (the receiver unzips by hand). Can come later.
- Files the app did not write (README, notes, files it cannot read) are not in the zip.
- No dropping of credential-looking names elsewhere (query params, body members); only the
  history rule above.
- No encryption of the zip.

## Anti-goals

- A typed secret or any `*.local.yaml` content ending up in the zip.
- Changing anything in the open collection or on disk outside the chosen zip file.

## Approaches

- **A. Build from the open model (picked).** Copy the model, redact, write with
  `writeNewCollection` into a temporary folder, zip it, remove the temporary folder. Only files
  the app writes go in, so nothing unknown slips in.
- B. Walk the folder on disk, skip `*.local.yaml`, parse and blank YAML files. Keeps extra files,
  but files it cannot parse and unknown files may hold secrets. Rejected.
- Zip library: **miniz** (MIT, FetchContent, deflate), in `mr_storage` (no Qt). A hand-made
  stored-only writer was rejected: no compression and more format code to own.

## Constraints

- `mr_storage` stays free of Qt; the export runs on a worker thread like the OpenAPI export.
- The zip is written atomically (temp file in the same directory, then rename).
- Zip entries use `/` separators and paths relative to the collection root, under one top
  folder `<slug>/` so unzipping makes one folder.
- miniz is added to `THIRD_PARTY_NOTICES.txt`; docs (`docs/manual/03-collections-and-files.md`,
  the export chapter in `08-openapi.md` or a new section) describe the zip and what is left out.

## Left to the builder

- Where the redaction helper lives: factor the request part of `storage::redactHistoryEntry`
  into a shared function and reuse it.
- The temporary folder's location (system temp) and its cleanup on failure.
- Error and success messages, following the OpenAPI export's boxes.

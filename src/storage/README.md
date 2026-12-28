# mr_storage

**Owns:** the on-disk format of collections: YAML text for requests, folders and collections
(`format.h`), and reading, writing, creating and deleting collection directories (`store.h`). The
format is documented in [docs/file-format.md](../../docs/file-format.md).

**Must not:** include or link Qt, touch the network, or know about the UI. Depends only on `mr_core`,
yaml-cpp and miniz (static, fetched by `cmake/Dependencies.cmake`).

**Public entry points** (`include/mr/storage/format.h`, namespace `mr::storage`): `writeRequestYaml`
/ `parseRequestYaml`, `writeFolderYaml` / `parseFolderYaml`, `writeCollectionYaml` /
`parseCollectionYaml`, `writeEnvironmentYaml` / `parseEnvironmentYaml`, `writeLocalYaml` /
`parseLocalYaml`, `writeGlobalsYaml` / `parseGlobalsYaml`, `Parsed<T>`, `kFormatVersion`. Output is
deterministic; parse errors come back as a one-line message, never an exception.

**Directories** (`include/mr/storage/store.h`): `loadCollection`, `saveCollection`,
`createCollection`, `removeItemFiles`, `renameItemOnDisk`, `moveItemOnDisk`, `namesInUse`,
`environmentNamesInUse`, `saveLocal` (the `*.local.yaml` files; `saveCollection` never writes them),
`writeFileAtomically`. Nothing deletes or overwrites a file the app did not write: files that fail
to parse or read are skipped on load and never overwritten or deleted (reported in
`SaveResult::skipped`); files the model does not know are never deleted by a save, nor by a delete;
a save never writes `folder.yaml` into a non-empty directory that has none. New slugs must avoid
`namesInUse`.

**OAuth 2.0 tokens** (`tokens.h`): `loadTokens` / `saveToken` / `removeToken` (`tokens.local.yaml`
at the collection root; re-read and merged per owner and environment on every write; an unparsable
file is never overwritten).

**App-level files** (`app_data.h`): `appendHistory` / `loadHistory` / `clearHistory`
(`<dataDir>/history/history.jsonl`, one JSON entry per line, newest last; trimmed to 500 entries /
50 MB, bodies to 1 MB; unreadable lines are skipped on load and kept on trim), `loadGlobals` /
`saveGlobals` (`globals.yaml`), `loadCookieJar` / `saveCookieJar` / `cookieJarKey`
(`<dataDir>/cookies/<key>.json`; session cookies are never written, an unreadable jar is never
overwritten).

**Credentials** (`redact.h`): `redactRequestCredentials` / `redactCollectionCredentials` empty
typed credentials (auth secrets, client key passphrase, `Authorization` / `Proxy-Authorization` /
`Cookie` header values) unless made only of `{{placeholders}}`; history uses the first, the zip
the second, which also removes passwords from request and proxy URLs.

**Zip** (`archive.h`): `writeZip` (a folder into a zip, atomically), `zipSlug`, and
`exportCollectionZip` (Export's `Collection (zip)`: a redacted copy of the model written with
`writeNewCollection` into a temporary folder, zipped, the folder removed).

**Test:** `ctest --preset dev -R 'Format|Store|Environment|AppData|Tokens|Redact|Archive'` or
`build/dev/tests/mr_storage_tests` (sources in `tests/storage`). Tests touch only temp directories.

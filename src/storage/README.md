# mr_storage

**Owns:** the on-disk format of collections: YAML text for requests, folders and collections
(`format.h`), and later reading and writing collection directories. The format is documented in
[docs/file-format.md](../../docs/file-format.md).

**Must not:** include or link Qt, touch the network, or know about the UI. Depends only on `mr_core`
and yaml-cpp (static, fetched by `cmake/Dependencies.cmake`).

**Public entry points** (`include/mr/storage/format.h`, namespace `mr::storage`):
`writeRequestYaml` / `parseRequestYaml`, `writeFolderYaml` / `parseFolderYaml`,
`writeCollectionYaml` / `parseCollectionYaml`, `Parsed<T>`, `kFormatVersion`. Output is
deterministic; parse errors come back as a one-line message, never an exception.

**Test:** `ctest --preset dev -R Format` or `build/dev/tests/mr_storage_tests` (sources in
`tests/storage`). Tests touch only temp directories.

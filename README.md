# Millenium Requester

A free, open-source, fully offline desktop HTTP client: a local alternative to Postman and
Insomnia with no accounts, no cloud sync and no paywalls. It looks like a Windows 2000 desktop
(grey bevels, square buttons) and adds modern touches where they matter, above all syntax
highlighting. Built with C++20, Qt 6 Widgets and libcurl.

![Main window](docs/images/main-window.png)

## Status

Early development. Collections and scripting work: requests live in folders of readable YAML files, shown
as a tree on the left and opened in tabs on the right. Edits are saved automatically, changes
made by other programs are picked up live, and open collections and tabs come back on restart.
The app makes no network calls except your own requests.

## What works

- **Requests:** method, URL with a Params table kept in sync, headers, and every body kind (JSON,
  URL-encoded form, multipart with files, raw text with a content type, binary file).
- **Auth and options:** none, Basic, Bearer or API key (header or query), inherited from the
  folder or collection by default; follow redirects, timeout, TLS verification, client
  certificate, proxy (none, the `http_proxy` family of environment variables, or a URL), HTTP/2.
  `{{variable}}` placeholders are resolved before sending; one that has no value stops Send with
  "Unresolved variable".
- **Variables and environments:** `{{name}}` works in the URL, params, headers, body and auth fields.
  Variables come from the active environment, the collection and the app's globals (in that order
  of precedence). Each has a stored value (in the collection, shared through git) and an optional
  current value (this machine only, in `*.local.yaml`); secret variables have no stored value and
  are masked. The toolbar combo and the Environment menu switch environments (`Ctrl+E` opens the
  editor); unresolved names are red in the URL and body, resolved ones navy, with the value in the
  tooltip. A secret without a value on this machine uses the value of a lower scope (collection or
  globals) if there is one. Sending never changes a tracked file. The app keeps `*.local.yaml` out
  of git: it creates a `.gitignore` for them when the collection has none, and warns if an existing
  one does not exclude them. Renaming an environment moves its cookie jar; duplicating one copies
  neither current or secret values nor cookies.
- **Cookies:** one jar per collection and environment (scratch tabs share one), kept between runs;
  Tools › Cookies… shows and clears it.
- **History:** View › History lists the last 500 sent requests with their responses;
  double-click re-opens one ([docs/history.md](docs/history.md)).
- **Responses:** HTTP version, coloured status, time (the phases in its tooltip) and size; JSON
  pretty-printed and highlighted with a Raw toggle, hex view for binary bodies, image preview for
  `image/*`; bodies above 2 MB stay plain until you press Highlight anyway; bodies above 200 MB are
  cut with a message. Errors are shown in the response pane, and a request in flight can be cancelled.
- **Copy as curl** (Request menu, `Ctrl+Shift+C`): the request as a `curl` command, resolved like
  Send, ready to paste into bash or zsh.
- **Scripts and tests:** JavaScript before a request is sent and after the response arrives, at
  request, folder and collection level (collection first, then folders, then the request), in a
  sandbox with no file, network or process access and a time and memory limit (5 s and 64 MB by
  default; Tools › Preferences). Scripts read and edit the request, read the response, set
  variables (as current values, never in tracked files) and write `test()`/`expect()` checks that
  show in the Test Results tab, plus `console` output in the Console tab. Scripts never run when a
  collection is opened or imported, or for Copy as curl. Right-click a folder or the collection
  and choose Run Folder / Run Collection to send everything in it and see a results list. See
  [docs/scripting-api.md](docs/scripting-api.md).
- **OpenAPI:** File › Import OpenAPI… reads a 3.0 or 3.1 file (YAML or JSON) into a new collection
  or the open one; Export… writes a collection or folder as OpenAPI 3.1. Credentials are never
  stored or exported. See [docs/openapi.md](docs/openapi.md).
- **Collections:** see above. File › Recent Collections lists the last 10 opened ones (folders that
  are gone are greyed out and can be forgotten).

Planned, in order:

1. Skins, performance hardening, packaging and releases

The full design is in [docs/superpowers/specs/2026-12-22-millenium-requester-design.md](docs/superpowers/specs/2026-12-22-millenium-requester-design.md).

## Build

Requirements: a C++20 compiler, CMake 3.28+, Ninja, Qt 6.5+ (Widgets, Concurrent, Test),
KSyntaxHighlighting (KF6), libcurl. GoogleTest, nlohmann/json and cpp-httplib are downloaded by
CMake at configure time, so the first configure needs network access.

### Debian / Ubuntu

Tested on Debian 13 (trixie). The list below is the build and runtime packages CI installs; CI
also adds `ca-certificates` and `clang-tidy`:

```sh
sudo apt-get install g++ cmake git ninja-build qt6-base-dev libkf6syntaxhighlighting-dev \
    libcurl4-openssl-dev libgl1-mesa-dev
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
./build/dev/src/app/millenium_requester
```

On releases that do not package `libkf6syntaxhighlighting-dev`, add
`-DMR_FETCH_KSYNTAXHIGHLIGHTING=ON` to the configure step to build it from source.

### Windows

1. Install Qt 6.5 or newer (MSVC 64-bit kit) with the [Qt online installer](https://www.qt.io/download-qt-installer)
   or [aqtinstall](https://github.com/miurahr/aqtinstall), and add it to `CMAKE_PREFIX_PATH`.
   Also add `<Qt>\bin` (for example `C:\Qt\6.8.0\msvc2022_64\bin`) to `PATH`, otherwise `ctest` and
   the app fail with a missing Qt DLL (0xC0000135); `windeployqt` works for the app alone.
2. Install Visual Studio with the C++ workload, CMake and Ninja.
3. Install libcurl with [vcpkg](https://vcpkg.io): `vcpkg install curl[ssl]:x64-windows`.
4. In a Visual Studio developer prompt (x64):

```bat
cmake --preset dev -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake ^
    -DMR_FETCH_KSYNTAXHIGHLIGHTING=ON
cmake --build --preset dev
ctest --preset dev
```

`MR_FETCH_KSYNTAXHIGHLIGHTING` is ON by default on Windows and macOS (there is no system
package) and OFF on Linux.

### macOS

Best effort (the CI job may fail): `brew install qt curl ninja`, then configure with
`-DCMAKE_PREFIX_PATH="$(brew --prefix qt);$(brew --prefix curl)"`.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) and [docs/architecture.md](docs/architecture.md).
AI coding agents are welcome too; start from [AGENTS.md](AGENTS.md).

## Licence

MIT, see [LICENSE](LICENSE). Qt is linked dynamically under the LGPLv3.

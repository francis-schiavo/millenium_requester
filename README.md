# Millenium Requester

A free, open-source, fully offline desktop HTTP client: a local alternative to Postman and
Insomnia with no accounts, no cloud sync and no paywalls. It looks like a Windows 2000 desktop
(grey bevels, square buttons) and adds modern touches where they matter, above all syntax
highlighting. Built with C++20, Qt 6 Widgets and libcurl.

![Main window](docs/images/main-window.png)

## Status

Early development; the latest release is v0.6.1. Collections and scripting work: requests live in
folders of readable YAML files, shown as a tree on the left and opened in tabs on the right. Edits
are saved automatically, changes made by other programs are picked up live, and open collections
and tabs come back on restart.
The app makes no network calls except your own requests and the token requests of the OAuth 2.0
auth you set up; the only servers it opens are the OAuth 2.0 login listener and the mock server you
start, both on 127.0.0.1.

## What works

- **Requests:** method, URL with a Params table kept in sync, headers, and every body kind (JSON,
  URL-encoded form, multipart with files, raw text with a content type, binary file).
- **Auth and options:** none, Basic, Bearer, API key (header or query) or OAuth 2.0, inherited
  from the folder or collection by default; follow redirects, timeout, TLS verification, client
  certificate, proxy (none, the `http_proxy` family of environment variables, or a URL), HTTP/2.
  `{{variable}}` placeholders are resolved before sending; one that has no value stops Send with
  "Unresolved variable".
- **Variables and environments:** `{{name}}` works in the URL, params, headers, body and auth
  fields. Variables come from the active environment, the collection and the app's globals (in that
  order of precedence). Each has a stored value (in the collection, shared through git) and an
  optional current value (this machine only, in `*.local.yaml`); secret variables have no stored
  value and are masked. The toolbar combo and the Environment menu switch environments (`Ctrl+E`
  opens the editor); placeholders are coloured by scope (global, collection, environment,
  local-only), with the value in the tooltip, and unresolved names are red and underlined. Typing
  `{{` (or `Ctrl+Space` inside one) lists the variables in scope to pick from. A secret without a
  value on this machine uses the value of a lower scope (collection or globals) if there is one.
  Sending never changes a tracked file. The app keeps `*.local.yaml` out of git: it creates a
  `.gitignore` for them when the collection has none, and warns if an existing one does not exclude
  them. Renaming an environment moves its cookie jar; duplicating one copies neither current or
  secret values nor cookies.
- **Functions:** `{{Uuidv4}}`, `{{ParentDir(n)}}` (a folder name from the collection tree) and
  `{{Timestamp("iso")}}` (seven formats) work wherever variables do, are offered after typing `{{`
  and are callable from scripts; Copy as curl keeps them as typed
  ([manual](docs/manual/04-variables-and-environments.md#functions)).
- **OAuth 2.0:** Client Credentials and Authorization Code with PKCE (log in in your own browser).
  Get New Access Token fetches a token; Send uses it, refreshes it, and for Client Credentials
  fetches a new one by itself. Tokens stay on this machine in `tokens.local.yaml`, never in the
  collection, the history or an export. See [docs/oauth2.md](docs/oauth2.md).
- **Cookies:** one jar per collection and environment (scratch tabs share one), kept between runs;
  Tools › Cookies… shows and clears it.
- **History:** View › History lists the last 500 sent requests with their responses;
  double-click re-opens one ([docs/history.md](docs/history.md)).
- **Responses:** HTTP version, coloured status, time (the phases in its tooltip) and size; JSON
  pretty-printed and highlighted with a Raw toggle, hex view for binary bodies, image preview for
  `image/*`; bodies above the highlight limit (2 MB by default, 1 to 8 MB in Tools › Preferences)
  stay plain until you press Highlight anyway; bodies above 200 MB are cut with a message. Errors
  are shown in the response pane, and a request in flight can be cancelled.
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
  are gone are greyed out and can be forgotten). Reorder folders and requests, or move them to
  another folder of the same collection, by drag and drop, Move Up / Move Down (`Alt+Up` /
  `Alt+Down`) or Move to Folder... in the tree's menu.
- **Samples and mock server:** File › Open Sample Collection... copies 25 sample requests (basics,
  params and headers, bodies, auth including OAuth 2.0, variables and scripts, cookies and
  redirects), each with tests, into an empty folder and opens them. Tools › Mock Server starts a
  server built into the app on 127.0.0.1 (port 8086 by default, set in Tools › Preferences) that
  answers them: echo, status, delay, auth, cookies, redirects, OAuth 2.0 and a small pets API. It
  runs no scripts, touches no files and makes no outgoing connections. See
  [the manual](docs/manual/13-samples-and-mock-server.md).
- **AI agents (MCP):** `millenium_requester --mcp <collection-dir>` lets an AI agent such as
  Claude Code build a collection (folders, requests, scripts and tests, variables, environments,
  New Resource, OpenAPI import) through the app's own code, and check its scripts in the sandbox.
  It never sees or stores credentials or variable values. It sends requests only when you turn on
  Tools › Preferences › Let AI agents send requests. See [docs/mcp.md](docs/mcp.md).
- **Skins:** View › Skin switches between Windows 2000 (the default), Modern Light, Modern Dark and
  High Contrast without a restart; the code editors' colours follow the skin, and so do the colours
  of the method words in the collection tree, the request tabs and History. You can add your own
  skins as folders with a `skin.json` ([docs/skins.md](docs/skins.md)). Font and size are set in
  Tools › Preferences, independently of the skin.

## Manual

The user manual is built into the app: **Help › User Manual** (or `F1`) opens it, with contents,
search and the reference pages, and works offline. The same pages are in
[docs/manual/](docs/manual/index.md).

## Planned

Still to do:

1. GitHub Pages or a wiki documenting the features (Plan 8, deferred).

Known bugs and smaller items are in [docs/backlog.md](docs/backlog.md).

The full design is in
[docs/superpowers/specs/2026-12-22-millenium-requester-design.md](docs/superpowers/specs/2026-12-22-millenium-requester-design.md).

## Download

Packages for Linux and Windows are on the
[Releases page](https://github.com/francis-schiavo/millenium_requester/releases):

| File | For |
|---|---|
| `Millenium_Requester-<version>-x86_64.AppImage` | Linux x86_64 with glibc 2.35 or newer (Ubuntu 22.04, Debian 12 and later) |
| `millenium-requester-<version>-linux-x86_64.tar.gz` | The same, unpacked; run `AppRun` |
| `millenium-requester-<version>-windows-x64.zip` | Windows 10/11 x64, portable; run `millenium_requester.exe` |
| `millenium-requester-<version>-windows-x64-setup.exe` | Windows installer (per user, no administrator rights) |
| `SHA256SUMS` | Checksums of the files above |

Check the download against `SHA256SUMS`. On Linux, in the download folder:

```sh
sha256sum --check --ignore-missing SHA256SUMS
```

On Windows, run `Get-FileHash <file> -Algorithm SHA256` in PowerShell and compare the hash with the
line for that file in `SHA256SUMS`.

On Linux, make the AppImage executable and run it:

```sh
chmod +x Millenium_Requester-*-x86_64.AppImage
./Millenium_Requester-*-x86_64.AppImage
```

It runs on X11 and, through XWayland, on Wayland desktops; it opens as a native Wayland window
with `QT_QPA_PLATFORM=wayland`, or when X11 cannot start (see
[X11 or Wayland](docs/manual/12-limits-and-troubleshooting.md#on-linux-x11-or-wayland)). If it
cannot mount itself (no FUSE on the system), run it with `--appimage-extract-and-run`, or use the
tar.gz.

The binaries are not signed. On Windows, SmartScreen shows "Windows protected your PC" the first
time; choose **More info**, then **Run anyway**. Do this only for a file whose checksum matches.

The app keeps its own data outside the program folder, so replacing or removing the program keeps
it. Collections stay wherever you put them.

| | Settings (skin, font, recent and open collections, limits) | Config folder (globals, skins) | Data folder (history, cookie jars) |
|---|---|---|---|
| Linux | `~/.config/MilleniumRequester/Millenium Requester.conf` | `~/.config/MilleniumRequester/Millenium Requester/` | `~/.local/share/MilleniumRequester/Millenium Requester/` |
| Windows | registry key `HKEY_CURRENT_USER\Software\MilleniumRequester\Millenium Requester` | `%LOCALAPPDATA%\MilleniumRequester\Millenium Requester\` | `%APPDATA%\MilleniumRequester\Millenium Requester\` |
| macOS | a `com.milleniumrequester.*.plist` file in `~/Library/Preferences/` | `~/Library/Preferences/MilleniumRequester/Millenium Requester/` | `~/Library/Application Support/MilleniumRequester/Millenium Requester/` |

Settings use Qt's `QSettings` in its native format; the folders are Qt's `AppConfigLocation` and
`AppDataLocation` (on Linux they follow `$XDG_CONFIG_HOME` and `$XDG_DATA_HOME`). How releases are
made is in [docs/releasing.md](docs/releasing.md).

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

1. Install Qt 6.5 or newer (MSVC 64-bit kit) with the [Qt online
   installer](https://www.qt.io/download-qt-installer) or
   [aqtinstall](https://github.com/miurahr/aqtinstall), and add it to `CMAKE_PREFIX_PATH`. Also add
   `<Qt>\bin` (for example `C:\Qt\6.8.0\msvc2022_64\bin`) to `PATH`, otherwise `ctest` and the app
   fail with a missing Qt DLL (0xC0000135); `windeployqt` works for the app alone.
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

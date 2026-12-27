# Backlog

Known bugs, gaps and costs left after v0.1.0. Each entry is ready to become a GitHub issue: copy
the title, the text and the labels. Entries marked `good first issue` are small and need no deep
knowledge of the code. Remove an entry in the PR that fixes it.

Sources: the deferred lists of PRs #2 to #6, the review notes of Plan 7 and the reviews of the
wave 1 and wave 2 bug sweeps (entries from those cite their code). Each entry was checked
against the code of v0.1.0, some by running code; items already fixed are not listed. File and line references are to that
version.

## Packaging and releases

### Windows exe has no icon; no window icon anywhere

- **What happens:** `millenium_requester.exe`, its Start-menu shortcut and the taskbar show the
  default Windows program icon. Linux has `packaging/icons/millenium-requester.svg` for the desktop
  file, but the app never calls `setWindowIcon`, so title bars show a generic icon everywhere.
- **Where:** `src/app/CMakeLists.txt`, `src/app/main.cpp`, `packaging/icons/`,
  `packaging/windows/installer.iss` (no `SetupIconFile`).
- **Fix:** add a `.ico` made from the SVG and a `.rc` file with an `IDI_ICON1 ICON` line to the
  Windows sources of the executable; set `SetupIconFile` in the installer; call
  `QApplication::setWindowIcon` with the SVG from Qt resources.
- **Done when:** Explorer, the installer, the Start menu and the title bar show the app icon.
  `good first issue`

### Linux packages ship libcurl 7.81

- **What happens:** the AppImage and tar.gz are built on Ubuntu 22.04 and bundle its libcurl 7.81.
  Redirects follow 7.81's rules, and 7.81 lacks the fixes and options of later versions (the client
  falls back from `CURLOPT_PROTOCOLS_STR` to the older bit masks).
- **Where:** `.github/workflows/release.yml` (`linux` job), `src/http/src/client.cpp:377-382`.
- **Fix:** build a current libcurl (with OpenSSL and nghttp2) in the release job and bundle it, or
  move the build to a newer base once glibc 2.35 is no longer the target.
- **Done when:** the `libcurl.so` inside the AppImage is 8.x and the smoke test passes.

### Linux packages bundle only the xcb and offscreen platform plugins

- **What happens:** on a Wayland desktop the app runs through XWayland. There is no native Wayland
  window (no fractional scaling from the compositor, blurrier text on HiDPI).
- **Where:** `packaging/linux/build-appimage.sh` (`EXTRA_PLATFORM_PLUGINS=libqoffscreen.so`).
- **Fix:** add `libqwayland-generic.so` (and the Wayland client libraries) to the AppImage; keep xcb
  as the default and let `QT_QPA_PLATFORM=wayland` pick Wayland.
- **Done when:** `QT_QPA_PLATFORM=wayland ./Millenium_Requester-*.AppImage` opens a native window.

### AppImage needs glibc 2.35 or newer

- **What happens:** the packages are built on Ubuntu 22.04, so they do not start on older
  distributions (Debian 11, Ubuntu 20.04, RHEL 8).
- **Where:** `.github/workflows/release.yml` (`runs-on: ubuntu-22.04`).
- **Fix:** build in an older container (for example a manylinux-style image) with Qt 6.8 from aqt.
- **Done when:** the AppImage starts on Debian 11.

### Binaries are unsigned

- **What happens:** Windows SmartScreen shows "Windows protected your PC" for the installer and the
  exe; users must choose More info › Run anyway. Nothing proves a download came from this project
  except `SHA256SUMS` on the same release page.
- **Where:** `.github/workflows/release.yml`, `packaging/windows/`.
- **Fix:** sign the Windows exe and installer (for example through a free code-signing programme for
  open-source projects) and publish a signature for `SHA256SUMS` (GPG or Sigstore).
- **Done when:** the release has signed Windows binaries and a verifiable checksum signature.

### CI never builds the `release` preset

- **What happens:** CI builds the `ci` preset (RelWithDebInfo) only. The `release` preset (Release,
  `-O3` with GCC, MSVC `/O2`, warnings as errors) is built only by the release workflow, which runs
  on a tag or on PRs that touch packaging paths. A warning that appears only in Release breaks the
  release, not CI.
- **Where:** `.github/workflows/ci.yml`, `.github/workflows/release.yml` (`pull_request.paths`).
- **Fix:** let one CI job build the `release` preset, or add `src/**` to the release dry-run paths.
- **Done when:** a Release-only warning fails a normal PR. `good first issue`

### Long line in THIRD_PARTY_NOTICES.txt

- **What happens:** line 46 is 119 characters; the rest of the file wraps at about 80.
- **Where:** `THIRD_PARTY_NOTICES.txt:46`.
- **Done when:** every line fits in 80 columns. `good first issue`

## HTTP client and listeners (`mr_http`)

### Windows: mutual TLS with Schannel is untested

- **What happens:** `client.cpp` passes the client certificate and key to libcurl as blobs. A real
  mutual-TLS handshake on Windows (Schannel) has never run, and the "TLS backend refuses the
  blob" fallback is practically dead: libcurl stores blobs for any backend, and Schannel would
  fail at the handshake instead. The test suite has no TLS test server with a client CA.
- **Where:** `src/http/src/client.cpp`, `tests/http/`, `tests/support/test_server.h`.
- **Fix:** add a TLS test server (127.0.0.1, a generated server certificate and client CA) to
  the test support, and a test that sends a request with a client certificate on every platform.
- **Done when:** a mutual-TLS request passes on Windows CI with Schannel.

## OAuth 2.0 (`mr_http`, `mr_storage`, `mr_ui`)

Deferred from Plan 8's OAuth 2.0 work (`docs/oauth2.md`). The first three are non-goals of the
design, listed so they can be picked up when someone asks.

### Password, Implicit and Device Code grants

- **What happens:** only Client Credentials and Authorization Code with PKCE are offered. OpenAPI
  schemes with only `implicit` or `password` flows are not imported.
- **Where:** `src/core/include/mr/core/model.h` (`OAuth2Grant`), `src/http/src/oauth2.cpp`,
  `src/ui/src/auth_tab.cpp`, `src/openapi/src/import_auth.cpp`.
- **Fix:** add the grant to the model, YAML, token request and form. Device Code needs a polling
  dialog; Implicit is discouraged by OAuth 2.1 and could stay out.
- **Done when:** the grant fetches a token against `tests/support/test_server.h` and the import
  maps its flow.

### Extra token and authorization parameters

- **What happens:** there is no field for `audience`, `resource`, `prompt` or other provider
  parameters. A parameter can go into the Auth URL's query, but not into the token request body.
- **Where:** `src/core/include/mr/core/model.h` (`OAuth2Settings`), `src/http/src/oauth2.cpp`.
- **Fix:** add a list of extra parameters (name, value, where: authorization, token or both) to the
  settings and the YAML; history and export must treat their values as possible credentials.
- **Done when:** a test sees an `audience` in both the authorization URL and the token request.

### No retry after a 401

- **What happens:** a request sent with a token the server has revoked gets `401`; the app does not
  fetch a new token and send again.
- **Where:** `src/ui/src/send_pipeline.cpp`.
- **Fix:** on `401` with an OAuth 2.0 token the app added, drop the token, fetch or refresh once and
  resend (scripts must not run twice).
- **Done when:** a test server that refuses the first token gets one retry with a new one.

## Samples and the mock server (`mr_http`, `mr_ui`)

### Sample descriptions live only in the test scripts

- **What happens:** the request model has no description field, so each sample explains itself in
  the first comment lines of its `.test.js`. A user has to open the **Tests** tab to read it,
  and the tree shows no hint.
- **Where:** `samples/collection/*/*.test.js`, `src/core/include/mr/core/model.h`.
- **Fix:** add a `description` field to requests (file format, editor, OpenAPI import and export)
  and move the comments there.
- **Done when:** each sample shows its description without opening a script, and the file format
  doc lists the field.

## Tests and build

### `qt_wait.h` needs gtest and Qt6::Test from its users

- **What happens:** `mr_test_support` links only httplib, but `qt_wait.h` includes `<QTest>` and
  `<gtest/gtest.h>`; every target that includes it must link both itself.
- **Where:** `tests/CMakeLists.txt:3-5`, `tests/support/qt_wait.h`.
- **Fix:** add a `mr_qt_test_support` interface target that links `GTest::gtest` and `Qt6::Test`.
- **Done when:** `mr_ui_tests` gets them through that target. `good first issue`

### yaml-cpp could build as a shared library

- **What happens:** the build sets `BUILD_SHARED_LIBS OFF` around yaml-cpp, but yaml-cpp reads its
  own cached option `YAML_BUILD_SHARED_LIBS`. A user who sets it to ON gets a shared yaml-cpp that
  the packages do not install.
- **Where:** `cmake/Dependencies.cmake:38-48`.
- **Fix:** `set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)`.
- **Done when:** `-DYAML_BUILD_SHARED_LIBS=ON` still gives a static yaml-cpp. `good first issue`

### No include checking

- **What happens:** missing includes that compile by accident on one standard library break on
  another (they were found by hand in earlier reviews). `.clang-tidy` has no include check.
- **Where:** `.clang-tidy`.
- **Fix:** enable `misc-include-cleaner` and fix what it reports.
- **Done when:** CI runs it with warnings as errors.

## Docs

### Lines over the wrap width

- **What happens:** many Markdown lines are longer than 100 characters, for example
  `docs/architecture.md:32`, `docs/file-format.md:279`, `src/http/README.md:4`,
  `src/openapi/README.md:7` and `README.md:27`.
- **Done when:** no Markdown line outside tables, code and links is over 100 characters.
  `good first issue`

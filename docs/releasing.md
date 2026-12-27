# Releasing

Releases are built by [.github/workflows/release.yml](../.github/workflows/release.yml) on GitHub
Actions. Nobody builds release packages by hand.

## Steps

1. On `main`, set the version in the top-level `CMakeLists.txt`:
   `project(millenium_requester VERSION X.Y.Z LANGUAGES CXX)`. Commit it (`git commit -s`) through
   a normal PR and wait for CI to be green.
2. Tag that commit and push the tag:

   ```sh
   git tag -a vX.Y.Z -m "Millenium Requester X.Y.Z"
   git push origin vX.Y.Z
   ```

3. Wait for the Release workflow. When it is green, the release is on the
   [Releases page](https://github.com/francis-schiavo/millenium_requester/releases) with notes
   generated from the merged PRs. Edit the notes there if needed.

The tag must be `v` followed by the exact `project(VERSION)`. Otherwise the first job fails with
`Tag vX does not match project version Y` and nothing is built or published. To redo a failed
release, delete the tag (locally and on GitHub), fix the problem on `main` and tag again.

## What the workflow does

| Job | Runs on | Does |
|---|---|---|
| `check-version` | ubuntu-latest | Reads `project(VERSION)`; on a tag, fails unless the tag is `v<version>`. |
| `linux` | ubuntu-22.04, GCC 12, Qt 6.8 (aqt) | `packaging/linux/build-libcurl.sh` (libcurl `CURL_VERSION`, cached), `release` preset build with KSyntaxHighlighting from source, `ctest`, `packaging/linux/build-appimage.sh`, `packaging/linux/check-bundled-libcurl.sh` on the AppImage and the tar.gz, smoke tests of both, Wayland smoke tests of the AppImage under headless `weston`. |
| `windows` | windows-latest, MSVC, Qt 6.8, vcpkg curl | `release` preset build, `ctest`, `packaging/windows/build-zip.ps1`, Inno Setup installer (`packaging/windows/installer.iss`), smoke tests of the zip and of a silent install and uninstall. |
| `publish` | ubuntu-latest | Only for a pushed `v*` tag: writes `SHA256SUMS` over all packages and creates the GitHub release with them. |

The Linux packages bundle a libcurl that the job builds from the curl.se release tarball
(`packaging/linux/build-libcurl.sh`) with Ubuntu 22.04's OpenSSL 3 and nghttp2, not the
distribution's libcurl 7.81. Its version and the tarball's SHA-256 are the `CURL_VERSION` and
`CURL_SHA256` env values at the top of `release.yml`. To bump them, take the newest
`curl-X.Y.Z.tar.xz` from [curl.se/download](https://curl.se/download.html), check its PGP
signature (`.asc`, Daniel Stenberg's key), put its `sha256sum` and the version in `release.yml`
in the same commit, and let the PR's release dry run pass: the cache key changes with them (and
with `build-libcurl.sh`), and `check-bundled-libcurl.sh` fails unless the packages hold that version
with their own OpenSSL 3 and nghttp2 (no host or second TLS library). The release notes name the
version. If a new build links a library the packages did not bundle before, add it to the
"Linux packages: libraries from Ubuntu 22.04" section of `THIRD_PARTY_NOTICES.txt`.

The smoke tests (`packaging/linux/smoke-test.sh`, `packaging/windows/smoke-test.ps1`) run the
packaged binary with the Qt development paths removed from the environment. `--version` must print
`Millenium Requester <version>` and `--smoke-test` must print `smoke-test ok` (it opens the main
window headless with temporary settings and checks that the JSON syntax definition loads). Both
must exit with 0. On Windows the exe is a GUI program, so the scripts start it with
`Start-Process -Wait -PassThru` and check the exit code.

The Linux packages bundle the Qt platform plugins `xcb`, `wayland-generic` (with the Wayland
shell, decoration and graphics integration plugins) and `offscreen`. Their `AppRun` sets
`QT_QPA_PLATFORM=xcb;wayland` unless the user set it, so X11 stays the default and Wayland is used
when X11 cannot start. The Wayland smoke test starts `weston --backend=headless-backend.so`
and runs `smoke-test.sh` on the AppImage twice with `MR_SMOKE_QPA` (which replaces the script's
`offscreen`): once with `QT_QPA_PLATFORM=wayland`, once with `DISPLAY` and `QT_QPA_PLATFORM`
unset, so the fallback must pick Wayland. `build-appimage.sh` fails if the Wayland plugins or the
`AppRun` hook are missing from the AppDir.

The workflow also runs, without publishing, when started by hand (`workflow_dispatch`, only once the
workflow is on `main`) and on pull requests that touch `packaging/**`,
`.github/workflows/release.yml`, `CMakePresets.json` or `src/app/**`. The packages of such a dry run
are kept as workflow artifacts (`linux`, `windows`).

## Packages

For version X.Y.Z:

| File | Contents |
|---|---|
| `Millenium_Requester-X.Y.Z-x86_64.AppImage` | Linux, glibc 2.35 or newer (Ubuntu 22.04, Debian 12 and later). |
| `millenium-requester-X.Y.Z-linux-x86_64.tar.gz` | The same files unpacked; start `AppRun`. |
| `millenium-requester-X.Y.Z-windows-x64.zip` | Windows 10/11 x64, portable; start `millenium_requester.exe`. |
| `millenium-requester-X.Y.Z-windows-x64-setup.exe` | Windows installer, per user (no administrator rights). |
| `SHA256SUMS` | SHA-256 of each file above. |

Every package carries `LICENSE.txt`, `THIRD_PARTY_NOTICES.txt` and the `licenses` folder (Qt is
shipped as separate shared libraries under the LGPLv3). The binaries are not signed.

## Checking a download

Linux, in the folder with the downloads:

```sh
sha256sum --check --ignore-missing SHA256SUMS
```

(macOS has no package; there, `shasum -a 256 --check --ignore-missing SHA256SUMS` does the same
with a recent `shasum`.)

Windows (PowerShell):

```powershell
Get-FileHash .\millenium-requester-X.Y.Z-windows-x64.zip -Algorithm SHA256
```

and compare the hash with the line for that file in `SHA256SUMS`.

## Building packages locally

Only needed to debug packaging. Configure and build with the `release` preset (warnings as errors;
add `-DMR_FETCH_KSYNTAXHIGHLIGHTING=ON` to match the workflow, which passes it on Linux and
Windows; on Linux, also `-DCMAKE_PREFIX_PATH=<prefix>` with a libcurl from
`packaging/linux/build-libcurl.sh <version> <sha256> <prefix>`), then:

```sh
LD_LIBRARY_PATH=<prefix>/lib packaging/linux/build-appimage.sh build/release dist
packaging/linux/check-bundled-libcurl.sh build/release/AppDir <version>
packaging/linux/smoke-test.sh X.Y.Z dist/Millenium_Requester-X.Y.Z-x86_64.AppImage \
    --appimage-extract-and-run
```

`build-appimage.sh` downloads pinned linuxdeploy tools (checked against SHA-256) into
`build/release/packaging-tools` and needs the Qt 6 `qmake` (`$QMAKE`, `$QT_ROOT_DIR/bin/qmake` or
on `PATH`). On Windows, in a Visual Studio x64 developer prompt with `windeployqt` on `PATH`:
`packaging\windows\build-zip.ps1 build\release dist`.

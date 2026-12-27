#!/usr/bin/env bash
# Builds the Linux packages from a configured and built tree (preset `release`):
#   <out>/Millenium_Requester-<ver>-x86_64.AppImage
#   <out>/millenium-requester-<ver>-linux-x86_64.tar.gz   (the AppDir contents)
#
# Usage: packaging/linux/build-appimage.sh <build-dir> <out-dir>
#
# Installs the app (component "app") into <build-dir>/AppDir, then runs linuxdeploy with its Qt
# plugin, which bundles the Qt libraries and plugins (platforms xcb, wayland-generic and offscreen)
# and every other non-system library, and an AppRun hook that makes X11 the default platform with
# Wayland as the fallback (QT_QPA_PLATFORM=xcb;wayland unless set). The tools
# are downloaded once from pinned release URLs (checked against SHA-256) into
# ${MR_TOOLS_DIR:-<build-dir>/packaging-tools}. Qt is found through $QMAKE, else
# $QT_ROOT_DIR/bin/qmake, else qmake6/qmake on PATH. Needs no FUSE: the tools run with APPIMAGE_EXTRACT_AND_RUN=1.
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "usage: $0 <build-dir> <out-dir>" >&2
    exit 2
fi

build_dir=$(realpath "$1")
mkdir -p "$2"
out_dir=$(realpath "$2")
tools_dir=${MR_TOOLS_DIR:-$build_dir/packaging-tools}

# Pinned tool releases. Update the tag and the SHA-256 together.
linuxdeploy_tag=1-alpha-20251107-1
linuxdeploy_sha256=c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
plugin_qt_tag=1-alpha-20250213-1
plugin_qt_sha256=15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724

version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build_dir/CMakeCache.txt")
if [[ -z $version ]]; then
    echo "error: no CMAKE_PROJECT_VERSION in $build_dir/CMakeCache.txt (configure first)" >&2
    exit 1
fi

fetch() { # fetch <url> <file> <sha256>
    local url=$1 file=$2 sha=$3
    if [[ ! -f $file ]] || ! echo "$sha  $file" | sha256sum --check --status; then
        echo "Downloading $url"
        curl -fsSL --retry 3 -o "$file.part" "$url"
        mv "$file.part" "$file"
    fi
    if ! echo "$sha  $file" | sha256sum --check --status; then
        echo "error: SHA-256 of $file does not match the pinned value" >&2
        sha256sum "$file" >&2
        exit 1
    fi
    chmod +x "$file"
}

mkdir -p "$tools_dir"
linuxdeploy=$tools_dir/linuxdeploy-x86_64.AppImage
fetch "https://github.com/linuxdeploy/linuxdeploy/releases/download/$linuxdeploy_tag/linuxdeploy-x86_64.AppImage" \
    "$linuxdeploy" "$linuxdeploy_sha256"
# linuxdeploy finds plugins as linuxdeploy-plugin-<name>-* next to itself or on PATH.
fetch "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/$plugin_qt_tag/linuxdeploy-plugin-qt-x86_64.AppImage" \
    "$tools_dir/linuxdeploy-plugin-qt-x86_64.AppImage" "$plugin_qt_sha256"

# The Qt the build used (install-qt-action sets QT_ROOT_DIR), never a system Qt found first on PATH.
if [[ -z ${QMAKE:-} && -n ${QT_ROOT_DIR:-} && -x $QT_ROOT_DIR/bin/qmake ]]; then
    QMAKE=$QT_ROOT_DIR/bin/qmake
fi
if [[ -z ${QMAKE:-} ]]; then
    QMAKE=$(command -v qmake6 || command -v qmake || true)
fi
if [[ -z $QMAKE ]]; then
    echo "error: qmake not found; set QMAKE to the Qt 6 qmake" >&2
    exit 1
fi
export QMAKE

appdir=$build_dir/AppDir
rm -rf "$appdir"
cmake --install "$build_dir" --prefix "$appdir/usr" --component app

# AppRun sources every hook in apprun-hooks/. X11 (xcb, through XWayland on a Wayland desktop) stays
# the default; Qt falls back to Wayland when xcb cannot start, and QT_QPA_PLATFORM=wayland picks it.
mkdir -p "$appdir/apprun-hooks"
cat >"$appdir/apprun-hooks/millenium-requester-platform.sh" <<'HOOK'
# Installed by packaging/linux/build-appimage.sh: X11 first, Wayland when X11 cannot start.
export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-xcb;wayland}"
HOOK

export APPIMAGE_EXTRACT_AND_RUN=1
export LINUXDEPLOY_OUTPUT_VERSION=$version
# xcb is deployed by default. offscreen: lets the packaged app run headless (--smoke-test in CI).
# wayland-generic: native Wayland windows.
export EXTRA_PLATFORM_PLUGINS="libqoffscreen.so;libqwayland-generic.so"
# At the pinned plugin tag, the "waylandcompositor" module is what deploys the Wayland client plugin
# folders (wayland-shell-integration, wayland-decoration-client, wayland-graphics-integration-client)
# with their libraries (libQt6WaylandClient, libwayland-cursor, ...); no compositor library is
# bundled. libwayland-client.so.0 is on linuxdeploy's exclude list and comes from the host.
export EXTRA_QT_MODULES="waylandclient;waylandcompositor"

work=$build_dir/appimage-work
rm -rf "$work"
mkdir -p "$work"
(
    cd "$work"
    PATH=$tools_dir:$PATH "$linuxdeploy" \
        --appdir "$appdir" \
        --executable "$appdir/usr/bin/millenium_requester" \
        --desktop-file "$appdir/usr/share/applications/millenium-requester.desktop" \
        --icon-file "$appdir/usr/share/icons/hicolor/scalable/apps/millenium-requester.svg" \
        --plugin qt \
        --output appimage
)

for file in usr/plugins/platforms/libqwayland-generic.so usr/plugins/wayland-shell-integration \
    usr/plugins/wayland-decoration-client usr/plugins/wayland-graphics-integration-client \
    usr/lib/libQt6WaylandClient.so.6 apprun-hooks/millenium-requester-platform.sh; do
    if [[ ! -e $appdir/$file ]]; then
        echo "error: $appdir/$file is missing (the Wayland platform is not bundled)" >&2
        exit 1
    fi
done
if ! grep -qF millenium-requester-platform.sh "$appdir/AppRun"; then
    echo "error: $appdir/AppRun does not source apprun-hooks/millenium-requester-platform.sh" >&2
    exit 1
fi

shopt -s nullglob
images=("$work"/*.AppImage)
if [[ ${#images[@]} -ne 1 ]]; then
    echo "error: expected one AppImage in $work, found ${#images[@]}" >&2
    exit 1
fi
appimage=$out_dir/Millenium_Requester-$version-x86_64.AppImage
mv -f "${images[0]}" "$appimage"

tarball=$out_dir/millenium-requester-$version-linux-x86_64.tar.gz
tar --sort=name --owner=0 --group=0 --numeric-owner \
    --transform "s,^AppDir,millenium-requester-$version-linux-x86_64," \
    -czf "$tarball" -C "$build_dir" AppDir

echo "$appimage"
echo "$tarball"

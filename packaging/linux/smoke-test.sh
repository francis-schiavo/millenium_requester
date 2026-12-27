#!/usr/bin/env bash
# Smoke-tests a packaged Linux build: `--version` must print "Millenium Requester <version>" and
# `--smoke-test` must print "smoke-test ok", both with exit code 0. Runs headless (offscreen) with
# the Qt development paths removed from the environment, so only the bundled Qt is used.
#
# MR_SMOKE_QPA sets QT_QPA_PLATFORM instead of offscreen (for example `wayland`, with WAYLAND_DISPLAY
# naming a running compositor). Set to the empty string, it leaves QT_QPA_PLATFORM unset, so the
# package's own default (AppRun: `xcb;wayland`) decides.
#
# Usage: packaging/linux/smoke-test.sh <version> <program> [<arguments before the option>...]
#   packaging/linux/smoke-test.sh 0.1.0 ./Millenium_Requester-0.1.0-x86_64.AppImage --appimage-extract-and-run
#   packaging/linux/smoke-test.sh 0.1.0 ./millenium-requester-0.1.0-linux-x86_64/AppRun
set -euo pipefail

if [[ $# -lt 2 ]]; then
    echo "usage: $0 <version> <program> [<arguments>...]" >&2
    exit 2
fi
version=$1
shift

platform=(QT_QPA_PLATFORM="${MR_SMOKE_QPA-offscreen}")
if [[ -n ${MR_SMOKE_QPA+set} && -z $MR_SMOKE_QPA ]]; then
    platform=(-u QT_QPA_PLATFORM)
fi

run() {
    timeout 120 env -u QT_PLUGIN_PATH -u LD_LIBRARY_PATH -u QML2_IMPORT_PATH -u QT_ROOT_DIR -u Qt6_DIR \
        -u QT_QPA_PLATFORM_PLUGIN_PATH -u MR_SMOKE_QPA "${platform[@]}" "$@"
}

out=$(run "$@" --version)
echo "--version: $out"
if [[ $out != "Millenium Requester $version" ]]; then
    echo "error: --version printed '$out', expected 'Millenium Requester $version'" >&2
    exit 1
fi

out=$(run "$@" --smoke-test)
echo "--smoke-test: $out"
if [[ $out != *"smoke-test ok"* ]]; then
    echo "error: --smoke-test printed '$out', expected 'smoke-test ok'" >&2
    exit 1
fi

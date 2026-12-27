#!/usr/bin/env bash
# Builds a pinned libcurl release from the curl.se tarball and installs it into a prefix, for the
# Linux packages (the release job configures the app with CMAKE_PREFIX_PATH=<prefix>, and
# linuxdeploy bundles <prefix>/lib/libcurl.so.4).
#
# Usage: packaging/linux/build-libcurl.sh <version> <sha256> <prefix>
#   packaging/linux/build-libcurl.sh 8.24.0 fc2186...b174 "$RUNNER_TEMP/curl"
#
# The tarball https://curl.se/download/curl-<version>.tar.xz is checked against <sha256> before it
# is unpacked. libcurl is built shared with the system OpenSSL 3 and nghttp2 (and zlib, brotli,
# zstd and libidn2, so it decodes the same encodings and IDN host names as the distribution's
# libcurl), without the curl tool, libpsl, libssh2, LDAP or tests. Needs cmake, a C compiler and
# the -dev packages of those libraries. If <prefix> already holds libcurl <version> built from a
# tarball with <sha256> (the stamp file <prefix>/.mr-curl-sha256), nothing is built. A change of
# build flags alone is not detected; the release job's cache key includes this script's hash.
set -euo pipefail

if [[ $# -ne 3 ]]; then
    echo "usage: $0 <version> <sha256> <prefix>" >&2
    exit 2
fi
version=$1
sha256=$2
mkdir -p "$3"
prefix=$(realpath "$3")

if [[ ! $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "error: '$version' is not a curl version (x.y.z)" >&2
    exit 2
fi

installed_version() {
    sed -n 's/^#define LIBCURL_VERSION "\(.*\)"$/\1/p' "$prefix/include/curl/curlver.h" 2>/dev/null || true
}
stamp=$prefix/.mr-curl-sha256
if [[ -f $prefix/lib/libcurl.so.4 && $(installed_version) == "$version" && -f $stamp &&
    $(<"$stamp") == "$sha256" ]]; then
    echo "libcurl $version is already in $prefix"
    exit 0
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
}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

tarball=$work/curl-$version.tar.xz
fetch "https://curl.se/download/curl-$version.tar.xz" "$tarball" "$sha256"
tar -xJf "$tarball" -C "$work"

generator="Unix Makefiles"
if command -v ninja >/dev/null; then
    generator=Ninja
fi
cmake -S "$work/curl-$version" -B "$work/build" -G "$generator" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DCURL_USE_OPENSSL=ON \
    -DUSE_NGHTTP2=ON \
    -DBUILD_CURL_EXE=OFF \
    -DBUILD_SHARED_LIBS=ON \
    -DBUILD_STATIC_LIBS=OFF \
    -DCURL_USE_LIBPSL=OFF \
    -DCURL_USE_LIBSSH2=OFF \
    -DBUILD_TESTING=OFF \
    -DBUILD_EXAMPLES=OFF \
    -DBUILD_LIBCURL_DOCS=OFF \
    -DBUILD_MISC_DOCS=OFF \
    -DENABLE_CURL_MANUAL=OFF \
    -DCURL_DISABLE_LDAP=ON \
    -DCURL_ZLIB=ON \
    -DCURL_BROTLI=ON \
    -DCURL_ZSTD=ON \
    -DUSE_LIBIDN2=ON
cmake --build "$work/build" --parallel "$(nproc)"
cmake --install "$work/build"

if [[ $(installed_version) != "$version" ]]; then
    echo "error: $prefix/include/curl/curlver.h does not name libcurl $version" >&2
    exit 1
fi
echo "$sha256" >"$stamp"
echo "libcurl $version installed in $prefix"

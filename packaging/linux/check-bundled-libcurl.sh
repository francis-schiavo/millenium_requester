#!/usr/bin/env bash
# Checks the libcurl inside a Linux package tree (an extracted AppImage, squashfs-root, or the
# unpacked tar.gz folder). Fails unless:
#   - <appdir>/usr/lib/libcurl.so.4 is libcurl <version> (it holds "libcurl/<version>");
#   - ldd resolves libssl.so.3, libcrypto.so.3 and libnghttp2.so.14, and every other library
#     libcurl needs except glibc and zlib (on linuxdeploy's exclude list), to files under <appdir>,
#     so the package never mixes its OpenSSL with the host's;
#   - neither its DT_NEEDED list nor anything ldd resolves for it is a second TLS library
#     (libcurl-gnutls, GnuTLS, NSS, mbedTLS, ...).
#
# Usage: packaging/linux/check-bundled-libcurl.sh <appdir> <version>
#   packaging/linux/check-bundled-libcurl.sh squashfs-root 8.24.0
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "usage: $0 <appdir> <version>" >&2
    exit 2
fi
appdir=$(realpath "$1")
version=$2
lib=$appdir/usr/lib/libcurl.so.4

fail() {
    echo "error: $*" >&2
    exit 1
}

[[ -e $lib ]] || fail "$lib does not exist"

found=$(grep -aoE 'libcurl/[0-9]+\.[0-9]+\.[0-9]+[A-Za-z0-9.-]*' "$lib" | sort -u | tr '\n' ' ' || true)
found=${found% }
# Exact: 8.24.0 must not match libcurl/8.24.01, nor 8.24 match libcurl/8.24.0.
if ! grep -aqE "libcurl/${version//./\\.}([^0-9.]|$)" "$lib"; then
    fail "$lib is not libcurl $version (found: ${found:-no version string})"
fi
echo "libcurl: $found"

second_tls() { # second_tls <soname>: true for a TLS library other than OpenSSL 3
    case $1 in
        libssl.so.3 | libcrypto.so.3) return 1 ;;
        libcurl* | libgnutls* | libnss3* | libssl3.so | libmbedtls* | libmbedx509* | libwolfssl* | \
            libbearssl* | librustls* | libssl.so* | libcrypto.so*) return 0 ;;
    esac
    return 1
}

needed=$(readelf -d "$lib" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
echo "DT_NEEDED: $(echo "$needed" | tr '\n' ' ')"
for name in $needed; do
    if second_tls "$name"; then
        fail "$lib needs $name, a second TLS library"
    fi
done
for name in libssl.so.3 libcrypto.so.3 libnghttp2.so.14; do
    grep -qxF "$name" <<<"$needed" || fail "$lib does not link $name"
done

# The host's LD_LIBRARY_PATH (the build prefix, Qt) must not decide where libraries come from.
deps=$(env -u LD_LIBRARY_PATH ldd "$lib")
status=0
while read -r line; do
    name=${line%% *}
    if second_tls "$name"; then
        echo "error: $lib pulls in $name, a second TLS library" >&2
        status=1
    fi
    case $line in
        *"=> not found"*)
            echo "error: $name is not found" >&2
            status=1
            continue ;;
        *" => "*) path=${line#* => } && path=${path%% (*} ;;
        *) continue ;; # linux-vdso.so.1 and the dynamic loader have no "=>"
    esac
    case $name in
        libc.so.* | libm.so.* | libdl.so.* | libpthread.so.* | librt.so.* | libresolv.so.* | \
            ld-linux*.so.* | libz.so.1)
            echo "  $name => $path (system)"
            continue ;;
    esac
    if [[ $(realpath "$path") != "$appdir"/* ]]; then
        echo "error: $name resolves to $path, outside $appdir" >&2
        status=1
    else
        echo "  $name => $path"
    fi
done <<<"$deps"
for name in libssl.so.3 libcrypto.so.3 libnghttp2.so.14; do
    grep -q "^[[:space:]]*$name => " <<<"$deps" || { echo "error: ldd does not list $name" >&2; status=1; }
done
[[ $status -eq 0 ]] || fail "libcurl in $appdir needs libraries from outside the package"
echo "libcurl $version in $appdir: ok"

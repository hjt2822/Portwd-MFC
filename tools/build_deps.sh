#!/usr/bin/env bash
# Build static dependencies for the native port-forwarder.
# Target: x86_64 MinGW-w64 (WinLibs), static CRT, no DLL dependency.
#
# Crypto backend is mbedTLS, not OpenSSL: OpenSSL's MinGW build requires a
# Unix-path Perl, and the only Perl on a stock Windows box is either trimmed
# (Git) or rejects Unix paths (Strawberry). mbedTLS is pure CMake.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/third_party/src"
BUILD="$ROOT/build/deps"
PREFIX="$ROOT/third_party"
JOBS="${JOBS:-8}"

MINGW="$(dirname "$(dirname "$(command -v gcc)")")"
export PATH="$MINGW/bin:$PATH"
export CC=gcc
export CXX=g++

ZLIB_VER=1.3.1
MBEDTLS_VER=3.6.7
LIBSSH_VER=0.11.3

mkdir -p "$SRC" "$BUILD" "$PREFIX"

fetch() { # url destname
    local url="$1" out="$2"
    if [ -f "$SRC/$out" ]; then
        echo "[skip] $out exists"
        return
    fi
    echo "[get ] $out"
    curl -sSL --ssl-no-revoke --retry 3 --retry-delay 2 --max-time 900 -o "$SRC/$out" "$url"
    if [ "$(wc -c < "$SRC/$out")" -lt 10000 ]; then
        echo "download too small, aborting: $out"
        exit 1
    fi
}

extract() { # tarball -> prints top-level directory
    local tarball="$1"
    local top
    case "$tarball" in
        *.tar.bz2)
            top="$(tar -tjf "$tarball" | sed -n '1s#/.*##p')"
            if [ ! -d "$BUILD/$top" ]; then
                echo "[xtr ] $top" >&2
                tar -xjf "$tarball" -C "$BUILD"
            fi
            ;;
        *)
            top="$(tar -tzf "$tarball" | sed -n '1s#/.*##p')"
            if [ ! -d "$BUILD/$top" ]; then
                echo "[xtr ] $top" >&2
                tar -xzf "$tarball" -C "$BUILD"
            fi
            ;;
    esac
    echo "$BUILD/$top"
}

fetch "https://codeload.github.com/madler/zlib/tar.gz/refs/tags/v${ZLIB_VER}" "zlib-${ZLIB_VER}.tar.gz"
# The GitHub-generated tarball lacks mbedTLS' framework submodule; the release
# asset is the only archive that builds.
fetch "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${MBEDTLS_VER}/mbedtls-${MBEDTLS_VER}.tar.bz2" "mbedtls-${MBEDTLS_VER}.tar.bz2"
fetch "https://codeload.github.com/libssh/libssh-mirror/tar.gz/refs/tags/libssh-${LIBSSH_VER}" "libssh-${LIBSSH_VER}.tar.gz"

ZLIB_DIR="$(extract "$SRC/zlib-${ZLIB_VER}.tar.gz")"
MBEDTLS_DIR="$(extract "$SRC/mbedtls-${MBEDTLS_VER}.tar.bz2")"
LIBSSH_DIR="$(extract "$SRC/libssh-${LIBSSH_VER}.tar.gz")"

echo "=== zlib ==="
cmake -S "$ZLIB_DIR" -B "$BUILD/zlib-b" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX/zlib" \
    -DBUILD_SHARED_LIBS=OFF -DZLIB_BUILD_EXAMPLES=OFF
cmake --build "$BUILD/zlib-b" -j "$JOBS"
cmake --install "$BUILD/zlib-b"

echo "=== mbedtls ==="
# libssh's ssh_threads_init() requires a threaded mbedTLS backend; without
# MBEDTLS_THREADING_PTHREAD it returns -1 and libssh prints "Error in
# auto_init()" on every start. The flags are off by default in mbedTLS.
MBEDTLS_CONFIG="$MBEDTLS_DIR/include/mbedtls/mbedtls_config.h"
sed -i 's|^//#define MBEDTLS_THREADING_C$|#define MBEDTLS_THREADING_C|' "$MBEDTLS_CONFIG"
sed -i 's|^//#define MBEDTLS_THREADING_PTHREAD$|#define MBEDTLS_THREADING_PTHREAD|' "$MBEDTLS_CONFIG"
grep -q '^#define MBEDTLS_THREADING_PTHREAD$' "$MBEDTLS_CONFIG" || {
    echo "failed to enable mbedTLS threading in $MBEDTLS_CONFIG"
    exit 1
}
cmake -S "$MBEDTLS_DIR" -B "$BUILD/mbedtls-b" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX/mbedtls" \
    -DENABLE_TESTING=OFF \
    -DENABLE_PROGRAMS=OFF \
    -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
    -DUSE_STATIC_MBEDTLS_LIBRARY=ON
cmake --build "$BUILD/mbedtls-b" -j "$JOBS"
cmake --install "$BUILD/mbedtls-b"

echo "=== libssh ==="
cmake -S "$LIBSSH_DIR" -B "$BUILD/libssh-b" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX/libssh" \
    -DBUILD_SHARED_LIBS=OFF \
    -DWITH_OPENSSL=OFF \
    -DWITH_MBEDTLS=ON \
    -DMBEDTLS_ROOT_DIR="$PREFIX/mbedtls" \
    -DZLIB_ROOT="$PREFIX/zlib" \
    -DZLIB_INCLUDE_DIR="$PREFIX/zlib/include" \
    -DZLIB_LIBRARY="$PREFIX/zlib/lib/libzlibstatic.a" \
    -DWITH_SERVER=ON \
    -DWITH_SFTP=OFF \
    -DWITH_GCRYPT=OFF \
    -DWITH_GSSAPI=OFF \
    -DWITH_EXAMPLES=OFF \
    -DWITH_PCAP=OFF \
    -DWITH_NACL=OFF \
    -DWITH_BLOWFISH_CIPHER=ON \
    -DCMAKE_DISABLE_FIND_PACKAGE_Doxygen=TRUE
cmake --build "$BUILD/libssh-b" -j "$JOBS"
cmake --install "$BUILD/libssh-b"

echo "=== DONE ==="
find "$PREFIX" -name "*.a" | sort
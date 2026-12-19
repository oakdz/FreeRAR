#!/usr/bin/env bash
# Cross-compile static codec libraries (zlib, bzip2, xz/liblzma, zstd, lz4) and
# libarchive for Android using the NDK. Installs headers and .a libraries into
# <install-prefix>.
#
# Usage: build-native.sh <install-prefix> [abi]
#   abi: arm64-v8a (default), armeabi-v7a, x86_64
# Env:
#   ANDROID_NDK_ROOT / ANDROID_NDK / NDK_HOME  path to Android NDK (r26+)
#   FREERAR_ANDROID_SRC_CACHE                 source tarball cache dir
#   FREERAR_ANDROID_BUILD_DIR                 cmake build dir
#   ANDROID_PLATFORM                          android-29 (default)
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

if [ $# -lt 1 ]; then
    echo "usage: $0 <install-prefix> [abi]" >&2
    exit 2
fi
PREFIX="${1%/}"
ABI="${2:-arm64-v8a}"
PLATFORM="${ANDROID_PLATFORM:-android-29}"

NDK="${ANDROID_NDK_ROOT:-${ANDROID_NDK:-${NDK_HOME:-}}}"
if [ -z "$NDK" ] || [ ! -f "$NDK/build/cmake/android.toolchain.cmake" ]; then
    echo "error: set ANDROID_NDK_ROOT to an Android NDK (r26+)" >&2
    exit 1
fi
case "$ABI" in
    arm64-v8a)   TRIPLE="aarch64-linux-android" ;;
    armeabi-v7a) TRIPLE="armv7a-linux-androideabi" ;;
    x86_64)      TRIPLE="x86_64-linux-android" ;;
    *) echo "error: unsupported ABI '$ABI' (use arm64-v8a, armeabi-v7a or x86_64)" >&2; exit 2 ;;
esac

HOST_TAG="linux-x86_64"
BIN="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin"
API="${PLATFORM#android-}"
CC="$BIN/${TRIPLE}${API}-clang"
AR="$BIN/llvm-ar"
RANLIB="$BIN/llvm-ranlib"
if [ ! -x "$CC" ]; then
    echo "error: NDK compiler not found: $CC" >&2
    exit 1
fi

CACHE="${FREERAR_ANDROID_SRC_CACHE:-${TMPDIR:-/tmp}/freerar-android-src}"
BUILD="${FREERAR_ANDROID_BUILD_DIR:-${TMPDIR:-/tmp}/freerar-android-build}"
mkdir -p "$PREFIX" "$BUILD/$ABI" "$CACHE"

fetch_extract() { # fetch_extract <cache-name> <url>
    local name="$1" url="$2"
    if [ ! -d "$CACHE/$name" ]; then
        echo "==> Downloading $name" >&2
        curl -fsSL "$url" -o "$CACHE/$name.tar.gz"
        mkdir -p "$CACHE/$name"
        tar -xzf "$CACHE/$name.tar.gz" -C "$CACHE/$name" --strip-components=1
    fi
}

fetch_extract zlib-1.3.1 "https://github.com/madler/zlib/archive/refs/tags/v1.3.1.tar.gz"
fetch_extract bzip2-1.0.8 "https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz"
fetch_extract xz-5.8.1 "https://github.com/tukaani-project/xz/releases/download/v5.8.1/xz-5.8.1.tar.gz"
fetch_extract zstd-1.5.7 "https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz"
fetch_extract lz4-1.10.0 "https://github.com/lz4/lz4/releases/download/v1.10.0/lz4-1.10.0.tar.gz"
fetch_extract libarchive-3.8.11 "https://github.com/libarchive/libarchive/releases/download/v3.8.11/libarchive-3.8.11.tar.gz"

CMAKE_COMMON=(
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake"
    -DANDROID_ABI="$ABI"
    -DANDROID_PLATFORM="$PLATFORM"
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_INSTALL_PREFIX="$PREFIX"
    -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    -DCMAKE_C_COMPILER="$CC"
    -DCMAKE_AR="$AR"
    -DCMAKE_RANLIB="$RANLIB"
)
JOBS="$(nproc 2>/dev/null || echo 4)"

echo "==> zlib 1.3.1 (static)" >&2
cmake -S "$CACHE/zlib-1.3.1" -B "$BUILD/$ABI/zlib" "${CMAKE_COMMON[@]}" \
    -DZLIB_BUILD_EXAMPLES=OFF >/dev/null
cmake --build "$BUILD/$ABI/zlib" -j"$JOBS" >/dev/null
cmake --install "$BUILD/$ABI/zlib" >/dev/null

echo "==> bzip2 1.0.8 (static)" >&2
rm -rf "$BUILD/$ABI/bzip2-src"
cp -a "$CACHE/bzip2-1.0.8" "$BUILD/$ABI/bzip2-src"
make -C "$BUILD/$ABI/bzip2-src" -j"$JOBS" \
    CC="$CC" AR="$AR" RANLIB="$RANLIB" \
    CFLAGS="-O2 -fPIC -D_FILE_OFFSET_BITS=64" libbz2.a >/dev/null
mkdir -p "$PREFIX/include" "$PREFIX/lib"
cp "$BUILD/$ABI/bzip2-src/bzlib.h" "$PREFIX/include/"
cp "$BUILD/$ABI/bzip2-src/libbz2.a" "$PREFIX/lib/"

echo "==> xz 5.8.1 / liblzma (static)" >&2
cmake -S "$CACHE/xz-5.8.1" -B "$BUILD/$ABI/xz" "${CMAKE_COMMON[@]}" \
    -DBUILD_SHARED_LIBS=OFF -DXZ_NLS=OFF -DBUILD_TESTING=OFF \
    -DXZ_TOOL_XZ=OFF -DXZ_TOOL_XZDEC=OFF -DXZ_TOOL_LZMADEC=OFF \
    -DXZ_TOOL_LZMAINFO=OFF -DXZ_TOOL_SCRIPTS=OFF -DXZ_TOOL_SYMLINKS=OFF \
    -DXZ_TOOL_SYMLINKS_LZMA=OFF >/dev/null
cmake --build "$BUILD/$ABI/xz" -j"$JOBS" >/dev/null
cmake --install "$BUILD/$ABI/xz" >/dev/null

echo "==> zstd 1.5.7 (static)" >&2
cmake -S "$CACHE/zstd-1.5.7/build/cmake" -B "$BUILD/$ABI/zstd" "${CMAKE_COMMON[@]}" \
    -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON -DZSTD_BUILD_PROGRAMS=OFF \
    -DZSTD_BUILD_TESTS=OFF -DZSTD_BUILD_CONTRIB=OFF -DZSTD_LEGACY_SUPPORT=OFF >/dev/null
cmake --build "$BUILD/$ABI/zstd" -j"$JOBS" >/dev/null
cmake --install "$BUILD/$ABI/zstd" >/dev/null

echo "==> lz4 1.10.0 (static)" >&2
cmake -S "$CACHE/lz4-1.10.0/build/cmake" -B "$BUILD/$ABI/lz4" "${CMAKE_COMMON[@]}" \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DLZ4_BUILD_CLI=OFF >/dev/null
cmake --build "$BUILD/$ABI/lz4" -j"$JOBS" >/dev/null
cmake --install "$BUILD/$ABI/lz4" >/dev/null

echo "==> libarchive 3.8.11 (static; zlib+bz2+lzma+zstd+lz4)" >&2
cmake -S "$CACHE/libarchive-3.8.11" -B "$BUILD/$ABI/libarchive" "${CMAKE_COMMON[@]}" \
    -DBUILD_SHARED_LIBS=OFF -DENABLE_TEST=OFF \
    -DENABLE_TAR=OFF -DENABLE_CPIO=OFF -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF \
    -DENABLE_OPENSSL=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF \
    -DENABLE_LIBXML2=OFF -DENABLE_BSDXML=OFF -DENABLE_EXPAT=OFF -DENABLE_WIN32_XMLLITE=OFF \
    -DENABLE_ACL=OFF -DENABLE_XATTR=OFF -DENABLE_ICONV=OFF \
    -DENABLE_LZO=OFF -DENABLE_LIBB2=OFF -DENABLE_PCREPOSIX=OFF -DENABLE_PCRE2POSIX=OFF \
    -DENABLE_ZLIB=ON -DENABLE_BZip2=ON -DENABLE_LZMA=ON -DENABLE_ZSTD=ON -DENABLE_LZ4=ON \
    -DZLIB_INCLUDE_DIR="$PREFIX/include" -DZLIB_LIBRARY="$PREFIX/lib/libz.a" \
    -DBZIP2_INCLUDE_DIR="$PREFIX/include" -DBZIP2_LIBRARY_RELEASE="$PREFIX/lib/libbz2.a" \
    -DLIBLZMA_INCLUDE_DIR="$PREFIX/include" -DLIBLZMA_LIBRARY="$PREFIX/lib/liblzma.a" \
    -DZSTD_INCLUDE_DIR="$PREFIX/include" -DZSTD_LIBRARY="$PREFIX/lib/libzstd.a" \
    -DLZ4_INCLUDE_DIR="$PREFIX/include" -DLZ4_LIBRARY="$PREFIX/lib/liblz4.a" \
    >/dev/null
cmake --build "$BUILD/$ABI/libarchive" -j"$JOBS" >/dev/null
cmake --install "$BUILD/$ABI/libarchive" >/dev/null

if ! grep -q "HAVE_LZMA_H 1" "$BUILD/$ABI/libarchive/config.h" 2>/dev/null; then
    echo "warning: libarchive config.h does not show HAVE_LZMA_H=1; 7z LZMA may be missing" >&2
fi
if [ ! -f "$PREFIX/lib/libarchive.a" ]; then
    echo "error: libarchive.a was not installed into $PREFIX/lib" >&2
    exit 1
fi
echo "Native Android libraries ready in $PREFIX ($ABI)" >&2

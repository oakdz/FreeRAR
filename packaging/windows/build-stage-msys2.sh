#!/usr/bin/env bash
# Build FreeRAR for Windows inside MSYS2 (UCRT64 for x64, CLANGARM64 for ARM64)
# and stage a relocatable folder:
#   packaging/windows/stage/
#     frar.exe, freerar-gui.exe, freerar_ffi.dll, Qt6*.dll, platforms/, imageformats/, ...
#     libarchive-13.dll + other MinGW runtime DLLs, README.md, LICENSE
#
# Usage (from an MSYS2 UCRT64 shell or via build-msi.ps1):
#   bash packaging/windows/build-stage-msys2.sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
trap 'echo "error: build-stage-msys2.sh failed at line $LINENO" >&2' ERR

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

echo "==> Building frar.exe (cargo release)"
cargo build --release

echo "==> Building freerar-gui.exe and freerar_ffi.dll"
GEN=()
if command -v ninja >/dev/null 2>&1; then
    GEN=(-G Ninja)
elif command -v mingw32-make >/dev/null 2>&1; then
    GEN=(-G "MinGW Makefiles")
fi
# Native MinGW CMake (mingw-w64-ucrt-x86_64-cmake) needs a Windows-style prefix path.
PREFIX_WIN="$(cygpath -m "${MINGW_PREFIX:-/ucrt64}")"
cmake -S gui -B gui/build-win "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PREFIX_WIN"
cmake --build gui/build-win -j"$(nproc 2>/dev/null || echo 4)"

STAGE="$ROOT/packaging/windows/stage"
rm -rf "$STAGE"
mkdir -p "$STAGE"

cp target/release/frar.exe "$STAGE/frar.exe"
cp gui/build-win/freerar-gui.exe "$STAGE/freerar-gui.exe"
FFI_DLL=""
for cand in gui/build-win/freerar_ffi.dll target/release/freerar_ffi.dll; do
    if [ -f "$cand" ]; then FFI_DLL="$cand"; break; fi
done
if [ -z "$FFI_DLL" ]; then
    echo "error: freerar_ffi.dll not found (expected gui/build-win or target/release)" >&2
    exit 1
fi
cp "$FFI_DLL" "$STAGE/freerar_ffi.dll"

# Qt runtime (DLLs, platform plugin, imageformats, QML modules scanned from gui/qml).
WINDEPLOYQT=""
for cand in windeployqt6 windeployqt6.exe windeployqt windeployqt.exe \
            "${MINGW_PREFIX:-/ucrt64}/bin/windeployqt6.exe" \
            "${MINGW_PREFIX:-/ucrt64}/bin/windeployqt6" \
            "${MINGW_PREFIX:-/ucrt64}/bin/windeployqt" \
            /ucrt64/bin/windeployqt6.exe /ucrt64/bin/windeployqt.exe \
            /ucrt64/bin/windeployqt6 /ucrt64/bin/windeployqt \
            /mingw64/bin/windeployqt6.exe /mingw64/bin/windeployqt.exe \
            /clang64/bin/windeployqt6.exe /clang64/bin/windeployqt.exe \
            /clangarm64/bin/windeployqt6.exe /clangarm64/bin/windeployqt.exe; do
    if command -v "$cand" >/dev/null 2>&1 || [ -x "$cand" ]; then WINDEPLOYQT="$cand"; break; fi
done
if [ -z "$WINDEPLOYQT" ]; then
    echo "error: windeployqt6 not found; install mingw-w64-ucrt-x86_64-qt6-tools / qt6-declarative" >&2
    exit 1
fi
echo "==> Deploying Qt runtime with $WINDEPLOYQT"
"$WINDEPLOYQT" --release --no-translations --qmldir "$ROOT/gui/qml" "$STAGE/freerar-gui.exe"

# MinGW/UCRT64 runtime DLLs (libarchive, liblzma, libzstd, libbz2, liblz4, gcc runtime...).
# System DLLs (kernel32, api-ms-*, etc.) are NOT copied; they come from Windows.
copy_deps() {
    local binary="$1"
    local base dll
    # ldd may print /ucrt64/bin/... or /d/a/_temp/msys64/ucrt64/bin/... or
    # Windows-style paths depending on where MSYS2 is installed; normalize
    # separators and match the MinGW prefix anywhere in the path. `|| true`
    # keeps `set -o pipefail` happy when a binary has no MinGW DLL deps.
    ldd "$binary" 2>/dev/null | tr '\\' '/' | tr -s '/' | awk '{print $3}' \
        | grep -Ei '/(ucrt64|mingw64|clang64|clangarm64)/bin/[^/]+\.dll$' \
        | while read -r dll; do
            [ -f "$dll" ] || continue
            base="$(basename "$dll")"
            if [ ! -f "$STAGE/$base" ]; then
                cp "$dll" "$STAGE/$base"
                echo "    + $base"
            fi
        done || true
}
echo "==> Collecting MinGW runtime DLLs"
copy_deps "$STAGE/frar.exe"
copy_deps "$STAGE/freerar-gui.exe"
copy_deps "$STAGE/freerar_ffi.dll"

# Data files
cp "$ROOT/README.md" "$STAGE/README.md"
cp "$ROOT/LICENSE" "$STAGE/LICENSE"

# Sanity checks
for required in frar.exe freerar-gui.exe freerar_ffi.dll; do
    if [ ! -f "$STAGE/$required" ]; then echo "error: staged file missing: $required" >&2; exit 1; fi
done
if ! ls "$STAGE"/libarchive-*.dll >/dev/null 2>&1; then
    echo "warning: libarchive DLL not found in stage; freerar-gui.exe may fail to start" >&2
fi
if [ ! -d "$STAGE/platforms" ]; then
    echo "warning: Qt platforms/ plugin directory missing; windeployqt may have skipped it" >&2
fi

COUNT="$(find "$STAGE" -type f | wc -l | tr -d ' ')"
SIZE="$(du -sh "$STAGE" | awk '{print $1}')"
echo "Staged $COUNT files ($SIZE) in $STAGE"

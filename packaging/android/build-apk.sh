#!/usr/bin/env bash
# Build the FreeRAR Android "Open with" extractor APK without Gradle.
# Uses only the Android SDK build-tools (aapt2, d8, zipalign, apksigner), the
# platform android.jar, javac/keytool from the JDK and the NDK for native code.
#
# Usage: build-apk.sh [--version X.Y.Z] [--abi arm64-v8a] [--output FILE]
#                     [--native-prefix DIR]
# Env:
#   ANDROID_HOME (or ANDROID_SDK_ROOT)  Android SDK (platforms + build-tools)
#   ANDROID_NDK_ROOT (or ANDROID_NDK / NDK_HOME)  Android NDK r26+
#   JAVA_HOME optional (javac/keytool/java on PATH otherwise)
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
VERSION="0.1.0"
ABI="arm64-v8a"
OUTPUT=""
NATIVE_PREFIX=""

while [ $# -gt 0 ]; do
    case "$1" in
        --version) shift; VERSION="${1:?}";;
        --abi) shift; ABI="${1:?}";;
        --output) shift; OUTPUT="${1:?}";;
        --native-prefix) shift; NATIVE_PREFIX="${1:?}";;
        -h|--help)
            sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *) echo "error: unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if [ -z "$SDK" ] || [ ! -d "$SDK" ]; then
    echo "error: ANDROID_HOME is not set to an Android SDK directory" >&2
    exit 1
fi
NDK="${ANDROID_NDK_ROOT:-${ANDROID_NDK:-${NDK_HOME:-}}}"
if [ -z "$NDK" ] || [ ! -f "$NDK/build/cmake/android.toolchain.cmake" ]; then
    echo "error: ANDROID_NDK_ROOT is not set to an Android NDK (r26+)" >&2
    exit 1
fi
for tool in javac keytool java python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "error: $tool not found on PATH (install a JDK 17+ and python3)" >&2
        exit 1
    fi
done

BT_DIR="$(ls -d "$SDK"/build-tools/* 2>/dev/null | sort -V | tail -n 1 || true)"
if [ -z "$BT_DIR" ]; then
    echo "error: no Android build-tools found under $SDK/build-tools" >&2
    exit 1
fi
AAPT2="$BT_DIR/aapt2"
D8="$BT_DIR/d8"
ZIPALIGN="$BT_DIR/zipalign"
APKSIGNER="$BT_DIR/apksigner"
for t in "$AAPT2" "$D8" "$ZIPALIGN" "$APKSIGNER"; do
    if [ ! -x "$t" ]; then
        echo "error: missing Android build-tool: $t" >&2
        exit 1
    fi
done
PLATFORM_JAR="$(ls "$SDK"/platforms/android-*/android.jar 2>/dev/null | sort -V | tail -n 1 || true)"
if [ -z "$PLATFORM_JAR" ] || [ ! -f "$PLATFORM_JAR" ]; then
    echo "error: no platforms/android-*/android.jar found under $SDK/platforms" >&2
    exit 1
fi

case "$ABI" in
    arm64-v8a)   TRIPLE="aarch64-linux-android";   ABI_TAG="arm64" ;;
    armeabi-v7a) TRIPLE="armv7a-linux-androideabi"; ABI_TAG="arm" ;;
    x86_64)      TRIPLE="x86_64-linux-android";    ABI_TAG="x86_64" ;;
    *) echo "error: unsupported ABI '$ABI'" >&2; exit 2 ;;
esac

if [ -z "$OUTPUT" ]; then
    mkdir -p "$ROOT/dist"
    OUTPUT="$ROOT/dist/FreeRAR-${VERSION}-android-${ABI_TAG}.apk"
fi
mkdir -p "$(dirname "$OUTPUT")"
OUTPUT="$(cd "$(dirname "$OUTPUT")" && pwd)/$(basename "$OUTPUT")"

BUILD="${FREERAR_ANDROID_APK_BUILD:-${TMPDIR:-/tmp}/freerar-android-apk}"
BUILD="$BUILD/$ABI"
mkdir -p "$BUILD"

if [ -z "$NATIVE_PREFIX" ]; then
    NATIVE_PREFIX="$BUILD/native"
    echo "==> Building Android native libraries ($ABI) with NDK at $NDK"
    bash "$HERE/build-native.sh" "$NATIVE_PREFIX" "$ABI"
fi
NATIVE_PREFIX="$(cd "$NATIVE_PREFIX" && pwd)"

echo "==> Compiling JNI bridge ($ABI)"
CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/${TRIPLE}29-clang"
if [ ! -x "$CC" ]; then
    echo "error: NDK compiler not found: $CC" >&2
    exit 1
fi
mkdir -p "$BUILD/lib/$ABI"
"$CC" -shared -fPIC -O2 \
    -I"$NATIVE_PREFIX/include" \
    "$HERE/app/jni/freerar_android.c" \
    "$NATIVE_PREFIX/lib/libarchive.a" \
    "$NATIVE_PREFIX/lib/liblzma.a" \
    "$NATIVE_PREFIX/lib/libz.a" \
    "$NATIVE_PREFIX/lib/libbz2.a" \
    "$NATIVE_PREFIX/lib/libzstd.a" \
    "$NATIVE_PREFIX/lib/liblz4.a" \
    -lm -o "$BUILD/lib/$ABI/libfreerar_android.so"

echo "==> Compiling resources + Java with aapt2/javac"
rm -rf "$BUILD/gen" "$BUILD/classes" "$BUILD/dex" "$BUILD/res.zip"
mkdir -p "$BUILD/gen" "$BUILD/classes" "$BUILD/dex"
"$AAPT2" compile --dir "$HERE/app/res" -o "$BUILD/res.zip"
IFS=. read -r V_MAJ V_MIN V_PAT <<< "$VERSION"
V_MAJ="${V_MAJ:-0}"; V_MIN="${V_MIN:-0}"; V_PAT="${V_PAT:-0}"
VERSION_CODE=$((10#${V_MAJ} * 10000 + 10#${V_MIN} * 100 + 10#${V_PAT}))
"$AAPT2" link -o "$BUILD/unsigned-base.apk" \
    -I "$PLATFORM_JAR" \
    --manifest "$HERE/app/AndroidManifest.xml" \
    --java "$BUILD/gen" \
    --min-sdk-version 29 \
    --target-sdk-version 34 \
    --version-code "$VERSION_CODE" \
    --version-name "$VERSION" \
    "$BUILD/res.zip"

JAVA_FILES=()
while IFS= read -r -d '' f; do JAVA_FILES+=("$f"); done \
    < <(find "$HERE/app/java" "$BUILD/gen" -name '*.java' -print0)
javac -encoding UTF-8 -source 8 -target 8 -Xlint:-options \
    -classpath "$PLATFORM_JAR" -d "$BUILD/classes" "${JAVA_FILES[@]}"

echo "==> Dexing with d8"
CLASS_FILES=()
while IFS= read -r -d '' f; do CLASS_FILES+=("$f"); done \
    < <(find "$BUILD/classes" -name '*.class' -print0)
"$D8" --release --lib "$PLATFORM_JAR" --min-api 29 \
    --output "$BUILD/dex" "${CLASS_FILES[@]}"

echo "==> Packaging + zipalign + signing ($VERSION_CODE / $VERSION)"
python3 - "$BUILD/unsigned-base.apk" "$BUILD/unsigned.apk" \
    "$BUILD/dex/classes.dex" "classes.dex" \
    "$BUILD/lib/$ABI/libfreerar_android.so" "lib/$ABI/libfreerar_android.so" <<'PY'
import sys, zipfile
src_apk, out_apk = sys.argv[1], sys.argv[2]
extra = []
for i in range(3, len(sys.argv), 2):
    with open(sys.argv[i], "rb") as f:
        extra.append((sys.argv[i + 1], f.read()))
with zipfile.ZipFile(src_apk, "r") as zin, zipfile.ZipFile(out_apk, "w") as zout:
    names = set()
    for info in zin.infolist():
        data = zin.read(info.filename)
        names.add(info.filename)
        stored = info.filename == "resources.arsc" or info.filename.startswith("lib/")
        zi = zipfile.ZipInfo(info.filename, date_time=(2026, 1, 1, 0, 0, 0))
        zi.compress_type = zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED
        zout.writestr(zi, data)
    for arcname, data in extra:
        if arcname in names:
            continue
        zi = zipfile.ZipInfo(arcname, date_time=(2026, 1, 1, 0, 0, 0))
        zi.compress_type = zipfile.ZIP_STORED if arcname.startswith("lib/") else zipfile.ZIP_DEFLATED
        zout.writestr(zi, data)
PY

"$ZIPALIGN" -p -f 4 "$BUILD/unsigned.apk" "$BUILD/aligned.apk"

# Stable sideload signing key committed at packaging/android/freerar.keystore
# (password "freerar", alias "freerar") so APK updates install over the old
# version without uninstalling. Override with FREERAR_ANDROID_KEYSTORE.
KEYSTORE=""
KEYSTORE_PASS="freerar"
KEY_ALIAS="freerar"
if [ -n "${FREERAR_ANDROID_KEYSTORE:-}" ] && [ -f "$FREERAR_ANDROID_KEYSTORE" ]; then
    KEYSTORE="$FREERAR_ANDROID_KEYSTORE"
    KEYSTORE_PASS="${FREERAR_ANDROID_KEYSTORE_PASS:-$KEYSTORE_PASS}"
    KEY_ALIAS="${FREERAR_ANDROID_KEY_ALIAS:-$KEY_ALIAS}"
elif [ -f "$HERE/freerar.keystore" ]; then
    KEYSTORE="$HERE/freerar.keystore"
fi
if [ -z "$KEYSTORE" ]; then
    KEYSTORE="$BUILD/debug.keystore"
    KEYSTORE_PASS="android"
    KEY_ALIAS="androiddebugkey"
    if [ ! -f "$KEYSTORE" ]; then
        keytool -genkeypair -keystore "$KEYSTORE" -storepass "$KEYSTORE_PASS" -alias "$KEY_ALIAS" \
            -keypass "$KEYSTORE_PASS" -dname "CN=FreeRAR Debug,O=FreeRAR,C=US" \
            -keyalg RSA -keysize 2048 -validity 10000 >/dev/null 2>&1
    fi
fi
rm -f "$OUTPUT"
"$APKSIGNER" sign --ks "$KEYSTORE" --ks-pass "pass:$KEYSTORE_PASS" \
    --ks-key-alias "$KEY_ALIAS" --key-pass "pass:$KEYSTORE_PASS" \
    --min-sdk-version 29 --out "$OUTPUT" "$BUILD/aligned.apk"
"$APKSIGNER" verify "$OUTPUT"

echo "Built $OUTPUT ($(du -h "$OUTPUT" | awk '{print $1}'))"

#!/usr/bin/env bash
# FreeRAR — host tests for the Android native extractor C core
# (packaging/android/app/jni/freerar_android.c compiled with -DFREERAR_HOST_TEST
# against the system libarchive). Requires a C compiler and libarchive headers.
# SPDX-License-Identifier: GPL-3.0-or-later
set -u
exec </dev/null

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
FRAR="${FRAR:-$ROOT/target/release/frar}"
SRC="$ROOT/packaging/android/app/jni/freerar_android.c"
CC_BIN="${CC:-cc}"

if [ ! -x "$FRAR" ]; then
    echo "error: frar binary not found at $FRAR (run 'make cli' first)" >&2
    exit 2
fi
if ! command -v "$CC_BIN" >/dev/null 2>&1; then
    echo "skip: no C compiler; Android extractor host tests skipped"
    exit 0
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/freerar-android-extract.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
cd "$WORK" || exit 2

PASS=0
FAIL=0
ok()  { PASS=$((PASS + 1)); printf '  ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf '  FAIL %s\n' "$1"; }
check() { local d="$1"; shift; if "$@" >/dev/null 2>&1; then ok "$d"; else bad "$d"; fi; }

HOST="$WORK/extract_host"
if "$CC_BIN" -O2 -DFREERAR_HOST_TEST -o "$HOST" "$SRC" -larchive 2> "$WORK/cc.log"; then
    ok "compile extractor core against host libarchive"
else
    bad "compile extractor core against host libarchive"
    cat "$WORK/cc.log"
    echo
    echo "passed: $PASS   failed: $FAIL"
    exit 1
fi

echo "== fixtures =="
mkdir -p src/dir
printf 'hello android\n' > src/a.txt
printf 'nested\n' > src/dir/b.txt
printf 'compressed payload line\n%.0s' $(seq 1 200) > src/repeat.txt
(cd src && "$FRAR" c -q "$WORK/plain.zip" a.txt dir repeat.txt)
(cd src && "$FRAR" c -q "$WORK/plain.7z" a.txt dir)
(cd src && "$FRAR" c -q --zipcrypto --password 'pw123' "$WORK/enc.zip" a.txt dir)
(cd src && "$FRAR" c -q "$WORK/only.txt.gz" a.txt)
check "fixtures created" test -f "$WORK/plain.zip" -a -f "$WORK/enc.zip" -a -f "$WORK/only.txt.gz"

# Python builds a tar with malicious paths + a symlink.
python3 - <<'PYEOF'
import io, tarfile
with tarfile.open('evil.tar', 'w') as t:
    def add(name, data=b'', typ=tarfile.REGTYPE, link=''):
        ti = tarfile.TarInfo(name); ti.type = typ; ti.mode = 0o644
        ti.size = len(data) if typ == tarfile.REGTYPE else 0
        ti.linkname = link
        t.addfile(ti, io.BytesIO(data) if typ == tarfile.REGTYPE else None)
    add('../escape_up.txt', b'x')
    add('/abs_escape.txt', b'x')
    add('a/../../escape_nested.txt', b'x')
    add('good.txt', b'good')
    add('bad_link', typ=tarfile.SYMTYPE, link='/etc/passwd')
PYEOF

echo "== plain zip =="
OUT="$WORK/out_zip"
if "$HOST" "$WORK/plain.zip" "$OUT" > "$WORK/o1.log" 2>&1; then ok "extract plain zip"; else bad "extract plain zip"; cat "$WORK/o1.log"; fi
check "file a.txt content" grep -q 'hello android' "$OUT/a.txt"
check "nested dir/b.txt content" grep -q 'nested' "$OUT/dir/b.txt"
check "repeat.txt content size" bash -c "[ \$(wc -c < '$OUT/repeat.txt') -eq \$(wc -c < src/repeat.txt) ]"

echo "== 7z =="
OUT="$WORK/out_7z"
if "$HOST" "$WORK/plain.7z" "$OUT" > "$WORK/o2.log" 2>&1; then ok "extract 7z"; else bad "extract 7z"; cat "$WORK/o2.log"; fi
check "7z extracted a.txt" grep -q 'hello android' "$OUT/a.txt"

echo "== encrypted zip (ZipCrypto): password states =="
OUT="$WORK/out_enc"
"$HOST" "$WORK/enc.zip" "$OUT" > "$WORK/o3.log" 2>&1; rc_nopass=$?
check "no password -> exit 1 (PASSWORD_REQUIRED)" test "$rc_nopass" -eq 1
check "no password message" grep -q 'PASSWORD_REQUIRED' "$WORK/o3.log"
rm -rf "$OUT"
"$HOST" "$WORK/enc.zip" "$OUT" wrongpw > "$WORK/o4.log" 2>&1; rc_wrong=$?
check "wrong password -> exit 2 (WRONG_PASSWORD)" test "$rc_wrong" -eq 2
check "wrong password message" grep -q 'WRONG_PASSWORD' "$WORK/o4.log"
rm -rf "$OUT"
if "$HOST" "$WORK/enc.zip" "$OUT" pw123 > "$WORK/o5.log" 2>&1; then ok "correct password extracts"; else bad "correct password extracts"; cat "$WORK/o5.log"; fi
check "decrypted a.txt content" grep -q 'hello android' "$OUT/a.txt"

echo "== path traversal and symlink safety =="
OUT="$WORK/cage/out"
mkdir -p "$WORK/cage"
"$HOST" "$WORK/evil.tar" "$OUT" > "$WORK/o6.log" 2>&1
check "good entry extracted" test -f "$OUT/good.txt"
check "no ../ escape" bash -c "test ! -e '$WORK/cage/escape_up.txt' && test ! -e '$WORK/escape_up.txt' && test ! -e '$WORK/cage/out/escape_up.txt'"
check "nested ../ escape blocked" bash -c "test ! -e '$WORK/cage/escape_nested.txt' && test ! -e '$WORK/cage/out/a' && test ! -e '$WORK/escape_nested.txt'"
check "absolute entry not extracted" bash -c "test ! -e /abs_escape.txt && test ! -e '$OUT/abs_escape.txt'"
check "symlink entry skipped" test ! -e "$OUT/bad_link"

echo "== raw single-file stream (.gz) =="
OUT="$WORK/out_raw"
if "$HOST" "$WORK/only.txt.gz" "$OUT" > "$WORK/o7.log" 2>&1; then ok "extract raw gz"; else bad "extract raw gz"; cat "$WORK/o7.log"; fi
check "raw output name derived from archive (only.txt)" test -f "$OUT/only.txt"
check "raw output content" grep -q 'hello android' "$OUT/only.txt"

echo "== invalid input =="
head -c 256 /dev/zero > "$WORK/zero.bin"
"$HOST" "$WORK/zero.bin" "$WORK/out_bad" > "$WORK/o8.log" 2>&1; rc_bad=$?
check "garbage archive -> exit 3" test "$rc_bad" -eq 3
check "garbage archive error message" grep -q '^ERROR:' "$WORK/o8.log"

echo
echo "passed: $PASS   failed: $FAIL"
[ "$FAIL" -eq 0 ]

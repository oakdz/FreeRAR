#!/usr/bin/env bash
# FreeRAR — CLI integration test suite
# Usage: tests/run_tests.sh   (or FREERAR=/path/to/freerar tests/run_tests.sh)
# SPDX-License-Identifier: GPL-3.0-or-later
set -u
# Never let a terminal stdin block an overwrite prompt in tests.
exec </dev/null

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
FREERAR="${FREERAR:-$ROOT/build/freerar}"

if [ ! -x "$FREERAR" ]; then
    echo "error: freerar binary not found at $FREERAR (run 'make cli' first)" >&2
    exit 2
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/freerar-tests.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
cd "$WORK" || exit 2

PASS=0
FAIL=0
ok()   { PASS=$((PASS + 1)); printf '  ok   %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '  FAIL %s\n' "$1"; }
check() { # check <description> <command...>
    local desc="$1"; shift
    if "$@" >/dev/null 2>&1; then ok "$desc"; else bad "$desc"; fi
}
expect_fail() { # expect_fail <description> <command...>
    local desc="$1"; shift
    if "$@" >/dev/null 2>&1; then bad "$desc (expected failure)"; else ok "$desc"; fi
}

FORMATS="7z zip tar tar.gz tar.xz tar.bz2 tar.zst"

echo "== fixtures =="
mkdir -p src/sub/deep src/empty
printf 'hello freerar\n' > src/a.txt
printf 'line of text for compression\n%.0s' $(seq 1 2000) > src/sub/repeat.txt
head -c 120000 /dev/urandom > src/sub/deep/random.bin
printf 'unicode content\n' > "src/héllo 世界.txt"
ln -s a.txt src/link
ln -s sub/repeat.txt src/deep_link
printf 'temp file\n' > src/skip.tmp

echo "== help and version =="
check "--help exits 0" "$FREERAR" --help
check "--version exits 0" "$FREERAR" --version
expect_fail "unknown command fails" "$FREERAR" frobnicate
expect_fail "create without inputs fails" "$FREERAR" c onlyarchive.7z

echo "== create / list / test / extract round-trip =="
for fmt in $FORMATS; do
    out="round.$fmt"
    if "$FREERAR" c -q "$out" src >/dev/null 2>&1; then
        ok "create $fmt"
    else
        bad "create $fmt"
        continue
    fi
    check "list $fmt" bash -c "\"$FREERAR\" l \"$out\" | grep -q 'src/a.txt'"
    check "test $fmt" "$FREERAR" t -q "$out"
    rm -rf "ex_$fmt"
    check "extract $fmt" "$FREERAR" x -q -C "ex_$fmt" "$out"
    check "$fmt content matches" diff -r src "ex_$fmt/src"
    check "$fmt symlink preserved" test -L "ex_$fmt/src/link"
    check "$fmt empty dir preserved" test -d "ex_$fmt/src/empty"
    check "$fmt unicode name preserved" test -f "ex_$fmt/src/héllo 世界.txt"
done

echo "== format inference and explicit -f =="
"$FREERAR" c -q explicit.bin -f zip src/a.txt >/dev/null 2>&1
check "explicit -f zip on unknown extension" bash -c "\"$FREERAR\" l explicit.bin | grep -q 'a.txt'"
check "info reports entries" bash -c "\"$FREERAR\" i explicit.bin | grep -q 'Entries:'"

echo "== compression levels =="
"$FREERAR" c -q -0 -f zip level0.zip src/sub/repeat.txt >/dev/null 2>&1
"$FREERAR" c -q -9 -f zip level9.zip src/sub/repeat.txt >/dev/null 2>&1
s0=$(wc -c < level0.zip); s9=$(wc -c < level9.zip)
if [ "$s9" -lt "$s0" ]; then ok "zip level 9 smaller than level 0 ($s9 < $s0)"; else bad "zip level 9 smaller than level 0 ($s9 vs $s0)"; fi
"$FREERAR" c -q -9 -f 7z level9.7z src/sub/repeat.txt >/dev/null 2>&1
if [ "$(wc -c < level9.7z)" -lt "$(wc -c < src/sub/repeat.txt)" ]; then ok "7z compresses"; else bad "7z compresses"; fi
for fmt in tar.gz tar.xz tar.bz2 tar.zst; do
    "$FREERAR" c -q -6 "$fmt.out.$fmt" src/sub/repeat.txt >/dev/null 2>&1
    if [ "$(wc -c < "$fmt.out.$fmt")" -lt "$(wc -c < src/sub/repeat.txt)" ]; then ok "$fmt compresses"; else bad "$fmt compresses"; fi
done

echo "== excludes and dereference =="
"$FREERAR" c -q --exclude '*.tmp' --exclude '*.bin' excl.zip src >/dev/null 2>&1
if "$FREERAR" l -s excl.zip | grep -q 'skip.tmp'; then bad "exclude *.tmp"; else ok "exclude *.tmp"; fi
if "$FREERAR" l -s excl.zip | grep -q 'random.bin'; then bad "exclude *.bin"; else ok "exclude *.bin"; fi
check "exclude keeps other files" bash -c "\"$FREERAR\" l -s excl.zip | grep -q 'src/a.txt'"
"$FREERAR" c -q -L deref.zip src/link >/dev/null 2>&1
check "dereference stores regular file" bash -c "\"$FREERAR\" l deref.zip | grep -Eq ' +-rw'"

echo "== extraction filters =="
rm -rf selout && "$FREERAR" x -q -C selout round.zip 'src/sub/repeat.txt' >/dev/null 2>&1
check "single-file pattern extracts file" test -f selout/src/sub/repeat.txt
check "single-file pattern skips others" bash -c "test ! -e selout/src/a.txt"
rm -rf dirout && "$FREERAR" x -q -C dirout round.zip 'src/sub' >/dev/null 2>&1
check "folder pattern extracts children" test -f dirout/src/sub/deep/random.bin
check "folder pattern skips siblings" bash -c "test ! -e dirout/src/a.txt"

echo "== overwrite policies =="
rm -rf ow && mkdir ow && printf 'from archive\n' > ow/a.txt
"$FREERAR" c -q one.zip ow/a.txt >/dev/null 2>&1
rm -rf owtest && mkdir owtest && printf 'local copy\n' > owtest/a.txt
"$FREERAR" x -q -o skip -C owtest one.zip >/dev/null 2>&1
check "skip keeps existing file" bash -c "grep -q 'local copy' owtest/a.txt"
"$FREERAR" x -q -o rename -C owtest one.zip >/dev/null 2>&1
check "rename writes 'a (1).txt' with archive content" bash -c "test -f 'owtest/a (1).txt' && grep -q 'from archive' 'owtest/a (1).txt'"
"$FREERAR" x -q -o overwrite -C owtest one.zip >/dev/null 2>&1
check "overwrite replaces existing file" bash -c "grep -q 'from archive' owtest/a.txt"

echo "== path traversal protection =="
if command -v python3 >/dev/null 2>&1; then
    python3 - <<'PYEOF'
import io, tarfile
with tarfile.open('evil.tar', 'w') as t:
    def add(name, data=b'', typ=tarfile.REGTYPE, link=''):
        ti = tarfile.TarInfo(name); ti.type = typ; ti.mode = 0o644
        ti.size = len(data) if typ == tarfile.REGTYPE else 0; ti.linkname = link
        t.addfile(ti, io.BytesIO(data) if typ == tarfile.REGTYPE else None)
    add('../escape_up.txt', b'x')
    add('/escape_abs.txt', b'x')
    add('a/../../escape_nested.txt', b'x')
    add('good.txt', b'good')
    add('bad_link', typ=tarfile.SYMTYPE, link='/etc/passwd')
    add('bad_rel_link', typ=tarfile.SYMTYPE, link='../../outside')
    add('good_link', typ=tarfile.SYMTYPE, link='good.txt')
PYEOF
    mkdir -p cage/inner
    "$FREERAR" x -q -C cage/inner evil.tar >/dev/null 2>&1
    check "no ../ escape" bash -c "test ! -e cage/escape_up.txt && test ! -e cage/inner/escape_up.txt"
    check "no nested ../ escape" bash -c "test ! -e cage/escape_nested.txt && test ! -e cage/inner/escape_nested.txt"
    check "absolute-leading name stays inside destination" bash -c "test -f cage/inner/escape_abs.txt && test ! -e /escape_abs.txt"
    check "safe entry extracted" test -f cage/inner/good.txt
    check "absolute symlink rejected" bash -c "test ! -L cage/inner/bad_link"
    check "escaping relative symlink rejected" bash -c "test ! -L cage/inner/bad_rel_link"
    check "safe symlink created" bash -c "test -L cage/inner/good_link"
    "$FREERAR" x -q --no-symlinks -C nosym evil.tar good_link >/dev/null 2>&1
    check "no-symlinks option creates no links" bash -c "test -z \"\$(find nosym -type l 2>/dev/null)\""
else
    echo "  skip path traversal tests (python3 not found)"
fi

echo "== corruption detection =="
cp round.zip broken.zip
head -c 200 round.zip > broken.zip
expect_fail "truncated zip fails test" "$FREERAR" t -q broken.zip
head -c 300 round.tar.gz > broken.tar.gz
expect_fail "truncated tar.gz fails test" "$FREERAR" t -q broken.tar.gz
expect_fail "nonexistent archive fails list" "$FREERAR" l -s does_not_exist.7z

echo "== progress output is quiet with -q =="
out=$("$FREERAR" t -q round.zip 2>&1)
if printf '%s' "$out" | grep -q 'OK'; then ok "test prints OK"; else bad "test prints OK"; fi

echo
echo "passed: $PASS   failed: $FAIL"
[ "$FAIL" -eq 0 ]

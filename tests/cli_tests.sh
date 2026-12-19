#!/usr/bin/env bash
# FreeRAR CLI tests for the Rust `frar` binary: formats, encryption, convert, limits, JSON, exit codes.
# Usage: FRAR=target/debug/frar tests/cli_tests.sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -u
# Never let a terminal stdin block an overwrite prompt in tests.
exec </dev/null

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FRAR="${FRAR:-$ROOT/target/debug/frar}"
REF="$ROOT/tests/zip_crypto_ref.py"
if [ ! -x "$FRAR" ]; then
    echo "error: frar binary not found at $FRAR (run 'cargo build' first)" >&2
    exit 2
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/frar-tests.XXXXXX")"
trap 'chmod -R u+w "$WORK" 2>/dev/null; rm -rf "$WORK"' EXIT
cd "$WORK" || exit 2

PASS=0
FAIL=0
SKIP=0
ok()   { PASS=$((PASS + 1)); printf '  ok   %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '  FAIL %s\n' "$1"; }
skip() { SKIP=$((SKIP + 1)); printf '  skip %s\n' "$1"; }
check() { local d="$1"; shift; if "$@" >/dev/null 2>&1; then ok "$d"; else bad "$d"; fi; }
expect_code() { # expect_code <desc> <code> <cmd...>
    local d="$1" want="$2"; shift 2
    "$@" >/dev/null 2>&1
    local got=$?
    if [ "$got" -eq "$want" ]; then ok "$d"; else bad "$d (expected exit $want, got $got)"; fi
}

echo "== fixtures =="
mkdir -p src/sub/deep src/empty
printf 'hello frar\n' > src/a.txt
printf 'line of text for compression\n%.0s' $(seq 1 2000) > src/sub/repeat.txt
head -c 60000 /dev/urandom > src/sub/deep/random.bin
printf 'unicode content\n' > "src/héllo 世界.txt"
ln -s a.txt src/link
printf 'temp\n' > src/skip.tmp

echo "== basics =="
check "--help exits 0" "$FRAR" --help
check "--version exits 0" "$FRAR" --version
expect_code "unknown command exits 2" 2 "$FRAR" frobnicate
expect_code "create without inputs exits 2" 2 "$FRAR" c only.7z
check "formats table mentions zip and jar" bash -c "'$FRAR' formats | grep -q 'jar'"
check "hash prints sha256" bash -c "'$FRAR' hash src/a.txt | grep -Eq '^[0-9a-f]{64}  '"

echo "== round-trip: multi-file formats =="
MULTI="7z zip jar tar tar.gz tar.xz tar.bz2 tar.zst tar.lz4 cpio xar fr"
for fmt in $MULTI; do
    out="round.$fmt"
    if "$FRAR" c -q "$out" src >/dev/null 2>&1; then ok "create $fmt"; else bad "create $fmt"; continue; fi
    check "list $fmt" bash -c "'$FRAR' l -s '$out' | grep -q 'src/a.txt'"
    check "test $fmt" "$FRAR" t -q "$out"
    rm -rf "ex_$fmt"
    check "extract $fmt" "$FRAR" x -q -C "ex_$fmt" "$out"
    check "$fmt content matches" diff -r src "ex_$fmt/src"
    check "$fmt symlink preserved" test -L "ex_$fmt/src/link"
    check "$fmt unicode name preserved" test -f "ex_$fmt/src/héllo 世界.txt"
done
# Native .fr format: FR-X compression vs stored, and no encryption support
echo "== native .fr format =="
check "fr magic header" bash -c "head -c 7 round.fr | grep -q 'FREERAR'"
"$FRAR" c -q -0 store.fr src/sub/repeat.txt
"$FRAR" c -q -9 pack.fr src/sub/repeat.txt
if [ "$(wc -c < pack.fr)" -lt "$(wc -c < store.fr)" ]; then
    ok "fr level 9 smaller than level 0"
else
    bad "fr level 9 smaller than level 0"
fi
expect_code "fr rejects --password (not encryptable)" 3 "$FRAR" c -q --password x enc.fr src/a.txt

# ISO image: create + list + extract files (symlinks are not preserved by ISO 9660)
"$FRAR" c -q out.iso src >/dev/null 2>&1 && ok "create iso" || bad "create iso"
check "test iso" "$FRAR" t -q out.iso
rm -rf ex_iso && "$FRAR" x -q -C ex_iso out.iso >/dev/null 2>&1
check "iso extracts files" bash -c "test -f 'ex_iso/src/a.txt' && test -f 'ex_iso/src/sub/repeat.txt'"

echo "== jar manifest =="
"$FRAR" c -q app.jar src >/dev/null 2>&1
check "jar auto-adds META-INF/MANIFEST.MF" bash -c "'$FRAR' l -s app.jar | grep -q 'META-INF/MANIFEST.MF'"
rm -rf ex_jar && "$FRAR" x -q -C ex_jar app.jar >/dev/null 2>&1
check "jar manifest says Manifest-Version" bash -c "grep -q 'Manifest-Version: 1.0' ex_jar/META-INF/MANIFEST.MF"

echo "== round-trip: single-file compression formats =="
for fmt in gz bz2 xz zst lz4; do
    out="only.txt.$fmt"
    if "$FRAR" c -q -6 "$out" src/sub/repeat.txt >/dev/null 2>&1; then ok "create $fmt"; else bad "create $fmt"; continue; fi
    check "$fmt compresses" test "$(wc -c < "$out")" -lt "$(wc -c < src/sub/repeat.txt)"
    rm -rf "ex_$fmt"
    check "extract $fmt" "$FRAR" x -q -C "ex_$fmt" "$out"
    check "$fmt content matches" cmp "ex_$fmt/only.txt" src/sub/repeat.txt
done
expect_code "single-file format rejects archive inputs" 1 "$FRAR" c -q bad.gz src

echo "== excludes, dereference, compression levels =="
"$FRAR" c -q --exclude '*.tmp' --exclude '*.bin' excl.zip src >/dev/null 2>&1
check "exclude *.tmp" bash -c "! '$FRAR' l -s excl.zip | grep -q 'skip.tmp'"
check "exclude *.bin" bash -c "! '$FRAR' l -s excl.zip | grep -q 'random.bin'"
"$FRAR" c -q -L deref.zip src/link >/dev/null 2>&1
check "dereference stores regular file" bash -c "'$FRAR' l deref.zip | grep -Eq ' +-rw'"
"$FRAR" c -q -0 -f zip lv0.zip src/sub/repeat.txt >/dev/null 2>&1
"$FRAR" c -q -9 -f zip lv9.zip src/sub/repeat.txt >/dev/null 2>&1
if [ "$(wc -c < lv9.zip)" -lt "$(wc -c < lv0.zip)" ]; then ok "level 9 smaller than level 0"; else bad "level 9 smaller than level 0"; fi

echo "== extraction filters and overwrite policies =="
rm -rf sel && "$FRAR" x -q -C sel round.zip 'src/sub/repeat.txt' >/dev/null 2>&1
check "single-file pattern extracts file" test -f sel/src/sub/repeat.txt
check "single-file pattern skips others" bash -c "test ! -e sel/src/a.txt"
rm -rf dsel && "$FRAR" x -q -C dsel round.zip 'src/sub' >/dev/null 2>&1
check "folder pattern extracts children" test -f dsel/src/sub/deep/random.bin
check "folder pattern skips siblings" bash -c "test ! -e dsel/src/a.txt"

rm -rf ow && mkdir ow && printf 'from archive\n' > ow/a.txt
"$FRAR" c -q one.zip ow/a.txt >/dev/null 2>&1
rm -rf owtest && mkdir owtest && printf 'local copy\n' > owtest/a.txt
"$FRAR" x -q -o skip -C owtest one.zip >/dev/null 2>&1
check "skip keeps existing file" bash -c "grep -q 'local copy' owtest/a.txt"
"$FRAR" x -q -o rename -C owtest one.zip >/dev/null 2>&1
check "rename writes 'a (1).txt'" bash -c "test -f 'owtest/a (1).txt' && grep -q 'from archive' 'owtest/a (1).txt'"
"$FRAR" x -q -o overwrite -C owtest one.zip >/dev/null 2>&1
check "overwrite replaces existing file" bash -c "grep -q 'from archive' owtest/a.txt"

echo "== encryption: AES-256 (native) =="
"$FRAR" c -q --password 's3cr3t!' enc.zip src >/dev/null 2>&1
check "create encrypted AES zip" test -f enc.zip
check "list marks encrypted entries" bash -c "'$FRAR' l enc.zip | grep -q '\[encrypted\]'"
check "test with correct password" "$FRAR" t -q --password 's3cr3t!' enc.zip
expect_code "test with wrong password exits 5" 5 "$FRAR" t -q --password wrong enc.zip
expect_code "extract without password exits 5" 5 "$FRAR" x -q -C nopw enc.zip
rm -rf exh && "$FRAR" x -q -C exh --password 's3cr3t!' enc.zip >/dev/null 2>&1
check "extract encrypted zip matches source" diff -r src exh/src
check "encrypted symlink preserved" test -L exh/src/link
printf 's3cr3t!\n' > pw.txt
check "test with --password-file" "$FRAR" t -q --password-file pw.txt enc.zip
check "create from docker-style -0..-9 works with alias 'create'" bash -c "'$FRAR' create -q -5 -f 7z alias.7z src/a.txt >/dev/null && '$FRAR' t -q alias.7z"

echo "== encryption: ZipCrypto (legacy, interoperable) =="
"$FRAR" c -q --password legacy --zipcrypto enc_zc.zip src >/dev/null 2>&1
check "create ZipCrypto zip" test -f enc_zc.zip
check "test ZipCrypto with password" "$FRAR" t -q --password legacy enc_zc.zip
expect_code "ZipCrypto wrong password exits 5" 5 "$FRAR" t -q --password nope enc_zc.zip
rm -rf exz && "$FRAR" x -q -C exz --password legacy enc_zc.zip >/dev/null 2>&1
check "ZipCrypto extract matches source" diff -r src exz/src
if python3 -c "import cryptography" >/dev/null 2>&1; then
    check "independent Python verifies our AES zip" python3 "$REF" verify-aes enc.zip 's3cr3t!'
    check "independent Python zipfile decrypts our ZipCrypto zip" python3 "$REF" verify-zipcrypto enc_zc.zip legacy
    rm -rf ref && mkdir ref && cd ref
    python3 "$REF" make-aes ref_aes.zip 'P@ss w0rd!' 'hello.txt=Hello from the independent reference writer!' 'dir/nested.txt=nested content' >/dev/null
    check "test reference AES zip" "$FRAR" t -q --password 'P@ss w0rd!' ref_aes.zip
    check "extract reference AES zip" "$FRAR" x -q -C out --password 'P@ss w0rd!' ref_aes.zip
    check "reference AES content matches" bash -c "grep -q 'independent reference writer' out/hello.txt && test -f out/dir/nested.txt"
    python3 "$REF" make-zipcrypto ref_zc.zip 'legacy pw' 'a.txt=zipcrypto reference content' >/dev/null
    check "extract reference ZipCrypto zip" "$FRAR" x -q -C out2 --password 'legacy pw' ref_zc.zip
    check "reference ZipCrypto content matches" bash -c "grep -q 'zipcrypto reference content' out2/a.txt"
    cd "$WORK"
else
    skip "encryption cross-check (python3 + cryptography not available)"
fi
# Encrypted JAR
"$FRAR" c -q --password jarPW app_enc.jar src/a.txt >/dev/null 2>&1
check "encrypted jar test" "$FRAR" t -q --password jarPW app_enc.jar
rm -rf ej && "$FRAR" x -q -C ej --password jarPW app_enc.jar >/dev/null 2>&1
check "encrypted jar keeps manifest" test -f ej/META-INF/MANIFEST.MF
expect_code "encrypting unsupported format exits 3" 3 "$FRAR" c -q -f 7z --password x nope.7z src/a.txt
expect_code "encryption wrong format (explicit) exits 3" 3 "$FRAR" c -q -f tar --password x nope.tar src/a.txt

echo "== convert =="
"$FRAR" convert -q round.jar conv.tar.zst >/dev/null 2>&1
check "convert jar -> tar.zst passes test" "$FRAR" t -q conv.tar.zst
"$FRAR" convert -q --new-password newpw conv.tar.zst conv_enc.zip >/dev/null 2>&1
check "convert to encrypted zip" "$FRAR" t -q --password newpw conv_enc.zip
rm -rf cex && "$FRAR" x -q -C cex --password newpw conv_enc.zip >/dev/null 2>&1
check "converted archive content matches" bash -c "test -f cex/src/a.txt && test -f 'cex/src/héllo 世界.txt'"

echo "== safe extraction limits (exit 6) =="
rm -rf lim
expect_code "--max-entries blocks" 6 "$FRAR" x -q -C lim -o overwrite --max-entries 2 round.zip
rm -rf lim
expect_code "--max-file-size blocks" 6 "$FRAR" x -q -C lim -o overwrite --max-file-size 1K round.zip
rm -rf lim
expect_code "--max-total-size blocks" 6 "$FRAR" x -q -C lim -o overwrite --max-total-size 5K round.zip
rm -rf lim

echo "== checksum verification (.sha256) =="
"$FRAR" hash round.tar.xz > round.tar.xz.sha256
check "verify .sha256 sidecar" "$FRAR" verify round.tar.xz.sha256
check "verify archive locates its .sha256 sidecar" "$FRAR" verify round.tar.xz
cp round.tar.xz tampered.tar.xz
printf 'x' >> tampered.tar.xz
"$FRAR" hash round.tar.xz | sed 's/round.tar.xz/tampered.tar.xz/' > tampered.tar.xz.sha256
expect_code "verify catches mismatch (exit 1)" 1 "$FRAR" verify tampered.tar.xz.sha256
expect_code "verify fails on changed archive via sidecar" 1 "$FRAR" verify tampered.tar.xz
sha256sum round.tar.xz > gnu.sha256 2>/dev/null && check "verify GNU sha256sum format" "$FRAR" verify gnu.sha256 || true
f=$(sha256sum round.tar.xz | cut -d' ' -f1); printf '%s\n' "$f" > round.tar.xz.sha256
check "verify bare-hash sidecar format" "$FRAR" verify round.tar.xz
expect_code "verify missing checksum file exits 1" 1 "$FRAR" verify round.zip

echo "== add / delete (rewrite-based editing) =="
"$FRAR" c -q edit.tar.xz src >/dev/null 2>&1
printf 'added entry\n' > added.txt
check "add file to archive" "$FRAR" add edit.tar.xz added.txt
check "added entry present" bash -c "'$FRAR' l -s edit.tar.xz | grep -q 'added.txt'"
check "archive valid after add" "$FRAR" t -q edit.tar.xz
check "delete entry" "$FRAR" delete edit.tar.xz '=added.txt'
check "deleted entry gone" bash -c "! '$FRAR' l -s edit.tar.xz | grep -q 'added.txt'"
check "remaining entry intact after delete" bash -c "'$FRAR' l -s edit.tar.xz | grep -q 'src/a.txt'"
"$FRAR" c -q -f zip explicit.bin src/a.txt >/dev/null 2>&1
"$FRAR" c -q --password epw ed.zip src/a.txt >/dev/null 2>&1
check "add to encrypted zip" "$FRAR" add --password epw ed.zip added.txt
check "test encrypted zip after add" "$FRAR" t -q --password epw ed.zip
check "added entry stays encrypted" bash -c "'$FRAR' l ed.zip | grep -q 'added.txt  \[encrypted\]'"
check "delete from encrypted zip" "$FRAR" delete --password epw ed.zip '=added.txt'
expect_code "delete from encrypted without password exits 5" 5 "$FRAR" delete ed.zip '=src/a.txt'
expect_code "add to archive with unknown extension exits 3" 3 "$FRAR" add explicit.bin added.txt
expect_code "delete nonexistent entry fails" 1 "$FRAR" delete edit.tar.xz '=nope.txt'

echo "== JSON output =="
if command -v python3 >/dev/null 2>&1; then
    for cmd in "l --json round.zip" "i --json round.zip" "formats --json"; do
        if "$FRAR" $cmd 2>/dev/null | python3 -c "import json,sys; json.load(sys.stdin)" >/dev/null 2>&1; then
            ok "valid JSON: $cmd"
        else
            bad "valid JSON: $cmd"
        fi
    done
    check "list JSON has entries and total" bash -c "'$FRAR' l --json round.jar | python3 -c 'import json,sys; d=json.load(sys.stdin); assert d[\"entry_count\"]>0 and \"entries\" in d'"
    check "info JSON reports encryption flag" bash -c "'$FRAR' i --json enc.zip | python3 -c 'import json,sys; d=json.load(sys.stdin); assert d[\"encrypted_entries\"]>0'"
else
    skip "JSON validation (python3 not available)"
fi

echo "== exit codes =="
expect_code "missing archive exits 1" 1 "$FRAR" l -s does_not_exist.7z
cp round.zip trunc.zip && head -c 120 round.zip > trunc.zip
expect_code "truncated zip exits 4" 4 "$FRAR" t -q trunc.zip
: > empty.bin
expect_code "empty file exits 3" 3 "$FRAR" t -q empty.bin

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
    "$FRAR" x -q -C cage/inner evil.tar >/dev/null 2>&1
    check "no ../ escape" bash -c "test ! -e cage/escape_up.txt && test ! -e cage/inner/escape_up.txt"
    check "no nested ../ escape" bash -c "test ! -e cage/escape_nested.txt && test ! -e cage/inner/escape_nested.txt"
    check "absolute-leading name stays inside destination" bash -c "test -f cage/inner/escape_abs.txt && test ! -e /escape_abs.txt"
    check "safe entry extracted" test -f cage/inner/good.txt
    check "absolute symlink rejected" bash -c "test ! -L cage/inner/bad_link"
    check "escaping relative symlink rejected" bash -c "test ! -L cage/inner/bad_rel_link"
    check "safe symlink created" test -L cage/inner/good_link
else
    skip "path traversal fixtures (python3 not available)"
fi

echo
echo "passed: $PASS   failed: $FAIL   skipped: $SKIP"
[ "$FAIL" -eq 0 ]

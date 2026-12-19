#!/usr/bin/env bash
# FreeRAR — Android/Termux helper tests (frar-pick + termux-install.sh)
# Runs on the host Linux runner with a mock termux-storage-get.
# Requires target/release/frar (or FRAR=/path/to/frar).
# SPDX-License-Identifier: GPL-3.0-or-later
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
FRAR="${FRAR:-$ROOT/target/release/frar}"
PICK="$ROOT/packaging/android/frar-pick"
TERMUX_INSTALL="$ROOT/packaging/android/termux-install.sh"

if [ ! -x "$FRAR" ]; then
    echo "error: frar binary not found at $FRAR (run 'make cli' first)" >&2
    exit 2
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/freerar-android-tests.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
cd "$WORK" || exit 2

PASS=0
FAIL=0
ok()  { PASS=$((PASS + 1)); printf '  ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf '  FAIL %s\n' "$1"; }
check() { local d="$1"; shift; if "$@" >/dev/null 2>&1; then ok "$d"; else bad "$d"; fi; }

echo "== script syntax =="
check "frar-pick syntax" bash -n "$PICK"
check "termux-install.sh syntax" bash -n "$TERMUX_INSTALL"

echo "== fixtures =="
mkdir -p src/dir
printf 'hello android\n' > src/a.txt
printf 'nested file\n' > src/dir/b.txt
(cd src && "$FRAR" c -q "$WORK/plain.zip" a.txt dir)
(cd src && "$FRAR" c -q --password 'pw123' "$WORK/enc.zip" a.txt)
check "plain.zip fixture created" test -f "$WORK/plain.zip"
check "enc.zip fixture created" test -f "$WORK/enc.zip"

# Mock Termux:API file picker: copies FAKE_PICK_SRC to destination $1.
mkdir -p "$WORK/fakebin"
cat > "$WORK/fakebin/termux-storage-get" <<'EOF'
#!/usr/bin/env bash
[ "${FAKE_PICK_EMPTY:-0}" = "1" ] && exit 0
cp "${FAKE_PICK_SRC:?}" "$1"
EOF
chmod +x "$WORK/fakebin/termux-storage-get"

run_pick() { # run_pick <dest> [extra env...]
    local dest="$1"; shift
    env PATH="$WORK/fakebin:$PATH" FRAR_BIN="$FRAR" FRAR_PICK_DEST="$dest" "$@" \
        bash "$PICK"
}

echo "== frar-pick: plain archive =="
OUT1="$WORK/out1"
if run_pick "$OUT1" FAKE_PICK_SRC="$WORK/plain.zip" > "$WORK/pick1.log" 2>&1; then
    ok "frar-pick extracts plain zip"
else
    bad "frar-pick extracts plain zip"; cat "$WORK/pick1.log"
fi
check "extracted a.txt content" bash -c "find '$OUT1' -name a.txt -exec grep -q 'hello android' {} +"
check "extracted dir/b.txt content" bash -c "find '$OUT1' -name b.txt -exec grep -q 'nested file' {} +"
check "log mentions Extracted" bash -c "grep -q 'Extracted' '$WORK/pick1.log'"
check "destination is a timestamped subdir" bash -c "[ -d '$OUT1' ] && [ \$(ls -A '$OUT1' | wc -l) -ge 1 ]"

echo "== frar-pick: encrypted archive prompts for password =="
OUT2="$WORK/out2"
if printf 'pw123\n' | env PATH="$WORK/fakebin:$PATH" FRAR_BIN="$FRAR" FRAR_PICK_DEST="$OUT2" \
        FAKE_PICK_SRC="$WORK/enc.zip" bash "$PICK" > "$WORK/pick2.log" 2>&1; then
    ok "frar-pick decrypts with prompted password"
else
    bad "frar-pick decrypts with prompted password"; cat "$WORK/pick2.log"
fi
check "decrypted a.txt content" bash -c "find '$OUT2' -name a.txt -exec grep -q 'hello android' {} +"

echo "== frar-pick: wrong password fails and cleans up =="
OUT3="$WORK/out3"
if printf 'wrongpw\n' | env PATH="$WORK/fakebin:$PATH" FRAR_BIN="$FRAR" FRAR_PICK_DEST="$OUT3" \
        FAKE_PICK_SRC="$WORK/enc.zip" bash "$PICK" > "$WORK/pick3.log" 2>&1; then
    bad "frar-pick rejects wrong password"
else
    ok "frar-pick rejects wrong password"
fi
check "failed extraction left destination empty" bash -c "test -z \"\$(ls -A '$OUT3' 2>/dev/null)\""

echo "== frar-pick: error paths =="
if env PATH="$WORK/fakebin:$PATH" FRAR_BIN="$FRAR" FRAR_PICK_DEST="$WORK/out4" FAKE_PICK_EMPTY=1 \
        bash "$PICK" > "$WORK/pick4.log" 2>&1; then
    bad "cancelled picker exits non-zero"
else
    ok "cancelled picker exits non-zero"
fi
check "cancelled picker message" bash -c "grep -q 'No archive selected' '$WORK/pick4.log'"
if env PATH="/usr/bin:/bin" FRAR_BIN="$FRAR" FRAR_PICK_DEST="$WORK/out5" \
        bash "$PICK" > "$WORK/pick5.log" 2>&1; then
    bad "missing Termux:API is reported"
else
    ok "missing Termux:API is reported"
fi
check "missing Termux:API hint" bash -c "grep -q 'Termux:API' '$WORK/pick5.log'"

echo "== extensionless archive extraction (what frar-pick feeds frar) =="
cp "$WORK/plain.zip" "$WORK/archive-no-ext"
mkdir -p "$WORK/noext"
check "frar x detects format without extension" bash -c "'$FRAR' x -q -o rename -C '$WORK/noext' '$WORK/archive-no-ext' && test -f '$WORK/noext/a.txt'"

echo "== termux-install.sh outside Termux =="
if env -u PREFIX PATH="/usr/bin:/bin" bash "$TERMUX_INSTALL" > "$WORK/inst.log" 2>&1; then
    bad "termux-install refuses to run outside Termux"
else
    ok "termux-install refuses to run outside Termux"
fi
check "termux-install error message" bash -c "grep -q 'must run inside Termux' '$WORK/inst.log'"
check "termux-install --help works" bash -c "bash '$TERMUX_INSTALL' --help | grep -q 'frar-pick'"

echo
echo "passed: $PASS   failed: $FAIL"
[ "$FAIL" -eq 0 ]

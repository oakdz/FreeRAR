#!/usr/bin/env bash
# FreeRAR — Linux installer test suite (install.sh + self-extracting installer)
# Requires target/release/frar, gui/build/freerar-gui, gui/build/libfreerar_ffi.so.
# Usage: FRAR=... GUI=... FFI=... tests/installer_tests.sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -u
exec </dev/null

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
FRAR="${FRAR:-$ROOT/target/release/frar}"
GUI="${GUI:-$ROOT/gui/build/freerar-gui}"
FFI="${FFI:-$ROOT/gui/build/libfreerar_ffi.so}"

for f in "$FRAR" "$GUI" "$FFI"; do
    if [ ! -f "$f" ]; then
        echo "error: missing $f (build CLI and GUI first: make cli gui)" >&2
        exit 2
    fi
done

WORK="$(mktemp -d "${TMPDIR:-/tmp}/freerar-installer-tests.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
cd "$WORK" || exit 2

PASS=0
FAIL=0
ok()  { PASS=$((PASS + 1)); printf '  ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf '  FAIL %s\n' "$1"; }
check() { local d="$1"; shift; if "$@" >/dev/null 2>&1; then ok "$d"; else bad "$d"; fi; }

# Stage a bundle identical to the release tarball layout.
BUNDLE="$WORK/FreeRAR-0.1.0-linux-test"
mkdir -p "$BUNDLE"
cp "$FRAR" "$BUNDLE/frar"
cp "$GUI" "$BUNDLE/freerar-gui"
cp "$FFI" "$BUNDLE/libfreerar_ffi.so"
cp "$ROOT/packaging/freerar.desktop" "$ROOT/packaging/freerar.svg" "$BUNDLE/"
cp "$ROOT/docs/man/frar.1" "$BUNDLE/"
cp "$ROOT/README.md" "$ROOT/LICENSE" "$ROOT/CHANGELOG.md" "$ROOT/CODE_OF_CONDUCT.md" "$BUNDLE/"
cp -R "$ROOT/docs" "$BUNDLE/docs"
cp "$ROOT/packaging/linux/install.sh" "$BUNDLE/install.sh"
chmod +x "$BUNDLE/frar" "$BUNDLE/freerar-gui" "$BUNDLE/install.sh"

echo "== tarball install.sh (--prefix) =="
PREFIX="$WORK/prefix"
if "$BUNDLE/install.sh" --prefix "$PREFIX" > "$WORK/install1.log" 2>&1; then
    ok "install.sh --prefix succeeds"
else
    bad "install.sh --prefix succeeds"; sed -n '1,40p' "$WORK/install1.log"
fi
check "frar installed" test -x "$PREFIX/bin/frar"
check "freerar-gui installed" test -x "$PREFIX/bin/freerar-gui"
check "FFI library installed" test -f "$PREFIX/lib/libfreerar_ffi.so"
check "installed frar runs" bash -c "'$PREFIX/bin/frar' --version | grep -q '0\.1\.0'"
check "installed GUI resolves bundled FFI via RUNPATH" bash -c "ldd '$PREFIX/bin/freerar-gui' | grep -q 'libfreerar_ffi.so => $PREFIX/bin/../lib/libfreerar_ffi.so'"
check "desktop entry points at installed GUI" bash -c "grep -q '^Exec=$PREFIX/bin/freerar-gui' '$PREFIX/share/applications/freerar.desktop'"
check "desktop entry has TryExec" bash -c "grep -q '^TryExec=$PREFIX/bin/freerar-gui' '$PREFIX/share/applications/freerar.desktop'"
check "icon installed" test -f "$PREFIX/share/icons/hicolor/scalable/apps/freerar.svg"
check "man page installed" test -f "$PREFIX/share/man/man1/frar.1"
check "docs installed" test -f "$PREFIX/share/doc/freerar/README.md"
check "docs/docs installed" test -f "$PREFIX/share/doc/freerar/docs/USER-GUIDE.md"

echo "== uninstall =="
if "$BUNDLE/install.sh" --uninstall --prefix "$PREFIX" > "$WORK/uninstall.log" 2>&1; then
    ok "install.sh --uninstall succeeds"
else
    bad "install.sh --uninstall succeeds"; cat "$WORK/uninstall.log"
fi
check "frar removed" test ! -e "$PREFIX/bin/frar"
check "freerar-gui removed" test ! -e "$PREFIX/bin/freerar-gui"
check "FFI library removed" test ! -e "$PREFIX/lib/libfreerar_ffi.so"
check "desktop entry removed" test ! -e "$PREFIX/share/applications/freerar.desktop"
check "icon removed" test ! -e "$PREFIX/share/icons/hicolor/scalable/apps/freerar.svg"
check "man page removed" test ! -e "$PREFIX/share/man/man1/frar.1"
check "docs removed" test ! -e "$PREFIX/share/doc/freerar"

echo "== self-extracting installer =="
INST="$WORK/FreeRAR-0.1.0-linux-test-installer.sh"
if bash "$ROOT/packaging/linux/build-installer.sh" "$BUNDLE" "$INST" 0.1.0 testarch > "$WORK/build.log" 2>&1; then
    ok "build-installer.sh builds installer"
else
    bad "build-installer.sh builds installer"; cat "$WORK/build.log"
fi
check "installer is executable" test -x "$INST"
check "installer --version" bash -c "'$INST' --version | grep -q '0\.1\.0'"
check "installer --help" bash -c "'$INST' --help | grep -q -- '--uninstall'"

PREFIX2="$WORK/prefix2"
if "$INST" --prefix "$PREFIX2" > "$WORK/install2.log" 2>&1; then
    ok "self-extracting installer --prefix succeeds"
else
    bad "self-extracting installer --prefix succeeds"; cat "$WORK/install2.log"
fi
check "self-extracted frar runs" bash -c "'$PREFIX2/bin/frar' --version | grep -q '0\.1\.0'"
check "self-extracted GUI resolves bundled FFI" bash -c "ldd '$PREFIX2/bin/freerar-gui' | grep -q 'libfreerar_ffi.so => $PREFIX2/bin/../lib/libfreerar_ffi.so'"
check "no leftover temp dirs" bash -c "! ls '${TMPDIR:-/tmp}'/freerar-install.* >/dev/null 2>&1"

echo "== --user install (HOME override) =="
FAKE_HOME="$WORK/home"
mkdir -p "$FAKE_HOME"
if (cd / && HOME="$FAKE_HOME" "$INST" --user > "$WORK/install3.log" 2>&1); then
    ok "--user install succeeds"
else
    bad "--user install succeeds"; cat "$WORK/install3.log"
fi
check "user frar in ~/.local/bin" test -x "$FAKE_HOME/.local/bin/frar"
check "user GUI in ~/.local/bin" test -x "$FAKE_HOME/.local/bin/freerar-gui"
check "user FFI in ~/.local/lib" test -f "$FAKE_HOME/.local/lib/libfreerar_ffi.so"
check "user desktop entry" test -f "$FAKE_HOME/.local/share/applications/freerar.desktop"
check "user frar runs" bash -c "'$FAKE_HOME/.local/bin/frar' --version | grep -q '0\.1\.0'"
if (cd / && HOME="$FAKE_HOME" "$INST" --uninstall --user > "$WORK/uninstall3.log" 2>&1); then
    ok "--uninstall --user succeeds"
else
    bad "--uninstall --user succeeds"; cat "$WORK/uninstall3.log"
fi
check "user install cleaned" test ! -e "$FAKE_HOME/.local/bin/frar"

echo "== error handling =="
if [ "$(id -u)" -ne 0 ]; then
    if "$INST" --system >/dev/null 2>&1; then
        bad "--system without root is rejected"
    else
        ok "--system without root is rejected"
    fi
fi
if "$INST" --bogus-option >/dev/null 2>&1; then
    bad "unknown option rejected"
else
    ok "unknown option rejected"
fi

echo
echo "passed: $PASS   failed: $FAIL"
[ "$FAIL" -eq 0 ]

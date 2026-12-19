#!/usr/bin/env bash
# FreeRAR — Termux (Android) installer for the frar CLI
#
# Inside Termux (https://f-droid.org/packages/com.termux/):
#   curl -fsSL https://raw.githubusercontent.com/oakdz/FreeRAR/v0.1.0/packaging/android/termux-install.sh -o ~/freerar-install.sh
#   bash ~/freerar-install.sh
#
# Options:
#   --version X.Y.Z   Release tag to download (default 0.1.0)
#   --from-dir DIR    Build from a local FreeRAR checkout instead of downloading
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

VERSION="${FREERAR_VERSION:-0.1.0}"
REPO="${FREERAR_REPO:-oakdz/FreeRAR}"
FROM_DIR=""
SKIP_DEPS="${FREERAR_SKIP_DEPS:-0}"

usage() {
    cat <<EOF
FreeRAR Termux installer (Android)

Usage: bash termux-install.sh [options]

Options:
  --version X.Y.Z   Release to download from GitHub (default: ${VERSION})
  --from-dir DIR    Build from a local checkout instead of downloading
  -h, --help        Show this help

Installs:
  \$PREFIX/bin/frar          archive CLI (RAR/RAR5, 7z, ZIP, TAR, ISO, CAB, ...)
  \$PREFIX/bin/frar-pick     Android file-picker helper (Termux:API)
  \$PREFIX/share/man/man1/frar.1, shell completions
  ~/.shortcuts/FreeRAR Extract   Termux:Widget home-screen shortcut

Android file access: run 'termux-setup-storage' once and allow access, then
archives live under ~/storage/downloads (or ~/storage/shared).
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --version)
            shift
            if [ $# -eq 0 ]; then echo "error: --version needs a value" >&2; exit 2; fi
            VERSION="$1"
            ;;
        --from-dir)
            shift
            if [ $# -eq 0 ]; then echo "error: --from-dir needs a directory" >&2; exit 2; fi
            FROM_DIR="$1"
            ;;
        --no-deps) SKIP_DEPS=1 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "error: unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

if [ -z "${PREFIX:-}" ] || ! command -v pkg >/dev/null 2>&1; then
    echo "error: this installer must run inside Termux on Android." >&2
    echo "Install Termux from F-Droid (https://f-droid.org/packages/com.termux/), open it and run:" >&2
    echo "  curl -fsSL https://raw.githubusercontent.com/${REPO}/v${VERSION}/packaging/android/termux-install.sh -o ~/freerar-install.sh" >&2
    echo "  bash ~/freerar-install.sh" >&2
    exit 1
fi

if [ "$SKIP_DEPS" != "1" ]; then
    echo "==> Installing build dependencies (rust, libarchive, clang, make, pkg-config, curl, termux-api)..."
    pkg update -y >/dev/null 2>&1 || true
    pkg install -y rust libarchive clang make pkg-config curl termux-api </dev/null
fi
for tool in cargo rustc; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "error: $tool not found after pkg install" >&2
        exit 1
    fi
done

TMP="$(mktemp -d "${TMPDIR:-$PREFIX/tmp}/freerar-build.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

if [ -n "$FROM_DIR" ]; then
    SRC="$(cd "$FROM_DIR" && pwd)"
    echo "==> Building from local source: $SRC"
else
    echo "==> Downloading FreeRAR ${VERSION} source..."
    curl -fsSL "https://github.com/${REPO}/archive/refs/tags/v${VERSION}.tar.gz" </dev/null -o "$TMP/src.tar.gz"
    tar -xzf "$TMP/src.tar.gz" -C "$TMP"
    SRC="$TMP/FreeRAR-${VERSION}"
    if [ ! -d "$SRC" ]; then
        SRC="$(find "$TMP" -maxdepth 1 -mindepth 1 -type d | head -n 1)"
    fi
    if [ ! -f "$SRC/Cargo.toml" ]; then
        echo "error: downloaded source does not look like FreeRAR" >&2
        exit 1
    fi
fi

# Termux ships libarchive in $PREFIX/lib; point rustc/clang at it.
export LIBRARY_PATH="$PREFIX/lib${LIBRARY_PATH:+:$LIBRARY_PATH}"
export CPATH="$PREFIX/include${CPATH:+:$CPATH}"
export RUSTFLAGS="${RUSTFLAGS:-} -L native=$PREFIX/lib"

echo "==> Building frar (release)..."
(cd "$SRC" && cargo build --release --locked -p freerar-cli --bin frar </dev/null)

echo "==> Installing into $PREFIX ..."
install -Dm755 "$SRC/target/release/frar" "$PREFIX/bin/frar"
if [ -f "$SRC/docs/man/frar.1" ]; then
    install -Dm644 "$SRC/docs/man/frar.1" "$PREFIX/share/man/man1/frar.1"
fi

mkdir -p "$PREFIX/share/bash-completion/completions" \
         "$PREFIX/share/zsh/site-functions" \
         "$PREFIX/share/fish/vendor_completions.d"
"$PREFIX/bin/frar" completion bash > "$PREFIX/share/bash-completion/completions/frar" 2>/dev/null || true
"$PREFIX/bin/frar" completion zsh > "$PREFIX/share/zsh/site-functions/_frar" 2>/dev/null || true
"$PREFIX/bin/frar" completion fish > "$PREFIX/share/fish/vendor_completions.d/frar.fish" 2>/dev/null || true

if [ -f "$SRC/packaging/android/frar-pick" ]; then
    install -Dm755 "$SRC/packaging/android/frar-pick" "$PREFIX/bin/frar-pick"
fi

# Termux:Widget shortcut: one tap on the home screen opens the Android file
# picker (Termux:API) and extracts the chosen archive to ~/storage/downloads/FreeRAR.
mkdir -p "$HOME/.shortcuts"
cat > "$HOME/.shortcuts/FreeRAR Extract" <<EOF
#!/data/data/com.termux/files/usr/bin/bash
exec "$PREFIX/bin/frar-pick"
EOF
chmod 755 "$HOME/.shortcuts/FreeRAR Extract"

echo "==> Installed: $("$PREFIX/bin/frar" --version)"

if [ ! -d "$HOME/storage" ]; then
    echo
    echo "note: run 'termux-setup-storage' once and allow access so FreeRAR can read"
    echo "      downloads (~/storage/downloads, ~/storage/shared)."
fi

cat <<EOF

FreeRAR is ready in Termux.

  frar l ~/storage/downloads/file.rar            list archive contents
  frar x ~/storage/downloads/file.rar -C out/    extract (RAR/RAR5, 7z, ZIP, TAR, ...)
  frar x -p ~/storage/downloads/secret.zip -C out/   password prompt
  frar add / frar delete / frar convert / frar test / frar verify -- see frar --help

  frar-pick    pick an archive in Android's file picker and extract it to
               ~/storage/downloads/FreeRAR/<timestamp>/
               (needs the Termux:API app from F-Droid; the termux-api package
               is installed already; for password-protected archives it prompts)

  Home screen: install Termux:Widget (F-Droid) and add the "FreeRAR Extract"
  shortcut to run frar-pick with one tap.
EOF

#!/usr/bin/env bash
# FreeRAR Linux installer — installs frar, freerar-gui, libfreerar_ffi.so,
# desktop entry, icon, man page and docs. Works from an extracted release
# tarball or as a self-extracting installer (built by build-installer.sh).
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

FREERAR_VERSION="${FREERAR_VERSION:-0.1.0}"
FREERAR_ARCH="${FREERAR_ARCH:-$(uname -m)}"
SELF_EXTRACT="${SELF_EXTRACT:-0}"
PAYLOAD_MARKER="__FREERAR_PAYLOAD__"
TMP_DIR=""

usage() {
    cat <<EOF
FreeRAR ${FREERAR_VERSION} Linux installer (${FREERAR_ARCH})

Usage: $(basename "$0") [options]
       $(basename "$0") --uninstall [options]

Options:
  --user            Install for the current user under ~/.local (default when not root)
  --system          Install system-wide under /usr/local (default when root; needs sudo)
  --prefix DIR      Install under DIR (bin/, lib/, share/)
  --uninstall       Remove a previous installation from the chosen prefix
  --no-verify       Skip the post-install frar --version check
  -h, --help        Show this help
  -V, --version     Print version

Installed files:
  DIR/bin/frar, DIR/bin/freerar-gui
  DIR/lib/libfreerar_ffi.so
  DIR/share/applications/freerar.desktop
  DIR/share/icons/hicolor/scalable/apps/freerar.svg
  DIR/share/man/man1/frar.1
  DIR/share/doc/freerar/

The GUI needs Qt 6.8+ runtime (qt6-base, qt6-declarative) and libarchive;
the CLI needs libarchive.
EOF
}

log() { printf '==> %s\n' "$*"; }
err() { printf 'error: %s\n' "$*" >&2; }

cleanup() {
    if [ -n "$TMP_DIR" ] && [ -d "$TMP_DIR" ]; then
        rm -rf "$TMP_DIR"
    fi
}
trap cleanup EXIT

extract_payload() {
    local line
    line="$(awk -v m="$PAYLOAD_MARKER" '$0 == m { print NR + 1; exit }' "$0")"
    if [ -z "$line" ]; then
        err "embedded payload not found (corrupt installer?)"
        exit 1
    fi
    TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/freerar-install.XXXXXX")"
    tail -n +"$line" "$0" | tar -xz -C "$TMP_DIR"
}

do_uninstall() {
    local prefix="$1"
    local bin_dir="$prefix/bin"
    local lib_dir="$prefix/lib"
    local app_dir="$prefix/share/applications"
    local icon_dir="$prefix/share/icons/hicolor/scalable/apps"
    local man_dir="$prefix/share/man/man1"
    local doc_dir="$prefix/share/doc/freerar"
    local removed=0
    for f in \
        "$bin_dir/frar" \
        "$bin_dir/freerar-gui" \
        "$lib_dir/libfreerar_ffi.so" \
        "$app_dir/freerar.desktop" \
        "$icon_dir/freerar.svg" \
        "$man_dir/frar.1"; do
        if [ -e "$f" ] || [ -L "$f" ]; then
            rm -f "$f"
            removed=$((removed + 1))
        fi
    done
    if [ -d "$doc_dir" ]; then
        rm -rf "$doc_dir"
        removed=$((removed + 1))
    fi
    # Remove now-empty directories we own; ignore failures for shared dirs.
    rmdir "$bin_dir" "$lib_dir" "$app_dir" "$icon_dir" "$man_dir" \
        "$prefix/share/doc" "$prefix/share" "$prefix" 2>/dev/null || true
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database "$app_dir" >/dev/null 2>&1 || true
    fi
    if [ "$removed" -eq 0 ]; then
        log "nothing to uninstall from $prefix"
    else
        log "Uninstalled FreeRAR from $prefix"
    fi
}

do_install() {
    local prefix="$1"
    local bundle="$2"
    local verify="$3"
    local bin_dir="$prefix/bin"
    local lib_dir="$prefix/lib"
    local app_dir="$prefix/share/applications"
    local icon_dir="$prefix/share/icons/hicolor/scalable/apps"
    local man_dir="$prefix/share/man/man1"
    local doc_dir="$prefix/share/doc/freerar"

    for required in frar freerar-gui libfreerar_ffi.so freerar.desktop freerar.svg frar.1; do
        if [ ! -f "$bundle/$required" ]; then
            err "installer payload is missing '$required'"
            exit 1
        fi
    done

    if ! mkdir -p "$bin_dir" "$lib_dir" "$app_dir" "$icon_dir" "$man_dir" "$doc_dir" 2>/dev/null; then
        err "cannot create $prefix (permission denied?). Use --user or run with sudo."
        exit 1
    fi

    log "Installing FreeRAR ${FREERAR_VERSION} (${FREERAR_ARCH}) to $prefix"

    install -m 755 "$bundle/frar" "$bin_dir/frar"
    install -m 755 "$bundle/freerar-gui" "$bin_dir/freerar-gui"
    install -m 755 "$bundle/libfreerar_ffi.so" "$lib_dir/libfreerar_ffi.so"

    # Point the desktop entry at the installed GUI binary so menu launchers do
    # not depend on the session PATH containing a user-local bin directory.
    sed "s|^Exec=freerar-gui|Exec=$bin_dir/freerar-gui|" "$bundle/freerar.desktop" > "$app_dir/freerar.desktop"
    if ! grep -q '^TryExec=' "$app_dir/freerar.desktop"; then
        sed -i "/^Exec=/a TryExec=$bin_dir/freerar-gui" "$app_dir/freerar.desktop"
    fi
    chmod 644 "$app_dir/freerar.desktop"
    install -m 644 "$bundle/freerar.svg" "$icon_dir/freerar.svg"
    install -m 644 "$bundle/frar.1" "$man_dir/frar.1"

    for doc in README.md LICENSE CHANGELOG.md CODE_OF_CONDUCT.md; do
        if [ -f "$bundle/$doc" ]; then
            install -m 644 "$bundle/$doc" "$doc_dir/$doc"
        fi
    done
    if [ -d "$bundle/docs" ]; then
        cp -R "$bundle/docs" "$doc_dir/docs"
        chmod -R u+rwX,go+rX "$doc_dir/docs"
    fi

    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database "$app_dir" >/dev/null 2>&1 || true
    fi
    if command -v mandb >/dev/null 2>&1 && [ -w /var/cache/man ] 2>/dev/null; then
        mandb -q >/dev/null 2>&1 || true
    fi

    if [ "$verify" = "1" ]; then
        "$bin_dir/frar" --version >/dev/null
    fi

    log "Installed:"
    printf '    frar          -> %s\n' "$bin_dir/frar"
    printf '    freerar-gui   -> %s\n' "$bin_dir/freerar-gui"
    printf '    library       -> %s\n' "$lib_dir/libfreerar_ffi.so"
    printf '    desktop entry -> %s\n' "$app_dir/freerar.desktop"
    printf '    man page      -> %s\n' "$man_dir/frar.1"

    case ":$PATH:" in
        *":$bin_dir:"*) ;;
        *)
            printf '\nnote: %s is not on your PATH. Add it with:\n' "$bin_dir"
            printf '    echo '\''export PATH="%s:$PATH"'\'' >> ~/.bashrc\n' "$bin_dir"
            printf 'and open a new terminal (or run: export PATH="%s:$PATH").\n' "$bin_dir"
            ;;
    esac
    printf '\nRun: freerar-gui   (or %s)  |  frar --help\n' "$bin_dir/freerar-gui"
    printf 'Uninstall with: %s --uninstall %s\n' "$(basename "$0")" "$( [ "$prefix" = "$HOME/.local" ] && echo --user || echo "--prefix '$prefix'" )"
}

main() {
    local action="install"
    local prefix=""
    local mode=""
    local verify=1
    while [ $# -gt 0 ]; do
        case "$1" in
            --user) mode="user" ;;
            --system) mode="system" ;;
            --prefix)
                shift
                if [ $# -eq 0 ]; then err "--prefix needs a directory"; exit 2; fi
                prefix="$1"
                ;;
            --prefix=*)
                prefix="${1#--prefix=}"
                ;;
            --uninstall) action="uninstall" ;;
            --no-verify) verify=0 ;;
            -h|--help) usage; exit 0 ;;
            -V|--version) printf 'FreeRAR installer %s (%s)\n' "$FREERAR_VERSION" "$FREERAR_ARCH"; exit 0 ;;
            *) err "unknown option: $1"; usage >&2; exit 2 ;;
        esac
        shift
    done

    if [ -z "$prefix" ]; then
        case "$mode" in
            user) prefix="$HOME/.local" ;;
            system)
                if [ "$(id -u)" -ne 0 ]; then
                    err "system install needs root: run with sudo or use --user"
                    exit 1
                fi
                prefix="/usr/local"
                ;;
            "")
                if [ "$(id -u)" -eq 0 ]; then
                    prefix="/usr/local"
                else
                    prefix="$HOME/.local"
                fi
                ;;
        esac
    fi
    if [ "$mode" = "system" ] && [ "$(id -u)" -ne 0 ] && [ "$prefix" = "/usr/local" ]; then
        err "system install needs root: run with sudo or use --user"
        exit 1
    fi
    # Normalise trailing slash / relative prefixes.
    prefix="${prefix%/}"
    if [ -z "$prefix" ]; then prefix="/"; fi
    case "$prefix" in
        /*) ;;
        *) prefix="$(pwd)/$prefix" ;;
    esac

    local bundle=""
    if [ "$SELF_EXTRACT" = "1" ]; then
        extract_payload
        bundle="$TMP_DIR"
    else
        bundle="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
    fi

    if [ "$action" = "uninstall" ]; then
        do_uninstall "$prefix"
    else
        do_install "$prefix" "$bundle" "$verify"
    fi
}

if [ "${SELF_EXTRACT:-0}" != "1" ]; then
    main "$@"
fi

#!/usr/bin/env bash
# Build a self-extracting FreeRAR Linux installer from a staged bundle folder
# (the same layout as dist/FreeRAR-<ver>-linux-<arch>/):
#   frar, freerar-gui, libfreerar_ffi.so, freerar.desktop, freerar.svg,
#   frar.1, install.sh, docs/, README.md, LICENSE, CHANGELOG.md,
#   CODE_OF_CONDUCT.md
#
# Usage: build-installer.sh <bundle-dir> <output-installer.sh> [version] [arch]
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

if [ $# -lt 2 ]; then
    echo "usage: $0 <bundle-dir> <output-installer.sh> [version] [arch]" >&2
    exit 2
fi

BUNDLE_DIR="$(cd "$1" && pwd)"
OUT="$2"
VERSION="${3:-0.1.0}"
ARCH="${4:-$(uname -m)}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

for f in frar freerar-gui libfreerar_ffi.so freerar.desktop freerar.svg frar.1; do
    if [ ! -f "$BUNDLE_DIR/$f" ]; then
        echo "error: bundle is missing $f (looked in $BUNDLE_DIR)" >&2
        exit 1
    fi
done

mkdir -p "$(dirname "$OUT")"
TMP_OUT="$OUT.tmp.$$"
trap 'rm -f "$TMP_OUT" "${TMP_OUT}.hdr" "${TMP_OUT}.payload"' EXIT

# Plain-text header (installer body without its shebang, then main + exit so
# bash never parses the binary payload that follows the marker line).
{
    printf '#!/usr/bin/env bash\n'
    printf 'SELF_EXTRACT=1\n'
    printf 'FREERAR_VERSION=%q\n' "$VERSION"
    printf 'FREERAR_ARCH=%q\n' "$ARCH"
    tail -n +2 "$HERE/install.sh"
    printf '\nmain "$@"\n'
    printf 'exit $?\n'
    printf '%s\n' '__FREERAR_PAYLOAD__'
} > "${TMP_OUT}.hdr"
tar -C "$BUNDLE_DIR" -cf - . | gzip -9 > "${TMP_OUT}.payload"
cat "${TMP_OUT}.hdr" "${TMP_OUT}.payload" > "$TMP_OUT"
rm -f "${TMP_OUT}.hdr" "${TMP_OUT}.payload"
chmod 755 "$TMP_OUT"
mv "$TMP_OUT" "$OUT"
trap - EXIT
echo "Built $OUT (FreeRAR ${VERSION}, ${ARCH})"

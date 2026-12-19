#!/usr/bin/env bash
# Build FreeRAR and package the resulting binaries into dist/.
# Usage: scripts/make-dist.sh
# Produces: dist/freerar-<version>-<os>-<arch>.tar.gz
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

VERSION="$(sed -n 's/.*kVersion = "\([^"]*\)".*/\1/p' src/core/freerar.h | head -1)"
OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
ARCH="$(uname -m)"
STAGE="dist/freerar-${VERSION}-${OS}-${ARCH}"

make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)" all
make test

rm -rf "$STAGE"
mkdir -p "$STAGE"
cp build/freerar "$STAGE/"
[ -f build/freerar-gui ] && cp build/freerar-gui "$STAGE/"
cp README.md LICENSE CHANGELOG.md "$STAGE/"
cp -r docs "$STAGE/docs"
tar -czf "${STAGE}.tar.gz" -C dist "$(basename "$STAGE")"
echo "wrote ${STAGE}.tar.gz"

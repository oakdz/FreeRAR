#!/usr/bin/env bash
# Regenerate PNG icon sizes and the Windows .ico from packaging/freerar.svg.
# Requires rsvg-convert (librsvg) and python3.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SVG="$ROOT/packaging/freerar.svg"
ICONS="$ROOT/packaging/icons"
mkdir -p "$ICONS"

for s in 16 24 32 48 64 128 256 512; do
    rsvg-convert -w "$s" -h "$s" "$SVG" -o "$ICONS/freerar-$s.png"
done

python3 - "$ICONS" "$ROOT/packaging/freerar.ico" <<'PY'
import pathlib
import struct
import sys

icons = pathlib.Path(sys.argv[1])
out = pathlib.Path(sys.argv[2])
sizes = [16, 24, 32, 48, 64, 128, 256]
images = [(s, (icons / f"freerar-{s}.png").read_bytes()) for s in sizes]

header = struct.pack("<HHH", 0, 1, len(images))
offset = 6 + 16 * len(images)
directory = b""
payload = b""
for s, data in images:
    dim = 0 if s >= 256 else s
    directory += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(data), offset)
    offset += len(data)
    payload += data
out.write_bytes(header + directory + payload)
print(f"wrote {out} ({len(images)} sizes, {out.stat().st_size} bytes)")
PY

echo "Icons in $ICONS:"
ls -1 "$ICONS"

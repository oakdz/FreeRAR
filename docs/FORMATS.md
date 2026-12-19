# Formats, compression and encryption (FreeRAR 0.1.0, Rust)

FreeRAR writes standard archive files (via libarchive and its built-in ZIP
engine) and reads any format the linked libarchive supports. Archives are
interchangeable with 7-Zip, WinRAR, Ark, file-roller, `tar`, `unzip`, `jar`
and `bsdtar`.

---

## Creation matrix

| Format id | Extension | Container | Compression | Levels | Encrypt (write) |
|---|---|---|---|---|---|
| `7z` (default) | `.7z` | 7-Zip | LZMA2 (`0` = store) | 0–9 | no |
| `zip` | `.zip` | ZIP | DEFLATE (`0` = store) | 0–9 | **AES-256 (AE-2)** or ZipCrypto |
| `jar` | `.jar` | ZIP (+ `META-INF/MANIFEST.MF`) | DEFLATE | 0–9 | AES-256 or ZipCrypto |
| `tar` | `.tar` | POSIX pax restricted | none | ignored | no |
| `tar.gz` | `.tar.gz` / `.tgz` | tar + gzip | DEFLATE | 0–9 | no |
| `tar.xz` | `.tar.xz` / `.txz` | tar + XZ | LZMA2 | 0–9 | no |
| `tar.bz2` | `.tar.bz2` / `.tbz2` | tar + bzip2 | BZip2 | 0–9 | no |
| `tar.zst` | `.tar.zst` / `.tzst` | tar + Zstandard | Zstd | 0–9 | no |
| `tar.lz4` | `.tar.lz4` | tar + LZ4 | LZ4 | 0–9 | no |
| `gz` | `.gz` | single-file gzip | DEFLATE | 0–9 | no |
| `bz2` | `.bz2` | single-file bzip2 | BZip2 | 0–9 | no |
| `xz` | `.xz` | single-file XZ | LZMA2 | 0–9 | no |
| `zst` | `.zst` | single-file Zstandard | Zstd | 0–9 | no |
| `lz4` | `.lz4` | single-file LZ4 | LZ4 | 0–9 | no |
| `cpio` | `.cpio` | cpio SVR4 newc | none | ignored | no |
| `ar` | `.ar` | Unix ar (SysV/GNU variant) | none | ignored | no |
| `iso` | `.iso` | ISO 9660 (+ Rock Ridge where libarchive writes it) | none | ignored | no |
| `xar` | `.xar` | XAR | zlib | ignored | no |
| `fr` | `.fr` | FreeRAR native | FR-LZ (levels 1–4) / FR-X (levels 5–9); `0` = store | 0–9 | no |

**Inference**: format is inferred from the destination extension when `-f` is
omitted (compound extensions checked first). Unknown extensions fall back to 7z
with a warning in the CLI; the GUI appends the selected format’s extension if
missing.

**Single-file formats** (`gz`, `bz2`, `xz`, `zst`, `lz4`) accept exactly one
regular file. Extracting `notes.txt.gz` produces `notes.txt` (the destination
name is derived from the archive name; include patterns match that derived
name). `list`/`info` show the derived name with size 0 (unknown until read).

**JAR**: `META-INF/MANIFEST.MF` (Manifest-Version: 1.0, Created-By: FreeRAR)
and `META-INF/` are prepended automatically unless the inputs already include a
`META-INF/MANIFEST.MF` (case-insensitive).

### Native `.fr` format (FreeRAR LZ / FR-X)

`.fr` is FreeRAR's own archive format implemented in
`crates/freerar-core/src/fr_native.rs` (no libarchive, no external codec):

- **Container**: 32-byte header (`FREERAR\x01`, flags, TOC offset, entry count)
  followed by per-entry data blocks and a TOC (`FRTOC\0\0\0`) with name, type
  (file/dir/symlink), permission bits, mtime, size, stored size, data offset,
  CRC32 and symlink target. UTF-8 names, directories and symlinks supported;
  add/delete/convert work via the normal rewrite-based path. No encryption.
- **Blocks**: 256 KiB for FR-LZ; 4 MiB (levels 5–6), 8 MiB (7–8) or 16 MiB
  (level 9) for FR-X — the block size is also the match window/dictionary.
  Blocks that do not shrink are stored raw with a 9-byte header, so
  incompressible data grows by at most 9 bytes per block.
- **FR-LZ (levels 1–4)**: LZ77 (32 KiB window, hash chains, 3–258 byte
  matches) + per-block canonical Huffman codes for literals/length buckets
  (286 symbols) and distance buckets (30 symbols) with extra bits, plus a
  stored fallback. Fast (hundreds of MB/s).
- **FR-X (levels 5–9)**: LZ77 with a 4/8/16 MiB window, 4-byte hash chains
  (depth 32–320 depending on level), lazy matching, 4 recent-distance (rep)
  matches and up to 4099-byte matches, entropy-coded with an adaptive binary
  range coder: 5-state/position `is_match`, `is_rep` + rep index, 12-bit
  adaptive length trees, adaptive distance-slot tree + direct high bits +
  adaptive low-bit ("align") trees, and literal trees with previous-byte
  nibble + position context and matched-literal (match-byte) context.
  Levels 5→9 trade speed for ratio (deeper chains, larger window).

**How compressed can it get?** There is no fixed ratio — compression is
bounded by the data's redundancy. On highly redundant data FR-X reaches very
high ratios (e.g. a 30 MB repetitive log compresses to ~1.4 MB, ≈21:1, so
~1 GB of similar data lands around 50 MB). Typical English/structured text
compresses ~4–6×, and already-compressed or encrypted data stays near 1×
(stored). For comparison, 7-Zip/LZMA on the same log sample is ~24:1.

**Compression level** (0–9, default 5): `0` = store (7z/zip/fr) or filter level 0;
1 = Fastest; 2–3 Fast; 4–5 Normal; 6–7 Better; 8–9 Maximum. Passed to
libarchive as format/filter options (`7zip:compression(-level)`,
`zip:compression(-level)`, `compression-level` on the filter). For ZIP/JAR
creation without encryption libarchive writes the archive; with a password the
native Rust engine writes it (deflate level = selected level, or store at 0).

**Cross-platform note**: because archive names are sanitised against Windows
reserved device names, trailing dots/spaces and colons on *every* platform,
members with such names are skipped during extraction everywhere (see
SECURITY.md).

### Preserved metadata

| Entry kind | 7z | zip / jar | tar / tar.* | cpio / xar | iso |
|---|---|---|---|---|---|
| Regular files | yes | yes | yes | yes | yes |
| Empty folders | yes | yes | yes | yes | yes |
| Symlinks | yes | symlink entries | yes | cpio/xar yes | no (Rock Ridge may store) |
| Permission bits | partial | Unix external attrs | pax | yes | partial (Rock Ridge) |
| Modification times | 1 s | DOS time (2 s granularity) | 1 s | 1 s | yes |
| Unicode names | yes | UTF-8 flag | pax | yes | limited |

---

## Reading matrix

Format detection is by content (libarchive magic bid), not extension, except
for choosing raw single-file decoding (compressed stream with a single-file or
unknown extension). Formats readable include:

- **Multi-file**: zip, jar/war/ear/apk/ipa/epub/odt/ods/odp/docx/xlsx/pptx (all
  ZIP-based), 7z, rar, rar5, tar (ustar/gnu/pax/v7), cpio, ar (incl. deb), iso
  9660, cab, lha/lzh, xar, rpm, warc, mtree, and FreeRAR's native `.fr`.
- **Compressed single-file / filters**: gzip, bzip2, xz, lzma, lzip, lz4,
  zstd, compress (.Z), uuencode/b64 (libarchive-supported).
- An empty or non-archive file is rejected with exit code 3 (`Unsupported`),
  not silently treated as an empty archive.

**Encrypted archives**

| Container | Encrypted read | Encrypted write |
|---|---|---|
| ZIP / JAR | **Yes** — AES-128/192/256, AE-1 and AE-2, ZipCrypto; methods store (0) and deflate (8) | **Yes** — AES-256 AE-2 (default), ZipCrypto (`--zipcrypto`) |
| 7z | no (libarchive has no decryption) — reported as BadPassword / exit 5 | no |
| RAR / RAR5 | no — reported as BadPassword / exit 5 | not applicable |
| others | no | no |

Wrong password or missing password yields exit code `5`; AES authentication
failures are also reported as BadPassword (message explains
“wrong password or corrupt data”). Encrypted ZIP symlink entries are supported.
ZIP archives are always listed with the native engine so encrypted headers work.

---

## Limitations (0.1.0)

| Area | Limitation |
|---|---|
| Encryption | ZIP/JAR only; no encrypted 7z/RAR decryption or creation. 7z written without BCJ2/AES. |
| ZIP methods | Encrypted extraction supports store and deflate. Unencrypted ZIPs with other methods (bzip2/lzma/zstd) are handled by libarchive. |
| Editing | No in-place add/remove/rename; conversion/update is rewrite-based (extract to temp + rebuild). |
| Multi-volume | Split archives are not created or joined; missing volumes surface as corrupt/unsupported. |
| Special files | FIFOs, sockets, devices are neither archived nor created. |
| Sparse files | Extracted as regular zero-filled files. |
| Timestamps | 1-second resolution; creation/access times not preserved. |
| ISO | Symlink metadata may not round-trip; directory entries can inherit read-only modes (use `chmod -R u+w` before deleting if needed). |
| AR/ISO/XAR | No compression/encryption options; ar directories are unsupported by the format. |
| `.fr` | No encryption; FR-X is slower than FR-LZ at levels 7–9; archive is not readable by other tools (native FreeRAR format). |
| Decompression bombs | Not capped unless safe limits are set (`--max-*` / Settings). |

---

## Interoperability checks

```sh
python3 -m zipfile -t arca_made.zip          # zip sanity (unencrypted)
7z t made_by_7z.7z                            # 7z
bsdtar -tf project.tar.zst                    # tar.*
python3 tests/zip_crypto_ref.py verify-aes enc.zip 'password'   # independent AES check
python3 tests/zip_crypto_ref.py verify-zipcrypto legacy.zip pw  # Python zipfile
```

The test suite round-trips every writable format, checks symlinks, empty
folders, Unicode names, single-file compressed streams, encrypted archives in
both directions against the independent Python reference, conversion, limits
and traversal protection.

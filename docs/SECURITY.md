# FreeRAR security model (Rust implementation)

Archives are untrusted input. FreeRAR’s job is to make reading an archive
create only regular files, folders and safe symlinks **inside the destination
you chose**, and to make failures explicit.

## Guarantees

1. **No path traversal.** Every member name passes
   `freerar_core::security::sanitize_entry_path` (crates/freerar-core/src/security.rs)
   before any filesystem call.
2. **No symlink escape.** Symlink entries are created only when the target is
   relative and lexically contained in the destination
   (`symlink_stays_inside`). Hard-link references are sanitised and must already
   exist inside the destination. `--no-symlinks` / GUI *Do not create symlinks*
   disables link creation.
3. **No silent overwrites** unless a policy was chosen (`Ask` degrades to
   `Skip` without an interactive prompt).
4. **Fail closed.** Corrupt/truncated data, failed CRC/AES authentication, bad
   passwords and exceeded limits abort with a non-zero exit code.
5. **No execution of archive content.** The GUI “Open with Default App” is an
   explicit button on a single extracted temp file; previews never execute
   anything.

## Path sanitisation (`sanitize_entry_path`)

```
raw name
  → reject if NUL present
  → '\' → '/'
  → strip leading drive prefix "X:"
  → split on '/'
  → drop "" and "." components
  → reject if any component is ".."
  → reject if any component contains ':'
  → reject if any component ends with '.' or ' '
  → reject Windows reserved device names (CON, PRN, AUX, NUL, COM1-9, LPT1-9)
    with or without extension (applied on every OS so archives are portable)
  → join with '/'  (empty result → reject)
```

Leading absolute roots (`/etc/passwd`) and drive-qualified names are reduced
to relative paths inside the destination. Any `..` anywhere in a name causes
the entry to be skipped and counted as **skipped**. The destination path is
`dest.join(sanitised_relative_path)`.

## Symlink containment (`symlink_stays_inside`)

- absolute targets (`/…`, `\…`, `C:…`) rejected;
- target resolved lexically against the link’s parent directory;
- any normalised path that climbs above the destination root is rejected;
- skipped entries are counted and reported.

## Safe extraction limits

Configurable in Settings (GUI) and via `--max-entries`, `--max-total-size`,
`--max-file-size` (CLI); `0` = unlimited. Exceeding a limit aborts with
`ErrorCode::Blocked` (exit `6`) and removes the partially written file.
Limits are enforced during streaming as well as from header sizes, so a lying
header cannot bypass them.

## Overwrite policies

- `Overwrite` removes the existing entry with symlink-safe removal (directory
  trees removed; symlinks removed as links, never followed).
- `Rename` picks the first free `stem (N).ext` beside the target.
- `Skip` leaves the existing entry untouched.

Directory metadata is deferred until all entries are written (deepest first)
so read-only directory permissions cannot block their own children.

## Integrity and encryption

- `frar t` / GUI **Test** reads every payload and validates CRC32, sizes,
  ZIP AES password verifier and 10-byte HMAC-SHA1 authentication code.
- Native ZIP crypto (RustCrypto crates `aes`, `hmac`, `sha1`, `sha2`, `pbkdf2`,
  `crc32fast`, `rand`):
  - AES-CTR with 128-bit little-endian counter starting at 1 (WinZip AE-2 on
    write; AE-1/AE-2, AES-128/192/256 on read);
  - PBKDF2-HMAC-SHA1, 1000 iterations, 2·keylen+2 derived bytes;
  - ZipCrypto (legacy, read+write, explicitly labelled weak in the UI);
  - constant-time comparisons for password verifier and HMAC tag.
- Passwords are wrapped in `SecretString` (redacted `Debug`/`Display`,
  zeroized on drop) and never written to logs, settings or recent lists.
  Passwords are cached in memory only for the current archive session.
- Encrypted 7z/RAR entries are detected and reported as `BadPassword`; they
  are not silently skipped.

## Preview safety

- Reads entry bytes in memory with a 64 MiB cap; images are decoded by Qt image
  codecs from bytes; SVG source is shown as text (or rendered by Qt image
  providers where available, without scripting).
- Text preview caps display at 2 MiB, hex dump at 256 KiB, with a visible
  truncation notice.
- No embedded web browser; HTML/JS files are shown as plain text.

## Known non-goals / caveats

- Malware inside extracted files is not scanned; “Open with Default App” is
  your explicit choice.
- Decompression bombs are bounded only if limits are enabled (defaults are
  unlimited so legitimate large archives work; enable limits for untrusted
  sources). Ratio heuristics are planned.
- Concurrent modification of the destination folder (TOCTOU) is not modelled.
- Windows reserved-name handling is applied everywhere, which may reject rare
  Unix names; this is intentional for cross-platform safety.
- `libarchive` is C code reached through a thin reviewed `unsafe` wrapper
  (`crates/freerar-core/src/libarchive.rs`); all other archive logic is safe
  Rust. Fuzzing of the ZIP parser and path sanitizer is planned.

## Reporting

Report suspected vulnerabilities privately to the maintainers (GitHub security
advisory preferred) with a minimal reproducer or generator script.

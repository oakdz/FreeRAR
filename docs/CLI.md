# `frar` — CLI reference (FreeRAR 0.1.0, Rust)

```
frar <command> [options] <archive> [arguments…]
```

| Command | Aliases | Purpose |
|---|---|---|
| `create` | `c`, `a`, `add` | Create a new archive |
| `add` | | Add files/folders to an existing archive (rewritten) |
| `delete` | `rm`, `del`, `remove` | Delete entries from an existing archive (rewritten) |
| `extract` | `x`, `e` | Extract entries (all or pattern-filtered) |
| `list` | `l` | List archive contents (`-s`, `--json`) |
| `test` | `t` | Verify checksums / authentication |
| `info` | `i` | Summary: format, counts, sizes, ratio (`--json`) |
| `convert` | | Convert between formats (optionally re-encrypt) |
| `formats` | | Capability matrix of writable formats (`--json`) |
| `hash` | | SHA-256 of a file |
| `verify` | | Check a `.sha256` checksum file / archive sidecar |
| `completion` | | Print shell completions (bash/zsh/fish/powershell/elvish) |
| `--help`, `--version` | `-h`, `-V` | Usage / version |

Global flags: `-q/--quiet` (no progress), `-v/--verbose` (per-entry progress on
non-TTY stderr). Global flags may appear after the subcommand.

**Exit codes (stable):**

| Code | Meaning |
|---|---|
| 0 | Success |
| 1 | General / I/O error, or cancelled (Ctrl-C) |
| 2 | Usage error |
| 3 | Unsupported format, method or feature |
| 4 | Corrupt archive |
| 5 | Password required / wrong password / encrypted format that cannot be decrypted |
| 6 | Blocked by a safe-extraction limit |

**Sizes** in options accept plain bytes or `K`/`M`/`G`/`T` suffixes
(1024-based, e.g. `500M`, `2G`).

**Compression level** can be given as `-l N` / `--level N` or as `-0` … `-9`.

---

## `frar create` / `c` / `a` / `add`

```
frar c [options] <archive> <input>...
```

| Option | Meaning |
|---|---|
| `-f, --format FMT` | `7z` (default), `zip`, `jar`, `tar`, `tar.gz`, `tar.xz`, `tar.bz2`, `tar.zst`, `tar.lz4`, `gz`, `bz2`, `xz`, `zst`, `lz4`, `cpio`, `ar`, `iso`, `xar`, `fr` (native FreeRAR archive). If omitted, inferred from the archive extension; unknown extensions fall back to 7z with a warning. |
| `-l N, --level N` or `-0..-9` | Compression level 0–9 (default 5). `0` stores when the format supports it. For `.fr`: 0 = store, 1–4 = fast FR-LZ, 5–9 = high-compression FR-X (longer/deeper match search, 4–16 MiB window). |
| `--exclude PAT` | Skip paths matching glob `PAT` (repeatable). Matches stored path and base name; excludes whole folders when matched. |
| `-L, --dereference` | Follow symlinks and store referenced files. |
| `-p` | Prompt for a password (no echo, TTY only). |
| `--password PW` | Password on the command line (visible in process list). |
| `--password-file FILE` | Read password from the first line of FILE. |
| `--zipcrypto` | With a password, use legacy ZipCrypto instead of AES-256 (weaker). |

**Encryption**: only ZIP and JAR support creating encrypted archives. With a
password and format `zip`/`jar`, entries are encrypted with AES-256 in AE-2
format (or ZipCrypto with `--zipcrypto`). Using a password with any other
format fails with exit code `3`.

**Behaviour**

- Inputs keep their base name: `frar c a.7z /tmp/notes` stores `notes/...`.
  Duplicate base names get `name (1)`.
- Directories are walked recursively in sorted order. Symlinks are stored as
  symlinks unless `-L`; FIFOs, sockets and devices are skipped.
- `jar` adds `META-INF/MANIFEST.MF` (and `META-INF/` folder) automatically
  unless an item with that path is already present.
- Single-file formats (`gz`, `bz2`, `xz`, `zst`, `lz4`) require exactly one
  regular file input.
- Archives are written to `archive.part-<ticks>` in the destination directory
  and renamed into place on success. Cancel/failure removes the partial file.
- Existing archive at the same path is replaced on success.

```sh
frar c backup.7z ~/Documents
frar c -9 -f zip site.zip public/
frar c app.jar classes/ META-INF-custom/          # custom manifest wins if named META-INF/MANIFEST.MF
frar c --password 's3cr3t!' -f zip private.zip secrets/
frar c -p --zipcrypto compat.zip docs/
frar c -6 release.tar.zst build/
frar c notes.txt.xz notes.txt
```

---

## `frar add <archive> <input>...`

Adds files/folders to an existing archive. Implemented by extracting the
archive to a private temp directory, merging the new inputs (replacing
same-named entries), and rebuilding the archive format atomically.

- Format is taken from the archive extension; unknown extensions or
  single-file streams (`.gz`, `.bz2`, `.xz`, `.zst`, `.lz4`) fail with exit `3`.
- Encrypted ZIP/JAR archives stay encrypted with the same password and crypto
  mode; supply the password with `-p`, `--password` or `--password-file`
  (missing/wrong password → exit `5`).
- Folder inputs are copied recursively; symlinks are preserved as symlinks.

```sh
frar add backup.zip newfile.txt notes/
frar add --password 's3cr3t!' private.zip logs/
```

## `frar delete <archive> <pattern>...` / `rm`

Deletes entries matching the patterns from an existing archive and rebuilds
it. Patterns use the normal glob rules; `=literal` matches an exact path (and
its children when it names a folder). Refuses to leave an empty archive
(delete the file instead). Encrypted ZIP/JAR handling matches `frar add`.

```sh
frar delete backup.zip '=old/notes.txt' '*.tmp'
frar delete --password pw private.zip '=docs/private/'
```

## `frar extract` / `x` / `e`

```
frar x [options] <archive> [pattern...]
```

| Option | Meaning |
|---|---|
| `-C, --directory DIR` (alias `--output`) | Destination folder (created if missing; default `.`). |
| `-o, --overwrite MODE` | `ask` (default), `overwrite`, `skip`, `rename`; aliases `yes`/`no`. |
| `--no-symlinks` | Skip symlink entries. |
| `--no-permissions` | Do not restore permission bits. |
| `--no-times` | Do not restore modification times. |
| `-p` / `--password` / `--password-file` | Password for encrypted ZIP/JAR archives. |
| `--max-entries N` | Safe extraction: maximum number of entries. |
| `--max-total-size SIZE` | Safe extraction: maximum total uncompressed bytes. |
| `--max-file-size SIZE` | Safe extraction: maximum bytes for one entry. |

**Overwrite modes**: `ask` prompts `Replace path (size)? [y]es, [n]o, [a]ll,
[r]ename` when stdin is a TTY (non-interactive `ask` skips existing files);
`overwrite` replaces; `skip` keeps existing; `rename` writes `name (1).ext`.

**Patterns** (optional): `*` matches any characters including `/`, `?` one
character; no `/` → also matches base names; pattern naming a folder selects
its contents; `=path` is a literal match (plus children for folders).

**Limits**: exceeding any limit aborts with exit code `6` and removes the
partially written file.

```sh
frar x backup.7z
frar x -C ~/restore backup.7z -o rename 'Documents/Photos/*'
frar x --password 's3cr3t!' -C out private.zip
frar x -C /tmp/sandbox --max-total-size 500M --max-file-size 50M untrusted.zip
frar x --no-symlinks untrusted.zip -C /tmp/sandbox
```

---

## `frar list` / `l`

```
frar l [-s|--short] [--json] <archive>
```

Table columns: Size, Modified, Mode, Name. Encrypted entries are marked
`[encrypted]`, folders get a trailing `/`. Summary line: entries and
uncompressed size.

`--short` prints names only. `--json` prints:

```json
{"archive":"a.zip","entries":[{"path":"src/a.txt","size":13,"mtime":1766...,"mode":"-rw-r--r--",
 "is_dir":false,"is_symlink":false,"is_encrypted":true,"symlink":""}],
 "total_size":123,"entry_count":1}
```

---

## `frar test` / `t`

```
frar t [-p|--password PW|--password-file FILE] <archive>
```

Reads every payload and verifies CRCs (and AES HMAC / size for encrypted
ZIP/JAR). Prints `OK — <archive> passed: N entries, X checked`, otherwise
`frar: <archive>: FAILED — <reason>` with the corresponding exit code.

---

## `frar info` / `i`

```
frar i [--json] <archive>
```

Human: Archive, Format, Entries (files/folders/symlinks), Encrypted (if any),
Uncompressed, Archive size, Ratio.
JSON keys: `archive`, `format` (id or null), `entries`, `files`, `folders`,
`symlinks`, `encrypted_entries`, `uncompressed_size`, `archive_size`.

---

## `frar convert`

```
frar convert [options] <source> <destination>
```

Extracts the source to a private temp directory and rebuilds it in the
destination format (preserving symlinks, directories, permissions and mtimes).

| Option | Meaning |
|---|---|
| `-f, --format FMT` | Output format; inferred from destination extension (7z fallback with warning). |
| `-l N, --level N` / `-0..-9` | Output compression level (default 5). |
| `--exclude PAT` | Exclude patterns for the rebuilt archive. |
| `-p` / `--password` / `--password-file` | Source archive password. |
| `--new-password PW` / `--new-password-file FILE` | Encrypt destination ZIP/JAR. |
| `--zipcrypto` | Use ZipCrypto for the destination encryption. |

```sh
frar convert backup.zip backup.tar.zst -9
frar convert --password old backup.tar.zst backup.7z
frar convert --new-password 'new!' backup.7z backup_enc.zip
```

---

## `frar formats`

```
frar formats [--json]
```

Table with columns ID, Extension, Create, Encrypt, Single, Description, plus a
note on read-only formats (rar, rar5, cab, lha/lzh, iso, cpio, ar/deb, rpm,
lzma, lzip, compress, docx/xlsx/pptx/odt/ods/odp/epub/apk/war, warc, mtree, …).
`--json` returns the format descriptors with the full capability object
(`read`, `extract`, `create`, `update`, `encrypt_read`, `encrypt_write`, `test`,
`multi_volume_read`, `multi_volume_write`).

---

## `frar hash <file>`

Prints `<sha256>  <path>` in `sha256sum`-compatible format.

## `frar verify <file|file.sha256>`

Verifies files against a SHA-256 checksum file:

```sh
frar verify project.tar.xz.sha256   # explicit checksum file
frar verify project.tar.xz          # looks for project.tar.xz.sha256 next to it
```

Accepted line formats: GNU `sha256sum` (`<hash>  <name>` or `<hash> *<name>`),
BSD (`SHA256 (<name>) = <hash>`), and a bare 64-hex line (target derived from
the `.sha256` file name, e.g. `project.tar.xz.sha256` → `project.tar.xz`).
Relative names resolve against the checksum file's folder; multiple lines are
verified in order. Prints `<name>: OK` / `FAILED` per file plus a summary;
exits 0 when all pass, 1 on mismatch/missing file/unparseable checksum file.

## `frar completion <shell>`

Prints completion code (bash, zsh, fish, powershell, elvish) generated by
`clap_complete`.

```bash
frar completion bash > ~/.local/share/bash-completion/completions/frar
frar completion zsh  > "${fpath[1]}/_frar"
frar completion fish > ~/.config/fish/completions/frar.fish
```

---

## Scripting notes

- Passwords: prefer `-p` on a TTY or `--password-file` in automation;
  `--password` is visible to other local processes.
- `-q` removes the progress line; result lines stay on stdout, errors on
  stderr.
- Ctrl-C / SIGTERM sets the cancel token; the current partial file is removed
  and the process exits `1`.
- JSON output is single-line JSON on stdout (documented keys above); schema is
  stable within the 0.x line.

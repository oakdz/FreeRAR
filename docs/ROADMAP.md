# FreeRAR roadmap and feature status

Status of the “FreeRAR product blueprint” in the Rust codebase (0.1.0).
Legend: ✅ shipped · 🟡 partial · ⬜ planned.

## Core
- ✅ Open / extract / create / test / list / info archives
- ✅ Automatic content-based format detection (libarchive + ZIP native)
- ✅ Convert between formats (rewrite via temp dir)
- 🟡 Add / Delete entries (rewrite-based, CLI + GUI, encrypted archives supported); Rename / Move inside archive still planned
- 🟡 Multiple archives: multiple instances; tabs planned

## Formats
- ✅ Create: 7z, zip, jar, tar, tar.gz, tar.xz, tar.bz2, tar.zst, tar.lz4,
  gz, bz2, xz, zst, lz4, cpio, ar, iso, xar, fr
- ✅ Read: all of the above + rar/rar5, cab, lha/lzh, rpm, deb (ar), iso,
  cpio, xar, warc, mtree, lzma, lzip, compress, ZIP-based formats
  (jar/war/apk/docx/xlsx/pptx/odt/epub/…)
- ✅ JAR with automatic `META-INF/MANIFEST.MF`
- ⬜ WIM, ZPAQ, ARJ, 7z/RAR encryption decryption (external tools / future backends)

## GUI (Qt 6 / QML)
- ✅ Classic archive-manager layout (menu bar, toolbar, address bar, table, status bar) with modern styling
- ✅ Dark / Light / System themes, compact rows
- ✅ Built-in themed file manager for Open/Save/Add Files/Folder pickers
- ⬜ Removed: Liquid Glass mode (replaced by the classic flat Light/Dark design)
- ✅ Drag & drop (open archive or prefill Create dialog)
- ✅ Folder navigation with breadcrumbs and Up
- ✅ Whole-archive search
- ✅ In-app preview (text / image / hex) without extracting + Extract As / Open
- ✅ Create dialog: 19 formats, compression, excludes, dereference, items list
- ✅ Extract dialog: destination, overwrite policy, selected-only, preserve, symlink toggle, password
- ✅ Password dialogs (preview/test), password strength meter, AES-256 vs ZipCrypto
- ✅ Settings with persistence; safe extraction limits
- ✅ Overwrite prompt (Overwrite / Overwrite All / Rename / Skip)
- 🟡 Task feedback: status-bar progress + cancel (dedicated Task Manager panel planned)
- ⬜ Multi-select, tabs, grid view, recent/operation history export, Convert dialog
- 🟡 MSI installer scripts + CI job added (Windows-build required to produce the .msi); shell extensions, Flatpak/AppImage, macOS DMG pending
- 🟡 MSI installer (`packaging/windows/`) written and wired into CI; untested locally (no Windows/WiX on the Linux box)

## Security
- ✅ Path traversal, drive/UNC/ADS/device-name/trailing-dot protection
- ✅ Symlink and hardlink containment
- ✅ Safe extraction limits (entries / total / single file) with exit code 6
- ✅ Atomic outputs, partial-file cleanup, cancellation
- ✅ Integrity testing incl. AES HMAC verification
- ✅ Password protection (AES-256/AES-192/AES-128 AE-1/AE-2, ZipCrypto) for ZIP/JAR
- ✅ Zeroized `SecretString`, no password logging
- ⬜ Decompression-ratio bomb heuristic, disk-space precheck, fuzzing harness in CI

## CLI (`frar`)
- ✅ create / extract / list / test / info / convert / formats / hash / completion
- ✅ JSON output (list, info, formats), progress, cancel (Ctrl-C)
- ✅ Stable exit codes 0–6, shell completions, man page
- ✅ Password prompt (no echo), `--password`, `--password-file`, `--zipcrypto`
- ⬜ Batch queue command, machine-readable progress stream, config file

## Advanced (later milestones)
- ⬜ Multi-volume split/join, archive repair where supported
- ⬜ Archive comparison, batch processing queue, checksum manifests
- ⬜ Operation history, bookmarks, backup profiles/scheduling (via OS schedulers)
- ⬜ Plugin/backend dynamic loading (compile-time registry first by design)
- ⬜ Archive comments, Preview providers for PDF/audio/video metadata

## Platforms / project
- ✅ Linux x86_64 verified (Rust 1.100, libarchive 3.8.11, Qt 6.12.1)
- 🟡 Windows (libarchive `_w` open helpers, `WIN32` executable, CMake path, MSI packaging + CI job) — needs CI run
- 🟡 FreeBSD/OpenBSD/NetBSD — build guide + CI draft; untested locally
- 🟡 macOS — CMake/Qt path prepared; untested locally
- ✅ Docs: README, user guide, CLI, formats, architecture, security, building, contributing, roadmap, man page
- ✅ Tests: unit, 91 legacy CLI, 195 extended CLI, crypto reference oracle, GUI smoke
- ⬜ Translations (i18n), accessibility audit, signed reproducible releases, fuzzing in CI

## Blueprint milestones mapping
- **0.1 Foundation** → Rust core, formats, CLI, security, tests, QML GUI
  foundation (shipped in this milestone).
- **0.2 GUI polish** → tabs, multi-select, task manager panel, Convert dialog,
  history.
- **0.3 Compatibility** → more formats/backends, external-tool encryption
  fallback (7z/unrar) behind an explicit setting.
- **0.4 Advanced** → batch, comparison, repair, multi-volume, hashes.
- **0.5 Platform integration** → Windows context menu, Flatpak/AppImage,
  BSD/macOS builds, portable edition.
- **1.0** → stable CLI/JSON schema, security audit, signed releases.

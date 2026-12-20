![FreeRAR logo](packaging/icons/freerar-128.png)

# FreeRAR

**A fast, secure, beautiful, free and open-source archive manager for Linux, BSD, Windows and macOS.**

FreeRAR is two faces of **one Rust engine**:

| | |
|---|---|
| **`frar`** | The command-line tool: create, list, test, extract, convert, inspect formats, hash files |
| **`freerar-gui`** | A Qt 6 / QML desktop app with a classic archive-manager layout (menu bar, toolbar, address bar, file table, status bar), folder browsing, in-app preview, password dialogs and settings |

Licensed under the **GNU GPL v3.0 or later**. No ads, no telemetry, no feature
gates.

## Screenshots

| Main window (Light) | Main window (Dark) |
|---|---|
| ![FreeRAR main window, light](docs/screenshots/main_light.png) | ![FreeRAR main window, dark](docs/screenshots/main_dark.png) |

![FreeRAR welcome screen](docs/screenshots/welcome_light.png)
![Built-in Open Archive file manager](docs/screenshots/open_archive.png)

---

## Highlights

- **One core, two interfaces.** `crates/freerar-core` is a safe-Rust library
  (unsafe code confined to the libarchive FFI wrapper and a few time helpers).
  `frar` depends on it directly; the QML desktop app calls it through
  `crates/freerar-ffi` (C ABI, JSON in/out).
- **Password-protected archives.** Create and open encrypted **ZIP and JAR**
  archives with **AES-256** (WinZip AE-2) or legacy **ZipCrypto**; read
  AES-128/192/256 (AE-1/AE-2) and ZipCrypto created by other tools. Built-in
  native ZIP engine (ZIP64, deflate/store, symlinks, Unix modes). Crypto is
  cross-validated against an independent Python reference implementation
  (`tests/zip_crypto_ref.py`) and Python's `zipfile`.
- **Wide format support.** Create 19 formats: `7z`, `zip`, `jar`, `tar`,
  `tar.gz`, `tar.xz`, `tar.bz2`, `tar.zst`, `tar.lz4`, `gz`, `bz2`, `xz`, `zst`,
  `lz4`, `cpio`, `ar`, `iso`, `xar`, and the native **FreeRAR `.fr`** format
  (FR-LZ / FR-X range-coded compression — see
  [docs/FORMATS.md](docs/FORMATS.md)). Read all libarchive formats: rar/rar5,
  cab, lha/lzh, rpm, deb (ar), cpio, iso, xar, warc, mtree, lzma, lzip, compress,
  and every ZIP-based format (jar/war/apk/docx/xlsx/pptx/odt/epub/...).
- **JAR ready.** `.jar` creation automatically adds `META-INF/MANIFEST.MF`
  (unless you already provide one) and supports AES-256/ZipCrypto encryption.
- **Preview without extracting.** In the GUI, double-click a file to preview
  text, images, or a hex dump in-app; folders navigate with breadcrumbs and
  search. The preview panel has **Extract As…** and **Open with Default App**.
- **Safe extraction.** Path traversal (`..`), absolute roots, drive letters,
  colons/ADS, Windows reserved device names and trailing dots/spaces are
  rejected; symlinks are created only when they stay inside the destination;
  optional limits for entry count, total size and single-file size (exit code
  `6` when blocked); atomic archive creation via temp file + rename.
- **Plain classic interface (WinRAR / 7-Zip / Ark style).** No icons, no
  rounded corners, no animations: menu bar (File / Archive / View / Tools /
  Help), text-only toolbar, address bar with breadcrumb navigation and
  search, a dense sortable file table (Name, Size, Type, Modified, Mode),
  row context menu, and a status bar with busy progress and Cancel. Light /
  Dark / System themes, compact rows, and a movable/resizable built-in file
  manager in its own window for every open/save/folder picker.
  Add/Delete entries (rewrite-based), Extract Here / Extract to folder,
  Archive info, SHA-256 checksum.
- **Automation-friendly CLI.** `--json` output, stable exit codes `0–6`,
  `--password`/`-p`/`--password-file`, `--zipcrypto`, safe-limit flags, shell
  completions, man page.
- **Archive management.** Rewrite-based **Add** and **Delete** (`frar add` /
  `frar delete`, GUI toolbar/menu/context menu), **Extract Here**, **Extract
  to "<folder>\"**, sortable columns, archive info, SHA-256 checksum, and
  `frar verify` for `.sha256` checksum sidecars.
- **Tested.** Rust unit tests, the 91-assertion legacy CLI suite, a
  195-assertion extended CLI suite (19 formats, encryption, independent crypto
  oracle, add/delete, conversion, limits, checksum verify, JSON, exit codes,
  traversal attacks), and an offscreen QML smoke/screenshot harness (22 checks).

---

## Quick start

### CLI — `frar`

```sh
# Create archives (format inferred from extension; 7z fallback)
frar c backup.7z ~/Documents
frar c -9 --exclude '*.tmp' --exclude node_modules project.tar.xz ~/project
frar c app.jar build/classes/                    # adds META-INF/MANIFEST.MF

# Password-protected (ZIP / JAR only)
frar c --password 's3cr3t!' -f zip private.zip secrets/
frar c -p --zipcrypto old-compatible.zip docs/   # prompt + legacy ZipCrypto

# Inspect / verify
frar l backup.7z
frar l --json backup.7z
frar t --password 's3cr3t!' private.zip
frar i --json backup.7z
frar formats                                      # capability matrix

# Extract
frar x backup.7z -C ~/restore -o rename 'Documents/Photos/*'
frar x --password 's3cr3t!' -C ~/restore private.zip
frar x -C /tmp/sandbox --max-total-size 500M --max-file-size 50M untrusted.zip

# Add / delete entries in an existing archive, verify checksums
frar add backup.zip newfile.txt notes/
frar add --password 's3cr3t!' private.zip logs/
frar delete backup.zip '=old/notes.txt' '*.tmp'
frar hash backup.7z
frar verify backup.7z.sha256
frar verify backup.7z

# Convert and completions
frar convert backup.zip backup.tar.zst -9
frar convert --new-password 'new!' backup.7z encrypted.zip
frar completion bash > ~/.local/share/bash-completion/completions/frar
```

### GUI — `freerar-gui`

```sh
freerar-gui            # or: freerar-gui archive.7z
```

Classic archive-manager layout with a modern finish:

- **Menu bar** — File (New, Open, Open Recent, Close, Quit), Archive
  (Extract, Test, Archive Information), View (Refresh, Clear Search,
  Light/Dark/System theme, Compact Rows), Tools (Settings), Help (About).
- **Toolbar** — New, Open, Extract, Test, Info, Settings, quick Light/Dark
  toggle (flat grey buttons, no hover effects).
- **Address bar** — ↑ Up, clickable breadcrumb path inside the archive,
  whole-archive search box.
- **Archive table** — columns Name / Size / Type / Modified / Mode; folders
  first; double-click a folder to enter it, double-click a file to preview it
  in-app with **Extract As…** / **Open with Default App** (no extraction
  needed). Encrypted entries prompt for a password.
- **Status bar** — selection path or entry summary on the left; busy title,
  progress bar, per-entry status, Cancel and compressed size on the right.
- **Welcome screen** when no archive is open: Open / New buttons, supported
  formats line and **Recent archives** list.
- **Built-in file manager** for Open / Save / Add Files / Add Folder / Browse:
  places sidebar, breadcrumbs, filter, Hidden and Archives-only toggles,
  multi-select — themed like the rest of the app.
- **Extract…** dialog: destination, overwrite policy, selected-only option,
  preserve permissions/times, no-symlinks toggle, password field when needed.
- **Create Archive** dialog: all 19 formats, compression slider, excludes,
  symlink dereferencing, item list, password + confirmation + strength with
  AES-256 or ZipCrypto for ZIP/JAR.
- **Settings** (persisted): theme (System/Light/Dark), compact rows,
  extraction defaults, safe-extraction limits.
- Drag & drop an archive to open it; drop loose files to start a new archive.
- **`.desktop` entry, SVG icon, man page** installed by `make install`.
- **Windows MSI installers (x64 and ARM64)** via `packaging/windows/build-msi.ps1`
  (MSYS2 UCRT64 / CLANGARM64 + WiX v4; Start Menu / Desktop shortcuts,
  per-machine install under `Program Files\FreeRAR`). See
  `packaging/windows/README.md`.
- **Prebuilt release bundles** from the tag-driven workflow: Linux x86_64 and
  ARM64 tarballs, Windows x64 and ARM64 MSI installers plus portable zips, and
  `SHA256SUMS`.

---

## Building

Requirements: **Rust** (stable, 1.80+; tested with 1.100), **libarchive**
headers, **zlib**, and for the GUI **Qt 6.8+** with Quick, QuickControls2, Gui
and Widgets modules, plus **CMake 3.16+**. The verified environment is Arch
Linux x86_64 with Rust 1.100.1, libarchive 3.8.11, zlib 1.4, Qt 6.12.1, CMake
4.5, GCC 16.2; CI also builds natively on Linux ARM64 (`ubuntu-24.04-arm`) and
Windows ARM64 (`windows-11-arm`, MSYS2 CLANGARM64).

```sh
# CLI (release binary at target/release/frar)
cargo build --release

# GUI + FFI library (cmake drives cargo for freerar-ffi)
make gui            # or: cmake -S gui -B gui/build -DCMAKE_BUILD_TYPE=Release && cmake --build gui/build

# Tests
make test           # cargo test + legacy 91-assertion suite + extended 195-assertion suite
make test-gui       # builds the offscreen QML smoke harness

# Install (frar, freerar-gui, libfreerar_ffi.so, desktop entry, icon, man page)
sudo make install

# Installer tests (install.sh, self-extracting installer, --user, --uninstall)
make test-installer
```

### Linux packages (`.deb` / `.rpm` / Arch)

Every release ships native packages for the common distros, alongside the
tarballs and installer:

```sh
# Fedora 41+ / RHEL 10+ / openSUSE Tumbleweed
sudo dnf install ./FreeRAR-0.1.0-linux-x86_64.rpm
# Debian 13+ / Ubuntu 25.04+ / 26.04
sudo apt install ./FreeRAR-0.1.0-linux-x86_64.deb
# Arch Linux / Manjaro
sudo pacman -U ./FreeRAR-0.1.0-linux-x86_64.pkg.tar.zst
```

ARM64 packages are named `...-linux-aarch64.{rpm,deb,pkg.tar.zst}`. The
packages install `frar` and `freerar-gui` to `/usr/bin`, `libfreerar_ffi.so`
to `/usr/lib`, plus the desktop entry, icon, man page and docs, and pull in
their dependencies automatically. The GUI needs **Qt 6.8+** (`qt6-base` +
`qt6-declarative` / `qt6-qtbase` + `qt6-qtdeclarative`); on older distros
(e.g. Ubuntu 24.04 LTS with Qt 6.4) use the self-extracting installer or
tarball below — `frar` works there, the GUI requires Qt 6.8+.

### Linux installer

Every release ships a self-extracting installer next to the tarball
(`FreeRAR-<ver>-linux-x86_64-installer.sh` and `...-linux-aarch64-installer.sh`),
and the tarballs contain the same `install.sh`:

```sh
# Install for the current user (~/.local/bin, already on PATH on most desktops)
./FreeRAR-0.1.0-linux-x86_64-installer.sh --user

# System-wide install (/usr/local)
sudo ./FreeRAR-0.1.0-linux-x86_64-installer.sh --system

# Custom prefix, or from an extracted tarball
./FreeRAR-0.1.0-linux-x86_64-installer.sh --prefix /opt/freerar
tar xzf FreeRAR-0.1.0-linux-x86_64.tar.gz && ./FreeRAR-0.1.0-linux-x86_64/install.sh --user

# Uninstall
./FreeRAR-0.1.0-linux-x86_64-installer.sh --uninstall --user
```

### Android

**APK — no-UI "Open with" extractor (Android 10+, arm64)** — attached to every
release as `FreeRAR-<ver>-android-arm64.apk`:

1. Install the APK.
2. In Files/Downloads or any file manager, tap an archive (`.rar`, `.7z`,
   `.zip`, `.tar`, `.gz`, `.bz2`, `.xz`, `.zst`, `.lz4`, `.iso`, `.cab`,
   `.lha`, ...) → **Open with → FreeRAR** (or Share → FreeRAR).
3. FreeRAR extracts it into `Download/FreeRAR/<archive-name>/` and shows a
   toast. Encrypted archives pop a password dialog; a wrong password asks
   again. The app has no launcher icon and no main window — it only handles
   archive files.

RAR/RAR5, 7z, ZIP, TAR, gz/bz2/xz/zst/lz4, ISO, CAB, LHA, cpio, XAR, AR and
RPM/DEB are handled by libarchive (built statically with zlib, bzip2,
xz/liblzma, zstd and lz4 for Android), with path-traversal protection and
symlink entries skipped. Android 10+ writes through MediaStore, so no storage
permissions are needed.

**Termux CLI** — the full `frar` command line inside
[Termux](https://f-droid.org/packages/com.termux/):

```sh
# In Termux (F-Droid build)
pkg install -y curl
curl -fsSL https://raw.githubusercontent.com/oakdz/FreeRAR/v0.1.0/packaging/android/termux-install.sh -o ~/freerar-install.sh
bash ~/freerar-install.sh
termux-setup-storage            # once: allow access to ~/storage/downloads

frar l ~/storage/downloads/file.rar
frar x ~/storage/downloads/file.rar -C ~/storage/downloads/extracted/
frar x -p ~/storage/downloads/secret.zip -C ~/storage/downloads/secret/
```

The Termux installer builds `frar` against Termux's `rust` + `libarchive`
packages and adds:
- `frar-pick` — opens Android's file picker (via **Termux:API** from F-Droid +
  `termux-api`, installed automatically), extracts the chosen archive into
  `~/storage/downloads/FreeRAR/<timestamp>/` and prompts for passwords
  (exit code 5 detection).
- a `~/.shortcuts/FreeRAR Extract` entry for **Termux:Widget** so extraction is
  a one-tap home-screen shortcut.
- man page and bash/zsh/fish completions under `$PREFIX`.

The same installer is attached to every release as
`FreeRAR-<ver>-termux-install.sh`. Source builds in Termux:
`pkg install rust libarchive clang make` then
`RUSTFLAGS="-L native=$PREFIX/lib" cargo build --release --bin frar`.

The installer places `frar` and `freerar-gui` in `<prefix>/bin`,
`libfreerar_ffi.so` in `<prefix>/lib` (the GUI finds it via RUNPATH
`$ORIGIN:$ORIGIN/../lib`), a desktop entry pointing at the installed GUI
binary, the SVG icon, `frar.1`, and docs under `<prefix>/share/doc/freerar`.
When running as a normal user it defaults to `~/.local` (no sudo needed).

Per-distro package lists, FreeBSD/Windows notes, troubleshooting and the
verified CI matrix are in **[docs/BUILDING.md](docs/BUILDING.md)**.

> The pre-Rust C++17 prototype lives in `legacy-cpp/` as a parity oracle and is
> not part of the build. See `docs/ARCHITECTURE-RUST.md` for the accepted
> architecture and trade-offs.

---

## Documentation

| Document | Contents |
|---|---|
| [docs/USER-GUIDE.md](docs/USER-GUIDE.md) | GUI tour: classic layout, browsing, preview, file manager, dialogs, settings |
| [docs/CLI.md](docs/CLI.md) | Every `frar` command, option, pattern rule, exit code and JSON shape |
| [docs/FORMATS.md](docs/FORMATS.md) | Creation/reading matrix, compression levels, encryption support, limitations |
| [docs/ARCHITECTURE-RUST.md](docs/ARCHITECTURE-RUST.md) | Approved architecture specification: workspace, traits, FFI, security, trade-offs |
| [docs/SECURITY.md](docs/SECURITY.md) | Threat model and path-safety guarantees of the Rust implementation |
| [docs/BUILDING.md](docs/BUILDING.md) | Linux/BSD/Windows/macOS builds, CMake/QML, testing, third-party licenses |
| [docs/ROADMAP.md](docs/ROADMAP.md) | What shipped in 0.1.0 and the phased plan toward 1.0/2.0 |
| [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md) | Code style, tests, adding formats, release checklist |
| [docs/PUBLISHING.md](docs/PUBLISHING.md) | Step-by-step GitHub upload, repo settings, first release |
| [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) | Contributor Covenant 2.1 |
| [docs/man/frar.1](docs/man/frar.1) | Man page (`man ./docs/man/frar.1`) |
| [CHANGELOG.md](CHANGELOG.md) | Release history |

---

## Repository layout

```text
freerar/
├── Cargo.toml                 Rust workspace
├── crates/
│   ├── freerar-core/          engine: formats, security, native ZIP crypto, libarchive FFI, ops
│   ├── freerar-cli/           `frar` command-line tool
│   └── freerar-ffi/           C ABI (cdylib/staticlib) + include/freerar_ffi.h
├── gui/                       Qt 6 / QML desktop shell (CMake; src/ C++ bridge, qml/)
├── tests/
│   ├── run_tests.sh           legacy CLI suite (91 assertions)
│   ├── cli_tests.sh           extended CLI suite (195 assertions)
│   ├── gui_smoke.cpp          offscreen QML smoke + screenshot harness
│   └── zip_crypto_ref.py      independent Python AES/ZipCrypto reference
├── docs/                      user, CLI, formats, architecture, security, build, roadmap, publishing
│   ├── screenshots/           README screenshots (main light/dark, welcome, file manager)
│   └── man/frar.1
├── .github/                   CI + release workflows, issue templates, PR template
├── CODE_OF_CONDUCT.md
├── packaging/                 freerar.desktop, freerar.svg, linux/installer, windows/MSI
├── legacy-cpp/                old C++ prototype (not built; parity oracle)
├── Makefile                   top-level build wrapper
└── LICENSE                    GPL-3.0-or-later
```

## Known limitations (0.1.0)

- Encrypted **7z/RAR** archives cannot be decrypted (libarchive limitation;
  use `7z`/`unrar` for those). Encrypted **ZIP/JAR** (AES + ZipCrypto) are fully
  supported. Encryption creation is only for ZIP/JAR.
- Add/Delete entries are rewrite-based (extract to temp + rebuild); Rename /
  Move entries inside an archive is not implemented yet (use convert).
- No multi-volume/split archives, no WAV/archive repair, no dynamic plugins.
- GUI: single selection at a time, no tabs/task-manager panel yet (planned).
- Single-file compression formats (`.gz`, `.bz2`, `.xz`, `.zst`, `.lz4`) take
  exactly one regular file.
- ZIP extraction of encrypted archives supports store and deflate; exotic ZIP
  methods (bzip2/lzma/zstd entries) are read via libarchive when unencrypted.

See [docs/ROADMAP.md](docs/ROADMAP.md) for the path ahead.

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).

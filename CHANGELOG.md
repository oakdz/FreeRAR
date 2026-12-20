# Changelog

All notable changes to FreeRAR are documented here. The project uses
[Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added (Linux distro packages: .deb, .rpm, Arch .pkg.tar.zst)

- `packaging/linux/build-packages.sh` builds native packages from a staged
  bundle for x86_64 and aarch64:
  - `.deb` (`freerar`, `amd64`/`arm64`, `dpkg-deb --build`): installs
    `/usr/bin/frar`, `/usr/bin/freerar-gui`, `/usr/lib/libfreerar_ffi.so`,
    desktop entry, icon, man page, docs; `Depends` on `libarchive13t64 |
    libarchive13` and Qt 6.8+ runtime libs (`libqt6core6t64 | libqt6core6
    (>= 6.8)`, Gui, Widgets, Network, Qml, Quick, QuickControls2, OpenGL),
    `Recommends` the `qml6-module-qtquick*` modules.
  - `.rpm` (`freerar`, x86_64/aarch64, `rpmbuild`): `Requires: glibc,
    libarchive, qt6-qtbase >= 6.8, qt6-qtdeclarative >= 6.8, libxkbcommon,
    fontconfig, dbus-libs, mesa-libGL`.
  - Arch `.pkg.tar.zst` (`freerar`, x86_64/aarch64) with `.PKGINFO`
    (`depend = glibc libarchive qt6-base qt6-declarative ...`).
- Release `v0.1.0` now attaches `.deb`, `.rpm` and `.pkg.tar.zst` for
  x86_64 and aarch64, includes them in `SHA256SUMS`, and the release notes
  have copy-paste install commands per distro (Fedora/RHEL `dnf install
  ./...rpm`, Debian/Ubuntu `apt install ./...deb`, Arch `pacman -U
  ./...pkg.tar.zst`, plus the universal `.sh` installer and a note that the
  GUI needs Qt 6.8+ while the CLI works on older distros).
- CI Linux jobs install `rpm` + `zstd`, build all three package formats from
  a test bundle and inspect them (`dpkg-deb --info/--contents`,
  `rpm -qip/-qlp`, `tar --zstd -tf`); failures emit the package build log.

### Fixed (GUI — dark menus and folder selection)

- **Dark-mode menus are no longer white**: new `gui/qml/components/AppMenu.qml`
  styles the `Menu` popup background (`theme.dialogBg`), border
  (`theme.panelBorder`), item text (`theme.text` / `theme.muted` when
  disabled), hover/down background (`theme.selection` / `theme.hover`), check
  marks, submenu arrows and separators from the app theme. Used for every menu
  bar dropdown (File / Archive / View / Tools / Help, including nested Open
  Recent) and the file-row context menu.
- **File browser: folders now highlight blue on click/press like files**
  (`FileBrowserDialog`): `rowClicked`/`rowPressed` select any entry (file or
  folder); double-click still enters folders. In `chooseFolder` mode pressing
  **Select Folder** accepts the blue-selected folder (or the current folder if
  none is selected); in open/save mode pressing Open/Save with a folder
  selected enters that folder instead of showing an error.
- GUI smoke harness now also captures `context_menu_dark.png` to verify the
  dark menu palette.

### Added (native `.fr` format + FR-X high-compression algorithm)

- **New native FreeRAR archive format `.fr`** (`FormatId::Fr`, id `fr`,
  description `FreeRAR archive (.fr)`), implemented in
  `crates/freerar-core/src/fr_native.rs` with no libarchive or external codec:
  full create/list/extract/test/preview/convert/add/delete support, CLI
  (`frar c x.fr ...`, `-f fr`), GUI Create Archive format list, file-browser
  filters, `frar formats` and docs. Container: 32-byte header (`FREERAR\x01`),
  block streams, TOC (`FRTOC`) with names, types, modes, mtimes, offsets and
  CRC32; directories, symlinks and Unicode names; no encryption.
- **FR-LZ** (levels 1–4, fast): LZ77 (32 KiB window, hash chains) + per-block
  canonical Huffman literal/length (286 symbols) and distance (30 symbols)
  codes with extra bits; stored fallback.
- **FR-X** (levels 5–9, very high compression): 4/8/16 MiB window (by level),
  4-byte hash chains (depth 32–320), lazy matching, rep distances, matches up
  to 4099 bytes, adaptive binary range coder with 5-state/position contexts,
  rep-index coding, 12-bit adaptive length trees, distance slot + direct high
  bits + adaptive low-bit align trees, previous-byte nibble/position literal
  contexts and matched-literal (match-byte) modeling. Incompressible blocks
  fall back to raw (max 9 bytes overhead per block).
- Benchmark (release build, 30 MB fixtures): repetitive log `-9` 29.6 MB →
  1.42 MB (≈20.9:1, 3.4 s) vs gzip 3.06 MB and 7z 1.25 MB; wordy text `-9`
  31.0 MB → 6.43 MB (4.8:1, 6.3 s); `-3` fast FR-LZ 3.3 MB / 0.23 s on the
  log. Highly redundant data can hit 1 GB → ~50 MB or less; encrypted/random
  data stays ~1:1 (stored).
- Tests: Rust unit tests for block round-trips, ratio/overhead, long-range
  window, corrupt blocks/headers and container round-trip; the extended CLI
  suite now round-trips `.fr` (symlink, Unicode, content, magic, level 9 vs 0,
  no-password error) — 195 assertions total.

### Added (Android APK — "Open with" extractor)

- **No-UI Android app** (`packaging/android/app/`, package
  `org.freerar.android`, minSdk 29 / targetSdk 34, arm64-v8a): registers
  `ACTION_VIEW` and `ACTION_SEND` filters for archive MIME types and extensions
  (`.rar`, `.7z`, `.zip`, `.jar`, `.tar`, `.gz`, `.tgz`, `.bz2`, `.xz`, `.zst`,
  `.lz4`, `.iso`, `.cab`, `.lha`, ...). Tapping an archive in any file manager
  → **Open with → FreeRAR** extracts it to `Download/FreeRAR/<archive-name>/`
  via MediaStore, shows a toast, and prompts for a password (with retry on
  wrong password) when the archive is encrypted. No launcher icon or main
  window.
- **Native extraction** (`jni/freerar_android.c`): libarchive via JNI with
  path-traversal protection, symlink skipping, raw single-file stream naming
  and `PASSWORD_REQUIRED`/`WRONG_PASSWORD` detection. Static Android libraries
  built by `packaging/android/build-native.sh`: zlib 1.3.1, bzip2 1.0.8, xz
  5.8.1 (liblzma), zstd 1.5.7, lz4 1.10.0 and libarchive 3.8.11 (RAR/RAR5, 7z
  with LZMA, ZIP, TAR, gz/bz2/xz/zst/lz4, ISO, CAB, LHA, cpio, XAR, AR, RPM,
  DEB).
- **Gradle-free APK build** (`packaging/android/build-apk.sh`): uses only
  `aapt2`, `javac`, `d8`, `zipalign`, `apksigner` + NDK r27c; produces
  `FreeRAR-<ver>-android-arm64.apk` (~3.9 MB). CI `android-apk` job and
  Release `release-android` job build and verify it (`apksigner verify`,
  `aapt2 dump badging`); the release attaches the APK and `SHA256SUMS`.
- Success dialog: after extraction the app shows **"File extracted
  successfully"** (`N files in Download/FreeRAR/<name>`) with **Open** and
  **Close** buttons. **Open** launches the folder in DocumentsUI / the user's
  file manager (SAF directory URI `primary:Download/FreeRAR/<name>` with
  `vnd.android.document/directory`; falls back to explicit Google/AOSP
  DocumentsUI, `resource/folder` file managers, the system Downloads screen,
  then a toast).
- Stable sideload signing key committed at
  `packaging/android/freerar.keystore` (alias/password `freerar`), used by
  `build-apk.sh` by default so future APKs update over an installed copy
  without uninstalling; override with `FREERAR_ANDROID_KEYSTORE`.
- Host tests `tests/android_extract_test.sh` (24 checks) compile the JNI
  extraction core with `-DFREERAR_HOST_TEST` against system libarchive and
  cover zip/7z extraction, encrypted-zip password states, traversal/symlink
  rejection, raw `.gz` naming and invalid input.

### Added (Android / Termux support)

- **Termux installer** `packaging/android/termux-install.sh` (also attached to
  releases as `FreeRAR-<ver>-termux-install.sh`): installs `rust`, `libarchive`,
  `clang`, `make`, `pkg-config`, `curl`, `termux-api`, downloads the release
  source tarball from GitHub, builds `frar` against Termux's libarchive
  (RAR/RAR5, 7z, ZIP, TAR, ISO, CAB, LHA, ...), and installs `$PREFIX/bin/frar`,
  `frar.1`, bash/zsh/fish completions, `frar-pick` and a
  `~/.shortcuts/FreeRAR Extract` Termux:Widget shortcut.
- **`frar-pick`**: Android file-picker helper using `termux-storage-get`
  (Termux:API). Detects encrypted archives (exit 5), prompts for the password,
  extracts into `~/storage/downloads/FreeRAR/<timestamp>/`, and sends a
  `termux-toast` on completion.
- CI adds an `android-check` job (`cargo check --target
  aarch64-linux-android` and `x86_64-linux-android` for `freerar-cli`) and
  runs `tests/android_script_tests.sh` (21 checks, `make test-android`) on both
  Linux jobs.
- Docs: README "Android (Termux)" section, `docs/BUILDING.md` Android notes,
  `docs/PUBLISHING.md` release asset entry.

### Added (new logo)

- New FreeRAR logo (`packaging/freerar.svg`): the WinRAR-style stack of three
  belt-bound flat books (violet, blue, green) with cream page blocks, brown
  leather belt and gold buckle — no background tile, transparent outside the
  books (like the classic WinRAR icon). PNG sizes 16–512 in
  `packaging/icons/freerar-*.png` and multi-resolution Windows
  `packaging/freerar.ico` are generated from the SVG by
  `packaging/make-icons.sh` (rsvg-convert).
- The GUI window/taskbar icon (`drawAppIcon()` in `gui/src/main.cpp`) draws the
  same transparent-background logo procedurally for 16–256 px; Windows MSI
  shortcuts and the Add/Remove Programs entry use `freerar.ico`
  (`ARPPRODUCTICON`); Linux desktop entry/installer use the updated SVG.

### Added (Linux installer)

- **Self-extracting Linux installers** published for x86_64 and aarch64:
  `FreeRAR-<ver>-linux-<arch>-installer.sh` (built by
  `packaging/linux/build-installer.sh` from the staged bundle). The same
  `packaging/linux/install.sh` is inside each tarball.
- `install.sh` options: `--user` (`~/.local`), `--system` (`/usr/local`, needs
  root), `--prefix DIR`, `--uninstall`, `--no-verify`, `--help`. Defaults to
  `~/.local` when run as a regular user and `/usr/local` as root; prints a PATH
  hint when `<prefix>/bin` is not on `PATH`.
- Installs `bin/frar`, `bin/freerar-gui`, `lib/libfreerar_ffi.so`, a desktop
  entry rewritten to `Exec=<prefix>/bin/freerar-gui` (+ `TryExec`), the SVG
  icon, `frar.1` man page and docs under `share/doc/freerar/`; `--uninstall`
  removes them. `tests/installer_tests.sh` (38 checks, `make test-installer`)
  covers tarball install, self-extracting install, `--user`, uninstall, PATH
  resolution via RUNPATH and error handling; CI runs it on x86_64 and ARM64.

### Added (ARM64 support)

- **Linux ARM64 (aarch64)**: new CI job on `ubuntu-24.04-arm` runs unit tests,
  both CLI suites (91 + 185 assertions), builds the QML GUI + offscreen smoke
  harness against Qt 6.8.3 (`install-qt-action` auto-selects `linux_gcc_arm64`),
  and the Release workflow publishes `FreeRAR-<ver>-linux-aarch64.tar.gz`.
- **Windows ARM64**: new CI job on `windows-11-arm` and Release job build with
  MSYS2 CLANGARM64 (`mingw-w64-clang-aarch64-*` packages) and publish
  `FreeRAR-<ver>-arm64.msi` and `FreeRAR-<ver>-windows-arm64-portable.zip`
  alongside the x64 assets and `SHA256SUMS`.
- `gui/CMakeLists.txt` links `libfreerar_ffi.dll.a` for every non-MSVC Windows
  toolchain (MinGW GCC and LLVM-mingw/Clang); `build-stage-msys2.sh` finds
  `windeployqt6` and runtime DLLs under any MSYS2 prefix including
  `/clangarm64`; `build-msi.ps1 -Arch arm64` stages inside `MSYSTEM=CLANGARM64`
  and sets `DOTNET_ROLL_FORWARD=LatestMajor` so WiX 4.0.5 runs on newer .NET
  runtimes.
- `make install` fix: `freerar-gui` now builds with RUNPATH
  `$ORIGIN:$ORIGIN/../lib`, so the installed binary in `$(PREFIX)/bin` finds
  `$(PREFIX)/lib/libfreerar_ffi.so`.

### Added (Ark / WinRAR / 7-Zip feature pass)

- **Add to archive** (`frar add <archive> <files>...`, GUI toolbar **Add** /
  Archive → Add Files…): rewrite-based merge into an existing archive;
  encrypted ZIP/JAR stay encrypted with the same password/crypto. Supported
  for every multi-file format FreeRAR writes (not single-file streams).
- **Delete entries** (`frar delete <archive> <pattern>...`, aliases `rm`/`del`;
  GUI toolbar **Delete**, Archive menu, row context menu): rewrite-based
  removal with confirmation dialog and glob/literal patterns.
- **Extract Here** and **Extract to "<folder>\"** quick actions (Archive
  menu), alongside the existing Extract… dialog.
- **Sortable columns** in GUI: click Name / Size / Type / Modified / Mode
  headers to sort ascending/descending (folders stay first, ▲/▼ indicator).
- **Row context menu**: View/Preview, Extract…, Extract This File As…,
  Delete from Archive….
- **Checksum (SHA-256)…** for the open archive (Archive menu, FFI `hash` op).
- **Ctrl+F** focuses the archive search box.
- **Built-in file manager is now movable and resizable**: drag its heading bar
  to move, drag the bottom-right grip to resize; it opens centered.
- Theme adjusted toward KDE Ark/Breeze: slightly rounded corners (cards 8,
  buttons/inputs 6, rows 4, dialogs 10, badges 4), Breeze blue selection
  (`#3DAEE9`), Breeze Light/Dark surfaces, still flat with no hover effects or
  animations.

### Changed

- **Classic-only pass (no modern look, no icons):** removed all icon glyphs —
  toolbar buttons are now plain text buttons (New, Open, Add, Extract, Test,
  Delete, Info, Settings, Dark/Light), file-list badges (`D/F/L/E`) are gone
  (folders just end with `/`), file-manager places/rows are text-only, the
  preview header badge was removed and the resize grip is an invisible hit
  area. Theme flattened to a classic Windows/7-Zip palette with 0 radius
  everywhere, square checkboxes, plain grey buttons (simple instant hover
  tint, no fade), no modern styling left. Restored the default Qt `MenuBar`
  delegate with `palette.mid` set to a classic light-blue highlight so
  File/Archive/View/Tools/Help open correctly again (the earlier custom
  delegate broke clicks); dropdown menus keep the plain themed highlight.
- Top menu bar items (File / Archive / View / Tools / Help) now highlight with
  the Breeze blue accent and white text on hover/open instead of the pale
  default background (custom `MenuBarItem` delegate); dropdown items use
  `theme.hover` via `AppMenu`.
- **All dialogs are now separate OS windows** (`popupType: Popup.Window`,
  Qt 6.8+): FileBrowserDialog, Extract, Create, Settings, Preview, Password,
  message and delete-confirmation windows carry proper window titles, can be
  moved/minimized independently behind the main window, and are centered over
  the main window when opened. FileBrowserDialog keeps its drag heading and
  resize grip.
- GUI redesigned to a **plain 7-Zip-style layout**: square corners (all radii
  0), flat grey buttons, classic blue selection with white text, compact
  24-px rows, no hover effects and no animations/transitions anywhere; menu bar
  (File / Archive / View / Tools / Help), flat toolbar (New, Open, Extract,
  Test, Info, Settings, theme toggle), address bar with ↑ Up + breadcrumb path
  + search, dense file table (Name / Size / Type / Modified / Mode), status
  bar with busy progress/Cancel and compressed size, welcome screen with
  Recent archives. Keyboard shortcuts Ctrl+N/O/E/T/W/Q/, and Ctrl+P.
- **Liquid Glass removed** (UI, settings, theme properties, blurred orbs,
  glass sheens). The old sidebar layout and Show-sidebar setting are gone;
  recent archives live on the welcome screen and in File → Open Recent.
- Theme rebalanced to a classic modern palette: moderate radii (cards 10,
  buttons/inputs 8, rows 6, dialogs 16, badges 6), flat Light/Dark panels,
  toolbar/header/status surfaces.
- All hover animations, hover color changes, springs, dialog fades and
  animated checkboxes removed (plain square checkbox with check mark, plain
  flat buttons). `AppButton` and `ToolbarButton` rewritten as flat square
  controls; `GlassCard` removed.

### Added

- Release workflow now publishes downloadable binaries on every `v*` tag:
  Linux bundle (`FreeRAR-<ver>-linux-x86_64.tar.gz` with `frar`, `freerar-gui`,
  `libfreerar_ffi.so`, desktop file, icon, man page, docs), Windows x64 MSI
  (`FreeRAR-<ver>-x64.msi`) and portable zip
  (`FreeRAR-<ver>-windows-x64-portable.zip`), plus `SHA256SUMS`; the Linux CI
  and release jobs install Qt 6.8.3 via `install-qt-action` so the QML build
  works on Ubuntu runners.
- `frar verify <file.sha256|archive>`: verifies SHA-256 checksum sidecars
  (GNU sha256sum, BSD `SHA256 (name) = hash`, and bare-hash formats, multiple
  entries, relative paths resolved against the checksum file). Plain `.tar.gz`
  and `.tar.xz` archives themselves remain fully supported for create/list/
  test/extract/convert (not encrypted — tar has no native encryption).
- Fixed GUI: **Create Archive format dropdown** now lists every format name
  (ZIP, JAR, TAR, tar.gz/xz/bz2/zst/lz4, gz, bz2, xz, zst, lz4, cpio, ar, iso,
  xar) — the custom ComboBox delegate now reads `ItemDelegate.text` bound to
  `textAt(index)` instead of an unresolved `modelData` lookup.
- Windows MSI installer packaging: `packaging/windows/build-stage-msys2.sh`,
  `packaging/windows/build-msi.ps1`, WiX v4 source generation with stable
  component GUIDs, Start Menu + Desktop shortcuts, fixed UpgradeCode, docs in
  `packaging/windows/README.md`, and a `windows-msi` CI job.
- GUI: built-in themed **FileBrowserDialog** (places sidebar, breadcrumb, Up,
  folder filter, "Archives only" and "Hidden" toggles, multi-select for Add
  Files, save-file name entry, folder picker) now powers **Open Archive**,
  **Save Archive As**, **Add Files / Add Folder**, **Extract destination
  Browse**, and **Extract As** — replacing the unthemed Qt fallback file
  dialogs that appeared on non-portal desktops such as dwm.
- `tests/cli_tests.sh` / `tests/run_tests.sh` detach stdin (`exec </dev/null`)
  and the Makefile redirects stdin so interactive overwrite prompts can never
  block `make test`.

### Fixed (XAR on libarchive 3.7.x)

- **XAR archives are now read, listed, extracted, tested, previewed and created
  by a native Rust engine** (`crates/freerar-core/src/xar_native.rs`, zlib TOC
  and data, SHA-1 checksums, base64-encoded non-ASCII names, directories and
  symlinks). libarchive 3.7.x — the version on Ubuntu 24.04 and Debian — misreads
  multi-file XAR entry sizes during extraction, which made `frar x` produce
  corrupt XAR contents and failed the extended CLI suite on the Ubuntu CI
  runner (`xar content matches`). Archives written by FreeRAR are readable by
  bsdtar/libarchive 3.7.2 and 3.8.11, and XAR files written by bsdtar 3.7.x or
  3.8.x are extracted correctly by FreeRAR.

### Fixed (CI / release pipeline)

- Linux CI and release jobs install Qt 6.8.3 with the runner's default Python
  pinned to 3.14 (the hosted runner's Python 3.15 breaks aqtinstall) and no
  longer request the non-existent `qtdeclarative` aqt module — Qt Quick, QML
  and QuickControls2 are part of the base Qt 6 archive.
- Windows builds link `freerar-gui.exe` against the MinGW import library
  (`libfreerar_ffi.dll.a`) instead of the `.dll` itself; `windeployqt6` lookup
  also probes `/ucrt64/bin` and `/mingw64/bin`. CMake appends the MSYS2
  `MINGW_PREFIX` to `CMAKE_PREFIX_PATH` and the Windows CI/stage scripts pass
  `-DCMAKE_PREFIX_PATH="${MINGW_PREFIX:-/ucrt64}"` so `find_package(Qt6)`
  finds MSYS2's Qt in `/ucrt64/lib/cmake/Qt6`.
- Windows MSI: the generated WiX source now recreates the staged directory tree
  (`platforms\`, `imageformats\`, `qml\...`) instead of flattening every file
  into `Program Files\FreeRAR`.
- CI and docs pin the WiX CLI to **4.0.5** (`dotnet tool install --global wix
  --version 4.0.5`): the current WiX v7 installed by `dotnet tool install
  --global wix` fails with `WIX7015: You must accept the Open Source
  Maintenance Fee (OSMF) EULA`.
- Windows staging (`build-stage-msys2.sh`) finds MinGW/UCRT64 runtime DLLs
  even when MSYS2 lives outside `C:\msys64` (e.g. `D:\a\_temp\msys64` on CI
  runners): `copy_deps` now normalizes `ldd` paths and matches the
  `ucrt64`/`mingw64`/`clang64` prefix anywhere, and no longer aborts under
  `set -o pipefail` when a binary has no matching DLLs.
- Fixed the Windows build of `ArchiveController::locationPlaces()`:
  `QDir::drives()` returns `QFileInfoList` (`QList<QFileInfo>`), not
  `QDir`s; the drive list now iterates `QFileInfo` and uses
  `absoluteFilePath()` (the Windows-only branch had never been compiled on
  Linux).
- `zip_native::tests::dos_roundtrip` is `#[cfg(unix)]`, so `cargo test`
  compiles on Windows. Both Windows jobs install the UCRT64 GCC toolchain
  explicitly (needed by rustc and CMake) and the MSYS2 job uses Ninja
  instead of the missing `mingw32-make`.
- FreeBSD CI installs `bash`, `coreutils` (for `sha256sum` in the CLI
  checksum test) and `python3`; Qt packages are no longer installed there
  since the FreeBSD job verifies the Rust core and `frar` CLI.
- Windows MSYS2 builds use the native MinGW CMake/Ninja packages
  (`mingw-w64-ucrt-x86_64-cmake` / `-ninja`) and pass
  `-DCMAKE_PREFIX_PATH="$(cygpath -m "$MINGW_PREFIX")"`; the MSYS `cmake`
  package fails inside Qt 6's config with `file RELATIVE_PATH must be passed a
  full path`. `build-msi.ps1` now auto-detects the MSYS2 root (`%MSYS2_ROOT%`,
  `%RUNNER_TEMP%\msys64`, `C:\msys64`) and CI passes the `msys2-location`
  output of `setup-msys2`, fixing `cargo: command not found` when MSYS2 is not
  at `C:\msys64`.

## [0.1.0] — 2026-12-19

First Rust-based release (replaces the earlier C++ prototype, kept in
`legacy-cpp/` as a parity oracle).

### Added

- **Rust workspace** (`freerar-core`, `freerar-cli`, `freerar-ffi`) implementing
  the approved architecture in `docs/ARCHITECTURE-RUST.md`.
- **`frar` CLI** (binary from crate `freerar-cli`): `create|c`, `extract|x`,
  `list|l`, `test|t`, `info|i`, `convert`, `formats`, `hash`, `completion`.
  `--json` output for list/info/formats, `-q`/`-v`, stable exit codes 0–6,
  safe-limit flags, SIGINT cancellation, SIGPIPE-friendly output.
- **Password-protected ZIP/JAR**: built-in safe-Rust ZIP engine (ZIP64,
  store/deflate) with AES-256 AE-2 creation, ZipCrypto creation (legacy
  option), and AES-128/192/256 (AE-1/AE-2) + ZipCrypto decryption; password
  prompt (`-p`), `--password`, `--password-file`, `--zipcrypto`.
- **Formats**: creation of 18 formats (7z, zip, jar, tar, tar.gz, tar.xz,
  tar.bz2, tar.zst, tar.lz4, gz, bz2, xz, zst, lz4, cpio, ar, iso, xar);
  JAR auto-manifest; reading of all libarchive formats (rar/rar5, cab, lha,
  rpm, deb/ar, iso, cpio, xar, warc, mtree, lzma, lzip, compress, ZIP-based
  formats). Single-file compression formats round-trip cleanly.
- **Qt 6 / QML GUI** (`freerar-gui`): modern layout with sidebar (recent
  archives, live archive info), breadcrumb navigation, whole-archive search,
  entries table, drag & drop, status-bar progress with cancel, overwrite
  prompt, **in-app preview without extraction** (text/image/hex) with
  **Extract As…** and **Open with Default App**, password dialogs, Create
  dialog (all formats, compression, excludes, symlinks, password + strength +
  AES/ZipCrypto), Extract dialog (overwrite policy, selected-only, preserve,
  no-symlinks, password), Test, persistent Settings.
- **Appearance**: System/Light/Dark themes, compact mode, and **Liquid Glass**
  mode (soft gradient backdrop, blurred orbs, translucent glass panels).
- **Core API**: `list`, `extract`, `create`, `test`, `read_entry`,
  `extract_entry_to`, `convert`, `sha256_file`, capability registry, path
  sanitizer, symlink containment, limits, zeroizing `SecretString`,
  cancellation via token.
- **FFI** (`freerar-ffi` + `gui/src/freerar_ffi.h`): C ABI, JSON request/result,
  progress/cancel/ask callbacks, `catch_unwind` at the boundary.
- **Docs**: README, CLI reference, user guide, formats, building, Rust
  architecture, security model, roadmap, contributing, man page `frar.1`.
- **Tests**: Rust unit tests, 91-assertion legacy CLI suite (reused as oracle),
  165-assertion extended CLI suite (formats, encryption, cross-checks with
  independent Python AES/ZipCrypto reference, convert, limits, JSON, exit
  codes, traversal attacks), offscreen QML smoke + screenshot harness.
- **Top-level Makefile**: `cli`, `gui`, `test`, `test-gui`, `install`.

### Known limitations

- Encrypted 7z/RAR decryption not supported (ZIP/JAR only).
- No in-place archive editing, multi-volume archives, archive repair, or
  dynamic plugins yet. GUI is single-selection without tabs/task-manager panel.

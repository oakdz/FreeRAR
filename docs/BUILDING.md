# Building FreeRAR

FreeRAR 0.1.0 is a Rust workspace (`crates/`) plus a Qt 6 / QML desktop shell
(`gui/`, built with CMake). All builds below were verified on Linux x86_64
(Arch, Rust 1.100.1, libarchive 3.8.11, Qt 6.12.1, CMake 4.5, GCC 16.2);
Windows/BSD/macOS steps follow the same commands and are covered by the CI
workflow drafts in `.github/workflows/` where possible.

## Requirements

| Dependency | Minimum | Used for |
|---|---|---|
| Rust toolchain (`rustc`, `cargo`) | stable 1.80+ (tested 1.100.1) | core, CLI, FFI |
| **libarchive** + dev link | 3.6+ (tested 3.8.11) | libarchive backend (linked with `-larchive`) |
| **CMake** | 3.16+ | GUI |
| **Qt 6** | 6.8+ (tested 6.12.1) with `Quick`, `QuickControls2`, `Gui`, `Widgets` | `freerar-gui` (dialogs use `popupType: Popup.Window`, Qt 6.8+) |
| C++17 compiler | GCC 9+, Clang 10+, MSVC 2019+ | Qt C++ bridge |
| Python 3 + `cryptography` | optional | independent AES/ZipCrypto cross-check in tests |

Rust crates are fetched from crates.io on first build (RustCrypto `aes`,
`hmac`, `sha1`, `sha2`, `pbkdf2`, `crc32fast`, `rand`, `zeroize`; `flate2`,
`clap`, `serde`, `rpassword`, `ctrlc`, `base64`, `libc`).

---

## ARM64 builds

No source changes are needed for ARM64 — the Rust core/CLI/FFI, libarchive FFI
(written against `libarchive.dll`/`.so` by name) and QML GUI are portable. CI
and the release workflow build them natively:

- **Linux ARM64 (aarch64)** — `ubuntu-24.04-arm` runner. `install-qt-action`
  detects the arm64 host and installs Qt 6.8.3 `linux_gcc_arm64`; everything
  else matches the x86_64 steps above (`cargo test`, both CLI suites, QML build
  + offscreen smoke). Release output: `FreeRAR-<ver>-linux-aarch64.tar.gz`.
- **Windows ARM64** — `windows-11-arm` runner with MSYS2 **CLANGARM64**.
  Install the ARM64 equivalents of the x64 packages:

  ```sh
  # MSYS2 CLANGARM64 shell
  pacman -S --needed \
    mingw-w64-clang-aarch64-clang \
    mingw-w64-clang-aarch64-lld \
    mingw-w64-clang-aarch64-cmake \
    mingw-w64-clang-aarch64-ninja \
    mingw-w64-clang-aarch64-rust \
    mingw-w64-clang-aarch64-libarchive \
    mingw-w64-clang-aarch64-qt6-base \
    mingw-w64-clang-aarch64-qt6-declarative \
    mingw-w64-clang-aarch64-qt6-tools
  cargo build --release
  cmake -S gui -B gui/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$(cygpath -m "$MINGW_PREFIX")"
  cmake --build gui/build
  ```

  From PowerShell, build the ARM64 MSI + staged folder with
  `pwsh -File packaging\windows\build-msi.ps1 -Arch arm64` (the script sets
  `MSYSTEM=CLANGARM64` automatically). Release outputs:
  `FreeRAR-<ver>-arm64.msi` and `FreeRAR-<ver>-windows-arm64-portable.zip`.
  On MSYS2 Clang/LLVM-mingw the GUI links `libfreerar_ffi.dll.a` just like the
  MinGW GCC build.

The `Makefile` `install` target works on any architecture; `freerar-gui` has
RUNPATH `$ORIGIN:$ORIGIN/../lib` so `$(PREFIX)/bin/freerar-gui` finds
`$(PREFIX)/lib/libfreerar_ffi.so`.

### Android APK (no-UI "Open with" extractor)

`packaging/android/app/` is a tiny framework-only Android app (no AndroidX,
no Gradle): `MainActivity.java` receives `ACTION_VIEW`/`ACTION_SEND` intents
for archive MIME types and extensions, copies the content URI to cache,
extracts through `jni/freerar_android.c` (libarchive via JNI), publishes the
files to `Download/FreeRAR/<archive-name>/` with MediaStore (API 29+), shows a
toast, and prompts for a password when `PASSWORD_REQUIRED`/`WRONG_PASSWORD` is
returned. There is no launcher intent filter or layout.

Build requirements: JDK 17 (`javac`/`keytool`/`java`), Android SDK
build-tools 34 + platform android-34, Android NDK r27c, CMake, python3.

```sh
export ANDROID_HOME=/path/to/android-sdk
export ANDROID_NDK_ROOT=/path/to/android-ndk-r27c

# 1. static codecs + libarchive for Android (zlib, bzip2, xz/lzma, zstd, lz4)
bash packaging/android/build-native.sh /tmp/freerar-android-native/arm64-v8a arm64-v8a

# 2. JNI library + Java + resources + signed APK (no Gradle needed)
bash packaging/android/build-apk.sh --version 0.1.0 \
  --native-prefix /tmp/freerar-android-native/arm64-v8a \
  --output dist/FreeRAR-0.1.0-android-arm64.apk
```

`build-apk.sh` uses `aapt2`, `javac`, `d8`, `zipalign` and `apksigner`
directly. It signs with the committed sideload key
`packaging/android/freerar.keystore` (alias/password `freerar`, override with
`FREERAR_ANDROID_KEYSTORE`), so newer APKs install as updates over older ones. Supported ABI:
`arm64-v8a` (also `armeabi-v7a`/`x86_64` via `--abi`; the release ships
arm64). CI's `android-apk` job installs the SDK/NDK, builds the APK and
verifies it with `apksigner verify` + `aapt2 dump badging` (`native-code:
'arm64-v8a'`).

The JNI extraction core is also compiled for the host by
`tests/android_extract_test.sh` (`-DFREERAR_HOST_TEST`, 24 checks: zip/7z,
encrypted zip password states, traversal/symlink rejection, raw `.gz` naming,
invalid input).

### Android (Termux CLI)

Termux provides `rust`, `libarchive` (full codec set: zlib, bzip2, xz, zstd,
lz4, OpenSSL — so RAR/RAR5, 7z, ZIP, TAR etc. all work) and `clang`. The
supported route is `packaging/android/termux-install.sh`:

```sh
# inside Termux on Android
pkg install -y curl
bash <(curl -fsSL https://raw.githubusercontent.com/oakdz/FreeRAR/v0.1.0/packaging/android/termux-install.sh)
# or from a release asset:
#   curl -fsSL .../FreeRAR-0.1.0-termux-install.sh -o ~/freerar-install.sh && bash ~/freerar-install.sh
```

It installs dependencies (`pkg install rust libarchive clang make pkg-config
curl termux-api`), downloads the release source tarball, builds
`frar` with `RUSTFLAGS="-L native=$PREFIX/lib" cargo build --release --locked
-p freerar-cli --bin frar`, installs `$PREFIX/bin/frar`, the man page,
completions, `frar-pick` (Android file picker via Termux:API) and a
`~/.shortcuts/FreeRAR Extract` Termux:Widget shortcut.

- `packaging/android/frar-pick`: uses `termux-storage-get` to pick an archive,
  detects password-protected archives (exit 5) and prompts, extracts into
  `~/storage/downloads/FreeRAR/<timestamp>/`, toasts the result.
- Host-side tests: `tests/android_script_tests.sh` (`make test-android`) mock
  `termux-storage-get` and exercise plain/encrypted/wrong-password/cancel
  flows against the real `frar` binary; CI also runs
  `cargo check --target aarch64-linux-android -p freerar-cli` (plus
  `x86_64-linux-android`).
- Android needs `termux-setup-storage` once to access
  `~/storage/downloads` / `~/storage/shared`. Android 10+ scoped storage is
  handled by Termux's shared-storage symlinks and the Termux:API picker.

### Linux distro packages (.deb / .rpm / Arch)

`packaging/linux/build-packages.sh <bundle-dir> <version> <out-dir> <x86_64|aarch64>`
turns a staged bundle into:

- `FreeRAR-<ver>-linux-<arch>.deb` — built with `dpkg-deb --build` (package name `freerar`, arch `amd64`/`arm64`):
  `usr/bin/frar`, `usr/bin/freerar-gui`, `usr/lib/libfreerar_ffi.so`,
  desktop entry, icon, man page, `/usr/share/doc/freerar`; `Depends` covers
  `libarchive13(t64)`, Qt 6.8+ runtime libraries and xcb/GL/font/dbus
  libraries, `Recommends` lists the Qt Quick QML modules.
- `FreeRAR-<ver>-linux-<arch>.rpm` — built with `rpmbuild` from a generated
  spec (`freerar` name; `Requires: glibc, libarchive, qt6-qtbase >= 6.8,
  qt6-qtdeclarative >= 6.8, libxkbcommon, fontconfig, dbus-libs, mesa-libGL`).
- `FreeRAR-<ver>-linux-<arch>.pkg.tar.zst` — Arch Linux package with
  `.PKGINFO` (`depend = glibc libarchive qt6-base qt6-declarative ...`),
  installable with `sudo pacman -U`.

Tools needed on the build host: `dpkg-deb` (dpkg), `rpmbuild` (package `rpm`
on Ubuntu), `zstd` + `tar --zstd`. Missing tools are skipped with a warning.
The Release workflow builds packages for x86_64 and aarch64; CI's Linux jobs
build all three from a test bundle and inspect them (`dpkg-deb --info/--contents`,
`rpm -qip/-qlp`, `tar --zstd -tf`).

The packages require Qt 6.8+ for the GUI (Fedora 41+, Debian 13+, Ubuntu
25.04+/26.04, current Arch). On older distros (Ubuntu 24.04 LTS has Qt 6.4)
the GUI cannot load; use the tarball/installer — `frar` works there.

### Linux installer

`packaging/linux/install.sh` installs a staged bundle (the same layout as the
release tarball) and `packaging/linux/build-installer.sh` wraps it as a
self-extracting `FreeRAR-<ver>-linux-<arch>-installer.sh` used by the Release
workflow:

```sh
# From the repo (after `make cli gui`):
bash tests/installer_tests.sh               # or: make test-installer

# Install from a release tarball's extracted folder or installer script:
./FreeRAR-0.1.0-linux-x86_64/install.sh --user      # ~/.local
./FreeRAR-0.1.0-linux-x86_64-installer.sh --prefix /opt/freerar
./FreeRAR-0.1.0-linux-x86_64-installer.sh --uninstall --user
```

Defaults: regular user → `~/.local`; root → `/usr/local`; `--system` requires
root. Installs `bin/frar`, `bin/freerar-gui`, `lib/libfreerar_ffi.so`,
`share/applications/freerar.desktop` (Exec rewritten to the absolute installed
path), `share/icons/hicolor/scalable/apps/freerar.svg`,
`share/man/man1/frar.1` and `share/doc/freerar/`. Prints a PATH hint if
`<prefix>/bin` is not on `PATH`; `--uninstall` removes the installed files.

---

## Build (top level)

```sh
# CLI only → target/release/frar
cargo build --release

# CLI + GUI → also gui/build/freerar-gui and libfreerar_ffi.so
make gui            # = cmake configure + build (drives cargo for freerar-ffi)

# Everything
make all
```

The top-level `Makefile` targets:

| Target | Effect |
|---|---|
| `make cli` | `cargo build --release` |
| `make gui` | build Rust FFI + Qt/QML shell |
| `make test` | `cargo test --release` + legacy suite (`tests/run_tests.sh`) + extended suite (`tests/cli_tests.sh`) |
| `make test-cli` | CLI suites only (release binary) |
| `make test-gui` | builds the offscreen QML smoke harness (`gui/build/freerar-gui-smoke`) |
| `make install` | installs `frar`, `freerar-gui`, `libfreerar_ffi.so`, desktop entry, icon, man page under `PREFIX` (default `/usr/local`) with optional `DESTDIR` |
| `make fmt` / `make clippy` | `cargo fmt --all` / `cargo clippy --all-targets -- -D warnings` |
| `make clean` | `cargo clean` + remove `gui/build` |

Manual CMake for the GUI:

```sh
cmake -S gui -B gui/build -DCMAKE_BUILD_TYPE=Release
cmake --build gui/build -j"$(nproc)"
```

CMake runs `cargo build --release -p freerar-ffi` as a custom command and
copies `target/release/libfreerar_ffi.so` (`.dylib`/`.dll` on other platforms)
next to the executable, with an `$ORIGIN` rpath so the binary finds it. Override
the library path with `-DFREERAR_FFI_LIB=…` if cross-compiling. Add
`-DFREERAR_BUILD_SMOKE=ON` to also build the smoke harness.

---

## Linux packages

### Arch Linux

```sh
sudo pacman -S --needed base-devel rust libarchive qt6-base qt6-declarative cmake
cargo build --release && make gui && make test
```

(If `cmake` is missing, `pip install --user cmake` works as a fallback.)

### Debian / Ubuntu

```sh
sudo apt-get install -y build-essential rustc cargo libarchive-dev cmake \
  qt6-base-dev qt6-declarative-dev libqt6opengl6-dev libgl1-mesa-dev
cargo build --release && make gui
```

### Fedora

```sh
sudo dnf install -y gcc gcc-c++ rust cargo libarchive-devel cmake \
  qt6-qtbase-devel qt6-qtdeclarative-devel
```

### Alpine

```sh
apk add build-base rust cargo libarchive-dev cmake qt6-qtbase-dev qt6-qtdeclarative-dev
```

---

## BSD

```sh
# FreeBSD
pkg install -y rust libarchive cmake qt6-base qt6-declarative bash coreutils python3
cargo build --release && make gui && make test
```

Commands are identical on OpenBSD/NetBSD with their package names; Rust and Qt
must be installed from packages. The CLI is the primary supported surface on
BSD; report GUI issues if QML modules are missing on your release.

---

## Windows

### MSYS2 UCRT64 (tested target in CI)

Use the **native MinGW** CMake and Ninja packages (`mingw-w64-ucrt-x86_64-cmake`
/ `-ninja`), not the MSYS `cmake` package: Qt 6's CMake config errors out under
MSYS CMake (`file RELATIVE_PATH must be passed a full path`). Run from the
**MSYS2 UCRT64** shell:

```sh
pacman -S --needed \
  mingw-w64-ucrt-x86_64-gcc \
  mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-rust \
  mingw-w64-ucrt-x86_64-libarchive \
  mingw-w64-ucrt-x86_64-qt6-base \
  mingw-w64-ucrt-x86_64-qt6-declarative \
  mingw-w64-ucrt-x86_64-qt6-tools
cargo build --release
cmake -S gui -B gui/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$(cygpath -m "$MINGW_PREFIX")"
cmake --build gui/build
```

The GUI links against the Rust import library `target/release/libfreerar_ffi.dll.a`.
Run `windeployqt6 --release gui/build/freerar-gui.exe` and copy
`libarchive-13.dll` and `freerar_ffi.dll` next to the executable to distribute.
The Rust core uses `archive_read/write_open_filename_w` on `_WIN32` for Unicode
paths.

### Windows MSI installer

From a normal PowerShell prompt on Windows (needs MSYS2 UCRT64 packages and the
WiX v4 CLI `wix`; see `packaging/windows/README.md` for the full package list):

```powershell
dotnet tool install --global wix --version 4.0.5
pwsh -File packaging\windows\build-msi.ps1 -Version 0.1.0
# -> dist\FreeRAR-0.1.0-x64.msi
```

The two-step pipeline is `packaging/windows/build-stage-msys2.sh` (cargo +
CMake GUI + `windeployqt6` + MinGW DLL collection into `stage\`) followed by
`build-msi.ps1` (generates the WiX source for every staged file and runs
`wix build`). The installer places FreeRAR in `Program Files\FreeRAR`, adds
Start Menu shortcuts (FreeRAR and a `frar` command prompt) and a Desktop
shortcut, and uninstalls cleanly. The GitHub Actions `windows-msi` job runs
this pipeline; it has not been executed on the Linux development machine.

### MSVC

Install Rust via rustup (`x86_64-pc-windows-msvc`), Qt 6 for MSVC, CMake, and
libarchive (vcpkg: `vcpkg install libarchive:x64-windows`; pass include/lib
paths so the linker finds `archive.lib`). Then:

```bat
cargo build --release
cmake -S gui -B gui/build -DCMAKE_BUILD_TYPE=Release -DFREERAR_FFI_LIB=%CD%\target\release\freerar_ffi.dll
```

MSVC linking of the Rust cdylib uses the import library produced by cargo; if
needed build `freerar-ffi` as `staticlib` and pass that instead.

---

## macOS

```sh
brew install rust libarchive cmake qt
cargo build --release
cmake -S gui -B gui/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build gui/build
```

---

## Testing

```sh
cargo test --release                                   # unit tests (core + FFI)
FREERAR=$PWD/target/release/frar bash tests/run_tests.sh     # 91 assertions (legacy suite)
FRAR=$PWD/target/release/frar bash tests/cli_tests.sh        # 195 assertions (extended suite)
```

The extended suite covers all 18 creation formats round-trips, JAR manifest,
single-file compression formats, excludes/dereference/levels, filters,
overwrite policies, AES-256 and ZipCrypto creation/extraction with wrong-password
exit codes, independent Python reference verification and extraction of
reference-created encrypted archives (when `python3` + `cryptography` are
present), conversion, safe limits, JSON validation, exit codes and path
traversal attacks.

### GUI smoke test

```sh
make test-gui
mkdir -p /tmp/freerar_ui
QT_QPA_PLATFORM=offscreen gui/build/freerar-gui-smoke /path/to/archive.zip /tmp/freerar_ui
# encrypted archive + password + entry path:
QT_QPA_PLATFORM=offscreen gui/build/freerar-gui-smoke enc.zip /tmp/freerar_ui 'secret' a.txt
```

The harness loads `Main.qml`, switches appearance modes, opens the archive,
navigates folders, runs search, screenshots dialogs, previews a file (and
exercises the encrypted-entry password prompt when given an entry + password),
extracts, tests, creates a new archive and reopens it. Screenshots are written
to the output directory (`welcome*.png`, `main_*.png`, `*_dialog.png`,
`folder_view.png`, `preview_dialog.png`, `password_dialog.png`).

---

## Third-party components and licenses

| Component | License | Notes |
|---|---|---|
| Rust crates listed above | MIT / Apache-2.0 (RustCrypto crates: MIT/Apache-2.0; `flate2`: MIT/Apache-2.0; `clap`: MIT/Apache-2.0; others permissive) | Static linkage into binaries; `cargo deny` recommended in CI for audits |
| **libarchive** | BSD-2-Clause | Dynamically linked (`-larchive`) |
| **Qt 6** (Quick, QuickControls2, Gui, Widgets) | LGPL-3.0 / GPL-3.0 / commercial | Dynamically linked; GUI is GPL-3.0-or-later (compatible). Keep Qt license notices with binaries |
| Compression libraries pulled in by libarchive at runtime | zlib, xz, bz2, zstd, lz4 (permissive) | System packages |

FreeRAR code is **GPL-3.0-or-later**; see [../LICENSE](../LICENSE).

## Troubleshooting

| Error | Fix |
|---|---|
| `error: linker cc not found` / cannot find `-larchive` | Install a C compiler and libarchive development package (the linker needs `libarchive.so` / `archive.lib`). |
| `Could NOT find Qt6 (Quick QuickControls2 …)` | Install Qt 6 declarative + base development packages (`qt6-declarative-dev`, `qt6-qtdeclarative-devel`, `qt6-base`). |
| `moc`/`rcc`/`qmlcachegen` missing | Install the full Qt 6 development tooling package (not just runtime libs). |
| `freerar-gui: error while loading shared libraries: libfreerar_ffi.so` | Keep `libfreerar_ffi.so` next to the binary (CMake copies it), or install via `make install` (rpath `$ORIGIN/../lib`). |
| Tests needing Python are skipped | Install `python3` and `pip install cryptography` for the independent AES/ZipCrypto cross-checks. |
| Unicode names appear empty in archives | Ensure a UTF-8 locale; the CLI calls `setlocale(LC_ALL, "")` and FFI does the same on startup. |
| Legacy C++ prototype build | It lives in `legacy-cpp/` and is not part of the Rust build; see `legacy-cpp/README.md`. |

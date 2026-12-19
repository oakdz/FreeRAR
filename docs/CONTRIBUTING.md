# Contributing to FreeRAR

Thanks for wanting to make FreeRAR better. Bug reports, build fixes for other
platforms, documentation improvements and focused pull requests are welcome.

## Ground rules

- Be decent to each other. Technical disagreement is fine; personal attacks are not. See [CODE_OF_CONDUCT.md](../CODE_OF_CONDUCT.md).
- Every change must keep FreeRAR **free software** (GPL-3.0-or-later). By
  contributing you agree to license your work under those terms.
- Security-sensitive reports: see [SECURITY.md](SECURITY.md) — report privately first.

## Getting started

```sh
git clone <your-fork-url> freerar && cd freerar
cargo build --release        # frar CLI
make gui                     # Qt 6 / QML GUI (CMake drives cargo for freerar-ffi)
make test                    # cargo test + legacy + extended CLI suites
make test-gui                # builds the offscreen QML smoke harness
```

See [BUILDING.md](BUILDING.md) for per-platform packages and requirements.

## Where things live

| Area | Files |
|---|---|
| Rust core engine | `crates/freerar-core/src/` (`ops.rs`, `libarchive.rs`, `zip_native.rs`, `security.rs`, `format.rs`, `options.rs`, `progress.rs`, `secret.rs`, `entry.rs`, `error.rs`) |
| CLI (`frar`) | `crates/freerar-cli/src/main.rs` |
| C ABI | `crates/freerar-ffi/src/lib.rs`, `gui/src/freerar_ffi.h` |
| GUI (Qt 6 / QML) | `gui/qml/*.qml`, `gui/qml/components/`, `gui/src/*.{h,cpp}` |
| Tests | `tests/run_tests.sh`, `tests/cli_tests.sh`, `tests/gui_smoke.cpp`, `tests/zip_crypto_ref.py` |
| Docs | `docs/`, `README.md`, `CHANGELOG.md`, `docs/man/frar.1` |
| Legacy C++ prototype | `legacy-cpp/` (parity oracle only — do not add features) |

The architecture and threading model are described in
[ARCHITECTURE-RUST.md](ARCHITECTURE-RUST.md).

## Coding style

- **Rust (edition 2021)**, safe by default: `unsafe` only in the libarchive FFI
  wrapper (`libarchive.rs`) and small documented libc helpers. No new crate
  without an issue discussing it (workspace dependencies are pinned in the root
  `Cargo.toml`).
- **C++17** only for the thin Qt C++ bridge in `gui/src/`. QML stays declarative;
  colors/sizes come from the `theme` context object (edit `theme.h`), never
  hard-coded per file.
- Formatting: `cargo fmt` for Rust; 4 spaces for C++/QML; match surrounding style.
- Naming: Rust `snake_case` functions/variables, `PascalCase` types; C++
  private members trailing `_`.
- Errors are returned as values (`Result<T, FreerarError>` with stable
  `ErrorCode` exit codes 0–6). Core never panics across FFI; entry points wrap
  in `catch_unwind`.
- Keep `freerar-core` free of Qt/QML/CLI concerns.
- Comments explain *why* (especially security decisions and format quirks).
- SPDX header on source files: `// SPDX-License-Identifier: GPL-3.0-or-later`.

## Making a change

1. **Open an issue** for anything larger than a small fix (new formats,
   options, UI changes) so design can be agreed first.
2. Branch, implement, and **add tests**:
   - core/CLI behaviour, formats, encryption, patterns, overwrite policies,
     limits, security → unit tests in the Rust module and/or assertions in
     `tests/cli_tests.sh` (reuse the existing helper functions `check`,
     `expect_code`).
   - crypto changes → keep `tests/zip_crypto_ref.py` cross-checks passing.
   - GUI → extend `tests/gui_smoke.cpp` and inspect the offscreen screenshots.
3. Update documentation in the same change:
   - options → `--help`, `docs/CLI.md`, `docs/man/frar.1`;
   - format support → `docs/FORMATS.md`, `crates/freerar-core/src/format.rs`,
     `tests/cli_tests.sh`;
   - GUI → `docs/USER-GUIDE.md`; roadmap → `docs/ROADMAP.md`;
   - `CHANGELOG.md` under an `Unreleased` heading.
4. Run `cargo fmt --all`, `cargo clippy --all-targets -- -D warnings`,
   `make test`, `make test-gui`; fix every warning.
5. Commit with a clear subject (`cli: add --max-depth option`, `gui: …`,
   `core: …`) and open a pull request describing what and why.

### Checklist for a new writable format

1. Add the `FormatId` variant + `as_str` / `extension` / `description` /
   `capabilities` / `parse` / `from_extension` entries in `format.rs`.
2. Add the libarchive format/filter setup in `libarchive.rs::create`.
3. Add the extension to the GUI’s known-extensions list and format descriptions
   (`gui/src/archive_controller.cpp`, `Main.qml` `isKnownArchive`).
4. Add the format to `tests/cli_tests.sh` and `docs/FORMATS.md` / `README.md`.

### New operation exposed to QML

1. Implement it in `crates/freerar-core/src/ops.rs`.
2. Add a JSON request arm in `crates/freerar-ffi/src/lib.rs` (document keys in
   `docs/CLI.md` or the architecture doc).
3. Add controller glue in `gui/src/archive_controller.cpp` and UI in QML.

### Security fixes

Path handling and ZIP parsing are security-critical. Any change to
`sanitize_entry_path`, `symlink_stays_inside`, `prepare_target`, the ZIP
central-directory parser or target construction needs a regression assertion in
`tests/cli_tests.sh` (path traversal section) or a Rust unit test that fails
before the fix. Keep `docs/SECURITY.md` in sync.

## Testing tips

```sh
# CLI suites against any binary
FREERAR=$PWD/target/release/frar tests/run_tests.sh
FRAR=$PWD/target/release/frar tests/cli_tests.sh

# GUI smoke + screenshots (offscreen, no display needed)
make test-gui
mkdir -p /tmp/freerar_ui
QT_QPA_PLATFORM=offscreen gui/build/freerar-gui-smoke archive.zip /tmp/freerar_ui
QT_QPA_PLATFORM=offscreen gui/build/freerar-gui-smoke enc.zip /tmp/freerar_ui 'secret' a.txt
```

## Publishing

See [PUBLISHING.md](PUBLISHING.md) for uploading the repository to GitHub,
repository settings and cutting releases (the tag-driven `release.yml`
workflow builds the Linux bundle and Windows MSI).

## Release checklist (maintainers)

1. Bump the workspace version in `Cargo.toml` and `gui/CMakeLists.txt`;
   move the `CHANGELOG.md` entry from *Unreleased* to the new version/date.
2. `make clean && make all && make test && make test-gui`.
3. Tag `vX.Y.Z`; produce source archive and release binaries for Linux
   (x86_64), Windows (MSYS2 UCRT64), FreeBSD; attach checksums.
4. Update packaging recipes (distro packages, Flatpak manifest, etc.).

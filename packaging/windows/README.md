# FreeRAR Windows packaging

Two scripts produce the Windows deliverables:

| Script | Produces |
|---|---|
| `build-stage-msys2.sh` | `packaging/windows/stage/` — relocatable folder with `frar.exe`, `freerar-gui.exe`, `freerar_ffi.dll`, Qt 6 runtime + QML modules, MinGW runtime DLLs, `README.md`, `LICENSE` |
| `build-msi.ps1` | Calls the staging script, generates a WiX v4 source for every staged file, and builds `dist/FreeRAR-<version>-x64.msi` |

## Prerequisites

1. **MSYS2** (default `C:\msys64`; the script also checks `%MSYS2_ROOT%` and
   `%RUNNER_TEMP%\msys64`) with the **UCRT64** environment packages. Use the
   native MinGW CMake/Ninja packages, not the MSYS `cmake` package (Qt 6's CMake
   config fails under MSYS CMake):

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
   ```

   For **ARM64** builds, use the MSYS2 **CLANGARM64** environment with the
   `mingw-w64-clang-aarch64-*` equivalents (`clang`, `lld`, `cmake`, `ninja`,
   `rust`, `libarchive`, `qt6-base`, `qt6-declarative`, `qt6-tools`).
   `build-msi.ps1 -Arch arm64` selects `MSYSTEM=CLANGARM64` automatically.

2. **WiX Toolset v4 CLI** (the `wix` command). Pin `4.0.5`: WiX v7 refuses
   to run with `WIX7015` unless the Open Source Maintenance Fee EULA is
   accepted; v4.0.5 is the plain MS-RL release:

   ```powershell
   dotnet tool install --global wix --version 4.0.5
   # ensure %USERPROFILE%\.dotnet\tools is on PATH (the script also probes it)
   ```

3. Windows PowerShell 5.1+ or PowerShell 7 (`pwsh`).

## Build the MSI

From a normal PowerShell prompt in the repository root:

```powershell
pwsh -File packaging\windows\build-msi.ps1
# → dist\FreeRAR-0.1.0-x64.msi

# Windows ARM64 (on a Windows 11 ARM64 machine with MSYS2 CLANGARM64 packages)
pwsh -File packaging\windows\build-msi.ps1 -Arch arm64
# → dist\FreeRAR-0.1.0-arm64.msi
```

Useful options:

| Option | Effect |
|---|---|
| `-Version 0.1.0` | MSI ProductVersion (keep the same fixed UpgradeCode across versions) |
| `-Arch x64` / `-Arch arm64` | Installer architecture |
| `-MsiName FreeRAR-custom.msi` | Output filename in `dist\` |
| `-StageOnly` | Build `stage\` only (skip WiX) |
| `-NoStage` | Reuse an existing `stage\` folder |
| `-KeepWxs` | Keep `FreeRAR.generated.wxs` for inspection |
| `-Msys2Root D:\msys64` | MSYS2 location (default: auto-detect `%MSYS2_ROOT%`, `%RUNNER_TEMP%\msys64`, `C:\msys64`) |

You can also run the staging step manually from the **MSYS2 UCRT64** shell:

```sh
bash packaging/windows/build-stage-msys2.sh
```

## What the MSI installs

- Per-machine install into `C:\Program Files\FreeRAR\` (64-bit component).
- **Start menu → FreeRAR** folder:
  - **FreeRAR** — launches `freerar-gui.exe`;
  - **FreeRAR Command Line (frar)** — opens a command prompt with `frar` on PATH.
- **Desktop shortcut** to `freerar-gui.exe`.
- Full payload: GUI, CLI, Rust FFI DLL, Qt runtime & QML modules (via
  `windeployqt6 --qmldir gui/qml`), libarchive and MinGW runtime DLLs.
- Uninstall removes all installed files, shortcuts and registry keys
  (`Software\FreeRAR`). Upgrades use a fixed `UpgradeCode`
  `{7C4E9A52-3B8D-4F1A-9E2C-6D5B8A1F0C37}` with `MajorUpgrade` (uninstall old
  version first / replace).

## Notes and verification status

- The staging script and MSI generator were written against WiX v4 schema and
  MSYS2 UCRT64 paths but **cannot be executed on the Linux development box**
  (no Windows, no `pwsh`, no `wix`). They are exercised by the `windows-msi`
  GitHub Actions job in `.github/workflows/ci.yml`; treat the first CI run as
  the verification gate.
- WiX IDs for files/components are generated deterministically from relative
  paths via MD5 so MSI component rules stay stable across builds of the same
  version. The file names are stored as opaque IDs (`fil_0`, `cmp_0`, …).
- Kernel32/Qt/WinRT system DLLs are not staged; `windeployqt6` and the Windows
  loader provide them. Only `/ucrt64/bin` DLLs from `ldd` are copied.
- The installer does not register file associations or shell context menus yet
  (planned; keep them optional so FreeRAR never hijacks defaults).
- For a portable build, zip the output of `build-stage-msys2.sh` directly.

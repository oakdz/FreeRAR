# Publishing FreeRAR on GitHub

Everything in the repository is ready to publish. This guide covers the first
upload, the repository settings to fill in, and cutting the first release.

---

## 0. Pre-flight (already done, re-check if you changed anything)

```sh
cd /home/bopery7/HELP/freerar
make test          # cargo unit tests + 91 legacy CLI asserts + 195 extended CLI asserts
make test-gui      # offscreen QML smoke (optional; needs Qt 6.8+)
ls -la LICENSE CODE_OF_CONDUCT.md README.md docs/
```

Files that should exist before the first push:

| File | Purpose |
|---|---|
| `README.md` | Landing page: features, screenshots, quick start, build, docs links |
| `LICENSE` | GPL-3.0-or-later full text |
| `CODE_OF_CONDUCT.md` | Contributor Covenant 2.1 |
| `CHANGELOG.md` | Release notes (`Unreleased` + `0.1.0`) |
| `CONTRIBUTING.md` (in `docs/`) | How to contribute, style, tests |
| `docs/SECURITY.md` | Security model and reporting |
| `.github/ISSUE_TEMPLATE/` | Bug / feature forms, links to docs & advisories |
| `.github/PULL_REQUEST_TEMPLATE.md` | PR checklist |
| `.github/workflows/ci.yml` | CI: Linux x64/ARM64, FreeBSD, Windows x64/ARM64 MSYS2, Windows MSI, Android target check + APK build |
| `.github/workflows/release.yml` | Tag-driven release: Linux x64/ARM64 tarballs + Windows x64/ARM64 MSI/portable zip + checksums → GitHub Release |
| `.gitignore` | Excludes `target/`, `gui/build/`, `legacy-cpp/build/`, editors |

Before publishing, replace the placeholder `OWNER` in
`.github/ISSUE_TEMPLATE/config.yml` with your GitHub username (or just delete
that file if you prefer the default issue chooser).

Check `git status` after staging: no `target/`, `gui/build/`, `packaging/windows/stage/`
or `dist/` files should be tracked (`.gitignore` handles them).

---

## 1. First commit and push

Git identity is not configured on this machine yet, and `gh` is not installed —
the plain `git` path is below.

```sh
cd /home/bopery7/HELP/freerar

git init -b main
git config user.name  "Your Name"
git config user.email "you@example.com"

git add .
git status                       # sanity check what will be committed
git commit -m "FreeRAR 0.1.0: Rust archive manager with frar CLI and Qt 6/QML GUI"
```

Create an **empty** repository named `freerar` at <https://github.com/new>:
public, **do not** add README / .gitignore / license (the repo already has them).

```sh
git remote add origin git@github.com:YOURNAME/freerar.git   # SSH; or https://github.com/YOURNAME/freerar.git
git push -u origin main
```

If you prefer the GitHub CLI (`gh`), install it (`pacman -S github-cli`), log in
with `gh auth login`, and replace the last two commands with:

```sh
gh repo create freerar --public --source=. --remote=origin --push
```

---

## 2. Repository settings (About panel on GitHub)

Click **Edit** next to *About* and fill in:

- **Description:** `Free and open-source archive manager for Linux, BSD and Windows — Rust engine, frar CLI, Qt 6/QML GUI`
- **Website:** leave empty (or your docs site later)
- **Topics:** `archive`, `archive-manager`, `compression`, `zip`, `7zip`, `jar`, `tar`, `encryption`, `aes-256`, `rust`, `qt6`, `qml`, `cli`, `linux`, `windows`, `bsd`, `gplv3`, `foss`
- License: **GNU General Public License v3.0** (GitHub detects `LICENSE` automatically).
- Features: keep **Issues** and **Discussions** enabled; disable the Wiki (docs live in `docs/`).

Branch protection (optional but recommended once CI is green):
*Settings → Branches → Add rule* for `main` → require pull request reviews
and the `linux` / `windows-msys2` checks.

---

## 3. Watch CI on the first push

- **Actions → CI** runs `linux`, `linux-arm64` (`ubuntu-24.04-arm`), `freebsd`
  (VM), `windows-msys2`, `windows-arm64` (`windows-11-arm`, MSYS2 CLANGARM64)
  and `windows-msi`.
- The Linux jobs are the reference: cargo tests, both CLI suites, QML build
  and offscreen GUI smoke.
- FreeBSD/Windows jobs are the verification gate for those platforms; the MSI
  job builds `dist/FreeRAR-0.1.0-x64.msi` as an artifact. If a platform job
  fails, open its log — the steps mirror `docs/BUILDING.md`.
- Optional: turn on **Dependabot → security updates** and secret scanning in
  *Settings → Security*.

---

## 4. Cut the first release

The `release.yml` workflow fires on any tag matching `v*`:

```sh
git tag -a v0.1.0 -m "FreeRAR 0.1.0"
git push origin v0.1.0
```

It runs the full test suite and publishes a GitHub Release with these binaries
attached:

| Asset | What it is |
|---|---|
| `FreeRAR-0.1.0-linux-x86_64.tar.gz` | Linux x64 bundle: `frar`, `freerar-gui`, `libfreerar_ffi.so`, `install.sh`, desktop file, icon, man page, docs |
| `FreeRAR-0.1.0-linux-x86_64-installer.sh` | Self-extracting Linux x64 installer (`--user`, `--system`, `--prefix DIR`, `--uninstall`) |
| `FreeRAR-0.1.0-linux-x86_64.deb` | Debian/Ubuntu package (`freerar`, amd64; Qt 6.8+ GUI runtime) |
| `FreeRAR-0.1.0-linux-x86_64.rpm` | Fedora/RHEL/openSUSE package (`freerar`, x86_64; Qt 6.8+ GUI runtime) |
| `FreeRAR-0.1.0-linux-x86_64.pkg.tar.zst` | Arch Linux package (`freerar`, x86_64) |
| `FreeRAR-0.1.0-linux-aarch64.tar.gz` | Linux ARM64 bundle (same contents, built on `ubuntu-24.04-arm`) |
| `FreeRAR-0.1.0-linux-aarch64-installer.sh` | Self-extracting Linux ARM64 installer |
| `FreeRAR-0.1.0-linux-aarch64.deb` / `.rpm` / `.pkg.tar.zst` | ARM64 distro packages (Debian/Ubuntu arm64, Fedora aarch64, Arch aarch64) |
| `FreeRAR-0.1.0-x64.msi` | Windows x64 installer (Start Menu + Desktop shortcuts) |
| `FreeRAR-0.1.0-windows-x64-portable.zip` | Windows x64 portable folder (no install) |
| `FreeRAR-0.1.0-android-arm64.apk` | Android 10+ no-UI "Open with" archive extractor (arm64; RAR/RAR5, 7z, ZIP, ...; password dialog) |
| `FreeRAR-0.1.0-termux-install.sh` | Android/Termux installer script for `frar` + `frar-pick` |
| `FreeRAR-0.1.0-arm64.msi` | Windows ARM64 installer (built on `windows-11-arm`, MSYS2 CLANGARM64) |
| `FreeRAR-0.1.0-windows-arm64-portable.zip` | Windows ARM64 portable folder (no install) |
| `SHA256SUMS` | SHA-256 checksums for every file above |

Verify locally:

```sh
sha256sum -c SHA256SUMS
```

The Linux job uses Rust stable and Qt 6.8.3 (`jurplel/install-qt-action`), so
the QML GUI builds on the Ubuntu runner; Windows uses MSYS2 UCRT64 + WiX. If
one of the two platform jobs fails, the publish job waits — fix the job and
re-run it from the Actions tab, or delete/re-push the tag once fixed.

For later versions: bump `version` in `Cargo.toml`, `gui/CMakeLists.txt` and
`src/theme` / `setApplicationVersion` if hard-coded, move the `CHANGELOG.md`
entry out of `Unreleased`, commit, then tag `vX.Y.Z`.

---

## 5. What to keep out of git

`.gitignore` already excludes:

```
target/            Rust build artifacts
gui/build/         CMake/QML build output
dist/              release bundles and MSIs
legacy-cpp/build/  old C++ prototype build
```

Also never commit:

- password files, test archives with real personal data, private keys;
- `packaging/windows/stage/` (generated by `build-msi.ps1`);
- editor caches.

`legacy-cpp/` **is** committed on purpose: it is the old C++ prototype kept as
a behavioural oracle, clearly marked not built (`legacy-cpp/README.md`).

---

## 6. Optional next steps after the first push

1. **Screenshots for the README** are in `docs/screenshots/`; regenerate any
   time with `make test-gui` and running the smoke harness.
2. **GitHub Pages / website** — the docs are plain Markdown and render well in
   GitHub itself; no site needed initially.
3. **Packaging repos** — once 0.1.0 is out: AUR `PKGBUILD` for Arch, Flatpak
   manifest for the GUI, winget manifest pointing at the MSI URL.
4. **Security advisories** — reporters can use *Security → Report a
   vulnerability*, which pairs with `docs/SECURITY.md`.
5. **Roadmap issue** — pin an issue with the checklist from `docs/ROADMAP.md`
   (Rename/Move inside archive, multi-volume, archive comments, SFX, repair,
   shell context-menu integration, iOS… macOS signing, translations).

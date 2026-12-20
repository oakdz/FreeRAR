#!/usr/bin/env bash
# Build Linux distro packages (.deb, .rpm, Arch .pkg.tar.zst) from a staged
# FreeRAR Linux bundle (the same folder that is tarred for the release).
#
# Usage: build-packages.sh <bundle-dir> <version> <out-dir> <x86_64|aarch64>
# Requires: dpkg-deb for .deb, rpmbuild for .rpm, zstd for the Arch package.
# Missing tools are skipped with a warning so the script can run anywhere.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

if [ $# -lt 4 ]; then
    echo "usage: $0 <bundle-dir> <version> <out-dir> <x86_64|aarch64>" >&2
    exit 2
fi
BUNDLE="$(cd "$1" && pwd)"
VERSION="$2"
OUT_DIR="$3"
ARCH="$4"
case "$ARCH" in
    x86_64)  DEB_ARCH="amd64"; RPM_ARCH="x86_64";  ARCH_ARCH="x86_64" ;;
    aarch64) DEB_ARCH="arm64"; RPM_ARCH="aarch64"; ARCH_ARCH="aarch64" ;;
    *) echo "error: unsupported arch '$ARCH' (use x86_64 or aarch64)" >&2; exit 2 ;;
esac

for f in frar freerar-gui libfreerar_ffi.so freerar.desktop freerar.svg frar.1; do
    if [ ! -f "$BUNDLE/$f" ]; then
        echo "error: bundle is missing $f (looked in $BUNDLE)" >&2
        exit 1
    fi
done

mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/freerar-pkg.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Shared install tree (same layout as `make install`).
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/lib" "$ROOT/usr/share/applications" \
         "$ROOT/usr/share/icons/hicolor/scalable/apps" "$ROOT/usr/share/man/man1" \
         "$ROOT/usr/share/doc/freerar"
install -m 755 "$BUNDLE/frar" "$ROOT/usr/bin/frar"
install -m 755 "$BUNDLE/freerar-gui" "$ROOT/usr/bin/freerar-gui"
install -m 755 "$BUNDLE/libfreerar_ffi.so" "$ROOT/usr/lib/libfreerar_ffi.so"
install -m 644 "$BUNDLE/freerar.desktop" "$ROOT/usr/share/applications/freerar.desktop"
install -m 644 "$BUNDLE/freerar.svg" "$ROOT/usr/share/icons/hicolor/scalable/apps/freerar.svg"
install -m 644 "$BUNDLE/frar.1" "$ROOT/usr/share/man/man1/frar.1"
for doc in README.md LICENSE CHANGELOG.md CODE_OF_CONDUCT.md; do
    if [ -f "$BUNDLE/$doc" ]; then
        install -m 644 "$BUNDLE/$doc" "$ROOT/usr/share/doc/freerar/$doc"
    fi
done
if [ -d "$BUNDLE/docs" ]; then
    cp -R "$BUNDLE/docs" "$ROOT/usr/share/doc/freerar/docs"
fi
find "$ROOT" -type d -exec chmod 755 {} +
find "$ROOT" -type f -exec chmod u+rw,go+r {} +
chmod 755 "$ROOT/usr/bin/frar" "$ROOT/usr/bin/freerar-gui" "$ROOT/usr/lib/libfreerar_ffi.so"
SIZE_KB="$(du -sk "$ROOT" | awk '{print $1}')"

# ---- .deb (Debian 13+, Ubuntu 25.04+ / 26.04+) -----------------------------
if command -v dpkg-deb >/dev/null 2>&1; then
    DEB_ROOT="$WORK/deb/freerar_${VERSION}_${DEB_ARCH}"
    mkdir -p "$DEB_ROOT/DEBIAN"
    cp -a "$ROOT/." "$DEB_ROOT/"
    cat > "$DEB_ROOT/DEBIAN/control" <<EOF
Package: freerar
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${DEB_ARCH}
Maintainer: FreeRAR contributors <noreply@users.noreply.github.com>
Installed-Size: ${SIZE_KB}
Depends: libc6, libarchive13t64 | libarchive13, libqt6core6t64 (>= 6.8) | libqt6core6 (>= 6.8), libqt6gui6t64 (>= 6.8) | libqt6gui6 (>= 6.8), libqt6widgets6t64 (>= 6.8) | libqt6widgets6 (>= 6.8), libqt6network6t64 | libqt6network6, libqt6qml6t64 (>= 6.8) | libqt6qml6 (>= 6.8), libqt6quick6t64 (>= 6.8) | libqt6quick6 (>= 6.8), libqt6quickcontrols2-6t64 (>= 6.8) | libqt6quickcontrols2-6 (>= 6.8), libqt6opengl6t64 | libqt6opengl6, libgl1, libxkbcommon0, libfontconfig1, libdbus-1-3
Recommends: qml6-module-qtquick, qml6-module-qtquick-controls, qml6-module-qtquick-layouts, qml6-module-qtquick-window, qml6-module-qtquick-templates, qml6-module-qtquick-dialogs, qml6-module-qtqml-workerscript, qml6-module-qtqml-models
Homepage: https://github.com/oakdz/freerar
Description: Free and open-source archive manager with CLI and Qt 6/QML GUI
 FreeRAR creates, extracts, lists, tests and converts archives (7z, zip, jar,
 tar.*, gz/bz2/xz/zst/lz4, cpio, ar, iso, xar and its native .fr format) and
 reads RAR/RAR5, CAB, LHA, RPM, DEB and other libarchive formats. Includes the
 frar command line tool and the freerar-gui desktop application.
EOF
    DEB_OUT="$OUT_DIR/FreeRAR-${VERSION}-linux-${ARCH}.deb"
    dpkg-deb --build --root-owner-group "$DEB_ROOT" "$DEB_OUT" >/dev/null
    echo "Built $DEB_OUT"
else
    echo "warning: dpkg-deb not found; skipping .deb" >&2
fi

# ---- .rpm (Fedora 41+, RHEL 10+, openSUSE Tumbleweed) ----------------------
if command -v rpmbuild >/dev/null 2>&1; then
    RF="$WORK/rpm"
    mkdir -p "$RF/BUILD" "$RF/RPMS" "$RF/SOURCES" "$RF/SPECS" "$RF/SRPMS" "$RF/ROOT"
    cp -a "$ROOT/." "$RF/ROOT/"
    SPEC="$RF/SPECS/freerar.spec"
    CHANGELOG_DATE="$(LC_ALL=C date '+%a %b %d %Y')"
    cat > "$SPEC" <<EOF
Name: freerar
Version: ${VERSION}
Release: 1
Summary: Free and open-source archive manager (CLI + Qt 6/QML GUI)
License: GPL-3.0-or-later
URL: https://github.com/oakdz/freerar
BuildArch: ${RPM_ARCH}
AutoReqProv: no
Requires: glibc
Requires: libarchive
Requires: qt6-qtbase >= 6.8
Requires: qt6-qtdeclarative >= 6.8
Requires: libxkbcommon
Requires: fontconfig
Requires: dbus-libs
Requires: mesa-libGL

%description
FreeRAR creates, extracts, lists, tests and converts archives (7z, zip, jar,
tar.*, gz/bz2/xz/zst/lz4, cpio, ar, iso, xar and its native .fr format) and
reads RAR/RAR5, CAB, LHA, RPM, DEB and other libarchive formats. Includes the
frar command line tool and the freerar-gui desktop application.

%install
cp -a "${RF}/ROOT/." %{buildroot}/

%files
/usr/bin/frar
/usr/bin/freerar-gui
/usr/lib/libfreerar_ffi.so
/usr/share/applications/freerar.desktop
/usr/share/icons/hicolor/scalable/apps/freerar.svg
/usr/share/man/man1/frar.1
/usr/share/doc/freerar

%changelog
* ${CHANGELOG_DATE} FreeRAR contributors <noreply@users.noreply.github.com> - ${VERSION}-1
- FreeRAR ${VERSION}
EOF
    rpmbuild -bb \
        --define "_topdir $RF" \
        --define "__os_install_post %{nil}" \
        --define "debug_package %{nil}" \
        --define "_build_id_links none" \
        --target "$RPM_ARCH" "$SPEC" >/dev/null
    RPM_BUILT="$(find "$RF/RPMS" -name '*.rpm' | head -n 1)"
    if [ -z "$RPM_BUILT" ]; then
        echo "error: rpmbuild produced no .rpm" >&2
        exit 1
    fi
    RPM_OUT="$OUT_DIR/FreeRAR-${VERSION}-linux-${ARCH}.rpm"
    cp "$RPM_BUILT" "$RPM_OUT"
    echo "Built $RPM_OUT"
else
    echo "warning: rpmbuild not found; skipping .rpm" >&2
fi

# ---- Arch Linux package (.pkg.tar.zst) -------------------------------------
if command -v zstd >/dev/null 2>&1 && tar --help 2>/dev/null | grep -q -- '--zstd'; then
    AR="$WORK/arch"
    cp -a "$ROOT" "$AR"
    NOW="$(date +%s)"
    cat > "$AR/.PKGINFO" <<EOF
pkgname = freerar
pkgbase = freerar
pkgver = ${VERSION}-1
pkgdesc = Free and open-source archive manager (frar CLI + Qt 6/QML GUI)
url = https://github.com/oakdz/freerar
builddate = ${NOW}
packager = FreeRAR contributors <noreply@users.noreply.github.com>
size = $((SIZE_KB * 1024))
arch = ${ARCH_ARCH}
license = GPL-3.0-or-later
depend = glibc
depend = libarchive
depend = qt6-base
depend = qt6-declarative
depend = libxkbcommon
depend = fontconfig
depend = hicolor-icon-theme
EOF
    PKG_OUT="$OUT_DIR/FreeRAR-${VERSION}-linux-${ARCH}.pkg.tar.zst"
    (cd "$AR" && tar --zstd -cf "$PKG_OUT" .PKGINFO usr)
    echo "Built $PKG_OUT"
else
    echo "warning: tar --zstd/zstd not found; skipping Arch package" >&2
fi

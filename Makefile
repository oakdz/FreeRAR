# FreeRAR — top-level build (Rust core/CLI + Qt 6 / QML GUI)
# SPDX-License-Identifier: GPL-3.0-or-later

CARGO    ?= cargo
CMAKE    ?= cmake
PREFIX   ?= /usr/local
GUI_BUILD := gui/build
FRAR     := target/release/frar
GUI      := $(GUI_BUILD)/freerar-gui
FFI_LIB  := target/release/libfreerar_ffi.so
JOBS     := $(shell nproc 2>/dev/null || echo 4)

.PHONY: all cli gui test test-cli test-gui test-installer test-android install uninstall clean fmt clippy

all: cli gui

cli:
	$(CARGO) build --release

gui: cli
	$(CMAKE) -S gui -B $(GUI_BUILD) -DCMAKE_BUILD_TYPE=Release
	$(CMAKE) --build $(GUI_BUILD) -j$(JOBS)

test: cli
	$(CARGO) test --release </dev/null
	FREERAR=$(CURDIR)/$(FRAR) bash tests/run_tests.sh </dev/null
	FRAR=$(CURDIR)/$(FRAR) bash tests/cli_tests.sh </dev/null

test-cli: cli
	FREERAR=$(CURDIR)/$(FRAR) bash tests/run_tests.sh </dev/null
	FRAR=$(CURDIR)/$(FRAR) bash tests/cli_tests.sh </dev/null

test-gui: gui
	$(CMAKE) -S gui -B $(GUI_BUILD) -DCMAKE_BUILD_TYPE=Release -DFREERAR_BUILD_SMOKE=ON
	$(CMAKE) --build $(GUI_BUILD) --target freerar-gui-smoke -j$(JOBS)
	@echo "GUI smoke harness built: $(GUI_BUILD)/freerar-gui-smoke"
	@echo "Run: QT_QPA_PLATFORM=offscreen $(GUI_BUILD)/freerar-gui-smoke <archive> <outdir> [password] [encrypted_entry]"

test-installer: gui
	bash tests/installer_tests.sh </dev/null

test-android: cli
	bash tests/android_script_tests.sh </dev/null
	bash tests/android_extract_test.sh </dev/null

install: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/lib \
		$(DESTDIR)$(PREFIX)/share/applications \
		$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps \
		$(DESTDIR)$(PREFIX)/share/man/man1
	install -m 755 $(FRAR) $(DESTDIR)$(PREFIX)/bin/frar
	install -m 755 $(GUI) $(DESTDIR)$(PREFIX)/bin/freerar-gui
	install -m 755 $(FFI_LIB) $(DESTDIR)$(PREFIX)/lib/libfreerar_ffi.so
	install -m 644 packaging/freerar.desktop $(DESTDIR)$(PREFIX)/share/applications/freerar.desktop
	install -m 644 packaging/freerar.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/freerar.svg
	install -m 644 docs/man/frar.1 $(DESTDIR)$(PREFIX)/share/man/man1/frar.1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/frar $(DESTDIR)$(PREFIX)/bin/freerar-gui
	rm -f $(DESTDIR)$(PREFIX)/lib/libfreerar_ffi.so
	rm -f $(DESTDIR)$(PREFIX)/share/applications/freerar.desktop
	rm -f $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/freerar.svg
	rm -f $(DESTDIR)$(PREFIX)/share/man/man1/frar.1

fmt:
	$(CARGO) fmt --all

clippy:
	$(CARGO) clippy --all-targets -- -D warnings

clean:
	$(CARGO) clean
	rm -rf $(GUI_BUILD)

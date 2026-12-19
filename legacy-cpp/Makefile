# FreeRAR — build file for Linux, BSD and MSYS2 (see docs/BUILDING.md for Windows/MSVC)
# SPDX-License-Identifier: GPL-3.0-or-later

CXX      ?= c++
PKG_CONFIG ?= pkg-config
CXXFLAGS ?= -O2
WARN     := -Wall -Wextra -Wpedantic
STD      := -std=c++17
BUILD    := build
PREFIX   ?= /usr/local
BINDIR   := $(PREFIX)/bin
DATADIR  := $(PREFIX)/share

LIBARCHIVE_CFLAGS := $(shell $(PKG_CONFIG) --cflags libarchive 2>/dev/null)
LIBARCHIVE_LIBS   := $(shell $(PKG_CONFIG) --libs libarchive 2>/dev/null || echo -larchive)
ZLIB_CFLAGS       := $(shell $(PKG_CONFIG) --cflags zlib 2>/dev/null)
ZLIB_LIBS         := $(shell $(PKG_CONFIG) --libs zlib 2>/dev/null || echo -lz)
CRYPTO_CFLAGS     := $(shell $(PKG_CONFIG) --cflags libcrypto 2>/dev/null)
CRYPTO_LIBS       := $(shell $(PKG_CONFIG) --libs libcrypto 2>/dev/null || echo -lcrypto)
CORE_CFLAGS       := $(LIBARCHIVE_CFLAGS) $(ZLIB_CFLAGS) $(CRYPTO_CFLAGS)
CORE_LIBS         := $(LIBARCHIVE_LIBS) $(ZLIB_LIBS) $(CRYPTO_LIBS)

QT_CFLAGS := $(shell $(PKG_CONFIG) --cflags Qt6Widgets 2>/dev/null)
QT_LIBS   := $(shell $(PKG_CONFIG) --libs Qt6Widgets 2>/dev/null)
MOC_DIR   := $(shell qmake6 -query QT_HOST_LIBEXECS 2>/dev/null)
ifeq ($(MOC_DIR),)
MOC := moc
else
MOC := $(MOC_DIR)/moc
endif
HAVE_QT := $(shell if $(PKG_CONFIG) --exists Qt6Widgets 2>/dev/null && (command -v $(MOC) >/dev/null 2>&1 || test -x $(MOC)); then echo yes; fi)

MOC_HEADERS := src/gui/main_window.h src/gui/worker.h src/gui/dialogs.h src/gui/archive_model.h
MOC_SRCS    := $(patsubst src/gui/%.h,$(BUILD)/moc_%.cpp,$(MOC_HEADERS))
MOC_OBJS    := $(MOC_SRCS:.cpp=.o)

GUI_SRCS := main.cpp dialogs.cpp main_window.cpp archive_model.cpp worker.cpp
GUI_OBJS := $(patsubst %.cpp,$(BUILD)/gui_%.o,$(GUI_SRCS)) $(MOC_OBJS)

.PHONY: all cli gui install uninstall test clean

ifeq ($(HAVE_QT),yes)
all: cli gui
else
all: cli
	@echo "note: Qt6 Widgets not found — skipped freerar-gui (install Qt6 development packages to build it)"
endif

cli: $(BUILD)/freerar

gui: $(BUILD)/freerar-gui

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/freerar_core.o: src/core/freerar.cpp src/core/freerar.h src/core/zip_engine.h | $(BUILD)
	$(CXX) $(STD) $(CXXFLAGS) $(WARN) $(CORE_CFLAGS) -c $< -o $@

$(BUILD)/zip_engine.o: src/core/zip_engine.cpp src/core/zip_engine.h | $(BUILD)
	$(CXX) $(STD) $(CXXFLAGS) $(WARN) $(CORE_CFLAGS) -c $< -o $@

$(BUILD)/freerar_cli.o: src/cli/main.cpp src/core/freerar.h | $(BUILD)
	$(CXX) $(STD) $(CXXFLAGS) $(WARN) $(LIBARCHIVE_CFLAGS) -c $< -o $@

$(BUILD)/freerar: $(BUILD)/freerar_core.o $(BUILD)/zip_engine.o $(BUILD)/freerar_cli.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(CORE_LIBS)

$(BUILD)/moc_%.cpp: src/gui/%.h | $(BUILD)
	$(MOC) $(QT_CFLAGS) -Isrc/gui $< -o $@

$(BUILD)/moc_%.o: $(BUILD)/moc_%.cpp
	$(CXX) $(STD) $(CXXFLAGS) $(WARN) -fPIC $(QT_CFLAGS) -Isrc/gui -c $< -o $@

$(BUILD)/gui_%.o: src/gui/%.cpp src/core/freerar.h | $(BUILD)
	$(CXX) $(STD) $(CXXFLAGS) $(WARN) -fPIC $(QT_CFLAGS) -Isrc/gui -c $< -o $@

$(BUILD)/freerar-gui: $(GUI_OBJS) $(BUILD)/freerar_core.o $(BUILD)/zip_engine.o
	@if [ "$(HAVE_QT)" != "yes" ]; then echo "error: Qt6 Widgets development files are required to build freerar-gui"; exit 1; fi
	$(CXX) $(CXXFLAGS) $^ -o $@ $(QT_LIBS) $(CORE_LIBS)

install: all
	install -d $(DESTDIR)$(BINDIR) $(DESTDIR)$(DATADIR)/applications $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps $(DESTDIR)$(DATADIR)/man/man1
	install -m 755 $(BUILD)/freerar $(DESTDIR)$(BINDIR)/freerar
	@if [ -f $(BUILD)/freerar-gui ]; then install -m 755 $(BUILD)/freerar-gui $(DESTDIR)$(BINDIR)/freerar-gui; fi
	install -m 644 packaging/freerar.desktop $(DESTDIR)$(DATADIR)/applications/freerar.desktop
	install -m 644 packaging/freerar.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/freerar.svg
	install -m 644 docs/man/freerar.1 $(DESTDIR)$(DATADIR)/man/man1/freerar.1

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/freerar $(DESTDIR)$(BINDIR)/freerar-gui
	rm -f $(DESTDIR)$(DATADIR)/applications/freerar.desktop
	rm -f $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/freerar.svg
	rm -f $(DESTDIR)$(DATADIR)/man/man1/freerar.1

test: cli
	bash tests/run_tests.sh

clean:
	rm -rf $(BUILD)

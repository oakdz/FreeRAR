# FreeRAR — alternative CMake build (handy on Windows/MSVC and IDEs)
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.16)
project(freerar VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_path(LIBARCHIVE_INCLUDE_DIR NAMES archive.h REQUIRED)
find_library(LIBARCHIVE_LIBRARY NAMES archive archive_static REQUIRED)
find_package(ZLIB REQUIRED)
find_package(OpenSSL REQUIRED)

add_library(freerar_core STATIC src/core/freerar.cpp src/core/zip_engine.cpp)
target_include_directories(freerar_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${LIBARCHIVE_INCLUDE_DIR})
target_link_libraries(freerar_core PUBLIC ${LIBARCHIVE_LIBRARY} ZLIB::ZLIB OpenSSL::Crypto)

add_executable(freerar src/cli/main.cpp)
target_link_libraries(freerar PRIVATE freerar_core)

if(MSVC)
    target_compile_options(freerar PRIVATE /W4 /utf-8)
    target_compile_options(freerar_core PRIVATE /W4 /utf-8)
endif()

find_package(Qt6 QUIET COMPONENTS Widgets)
if(Qt6_FOUND)
    set(CMAKE_AUTOMOC ON)
    add_executable(freerar-gui WIN32
        src/gui/main.cpp
        src/gui/main_window.cpp
        src/gui/main_window.h
        src/gui/dialogs.cpp
        src/gui/dialogs.h
        src/gui/archive_model.cpp
        src/gui/archive_model.h
        src/gui/worker.cpp
        src/gui/worker.h
    )
    target_include_directories(freerar-gui PRIVATE src/gui)
    target_link_libraries(freerar-gui PRIVATE freerar_core Qt6::Widgets)
    if(MSVC)
        target_compile_options(freerar-gui PRIVATE /utf-8)
    endif()
    install(TARGETS freerar-gui RUNTIME DESTINATION bin)
else()
    message(STATUS "Qt6 Widgets not found — building the CLI only")
endif()

include(GNUInstallDirs)
install(TARGETS freerar RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(UNIX AND NOT APPLE)
    install(FILES packaging/freerar.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES packaging/freerar.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
    install(FILES docs/man/freerar.1 DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
endif()

enable_testing()
if(UNIX)
    add_test(NAME cli_tests COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tests.sh)
    set_tests_properties(cli_tests PROPERTIES ENVIRONMENT "FREERAR=$<TARGET_FILE:freerar>")
endif()

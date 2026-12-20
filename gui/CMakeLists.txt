# FreeRAR GUI — Qt 6 / QML desktop shell (CMake)
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.16)
project(freerar-gui VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

option(FREERAR_BUILD_SMOKE "Build the offscreen GUI smoke test / screenshot harness" OFF)

find_package(Qt6 6.8 REQUIRED COMPONENTS Quick QuickControls2 Gui Widgets)

set(FREERAR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
if(WIN32)
    set(_ffi_name "freerar_ffi.dll")
elseif(APPLE)
    set(_ffi_name "libfreerar_ffi.dylib")
else()
    set(_ffi_name "libfreerar_ffi.so")
endif()
set(FREERAR_FFI_LIB "${FREERAR_ROOT}/target/release/${_ffi_name}" CACHE FILEPATH "Path to the Rust FFI library")

# Build the Rust FFI library with cargo (release profile).
add_custom_command(
    OUTPUT "${FREERAR_FFI_LIB}"
    COMMAND cargo build --release -p freerar-ffi
    WORKING_DIRECTORY "${FREERAR_ROOT}"
    COMMENT "Building freerar-ffi (cargo, release)"
    VERBATIM
)
add_custom_target(freerar_ffi_build DEPENDS "${FREERAR_FFI_LIB}")

set(GUI_LIB_SOURCES
    src/core_bridge.cpp
    src/core_bridge.h
    src/archive_controller.cpp
    src/archive_controller.h
    src/entries_model.cpp
    src/entries_model.h
    src/theme.cpp
    src/theme.h
)

if(WIN32)
    if(MSVC)
        set(FREERAR_FFI_LINK_LIB "${FREERAR_ROOT}/target/release/freerar_ffi.dll.lib")
    else()
        # MinGW-w64 GCC and LLVM-mingw/Clang (MSYS2 CLANG64/CLANGARM64) both
        # emit a GNU-style import library alongside the DLL.
        set(FREERAR_FFI_LINK_LIB "${FREERAR_ROOT}/target/release/libfreerar_ffi.dll.a")
    endif()
else()
    set(FREERAR_FFI_LINK_LIB "${FREERAR_FFI_LIB}")
endif()

add_library(freerar_gui_lib STATIC ${GUI_LIB_SOURCES})
target_include_directories(freerar_gui_lib PUBLIC src)
add_dependencies(freerar_gui_lib freerar_ffi_build)
target_link_libraries(freerar_gui_lib PUBLIC Qt6::Quick Qt6::QuickControls2 Qt6::Gui Qt6::Widgets "${FREERAR_FFI_LINK_LIB}")

qt_add_resources(freerar_gui_lib "qml"
    PREFIX "/"
    BASE qml
    FILES
        qml/Main.qml
        qml/ExtractDialog.qml
        qml/CreateDialog.qml
        qml/SettingsDialog.qml
        qml/PasswordDialog.qml
        qml/PreviewDialog.qml
        qml/components/InputField.qml
        qml/components/Combo.qml
        qml/components/RoundCheck.qml
        qml/components/AppButton.qml
        qml/components/AppMenu.qml
        qml/FileBrowserDialog.qml
)

add_executable(freerar-gui src/main.cpp)
target_link_libraries(freerar-gui PRIVATE freerar_gui_lib)

if(FREERAR_BUILD_SMOKE)
    add_executable(freerar-gui-smoke "${FREERAR_ROOT}/tests/gui_smoke.cpp")
    target_link_libraries(freerar-gui-smoke PRIVATE freerar_gui_lib)
    add_custom_command(TARGET freerar-gui-smoke POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FREERAR_FFI_LIB}" "$<TARGET_FILE_DIR:freerar-gui-smoke>")
    if(APPLE)
        set_target_properties(freerar-gui-smoke PROPERTIES BUILD_RPATH "@executable_path")
    elseif(UNIX)
        set_target_properties(freerar-gui-smoke PROPERTIES BUILD_RPATH "$ORIGIN")
    endif()
endif()

if(APPLE)
    set_target_properties(freerar-gui PROPERTIES BUILD_RPATH "@executable_path" INSTALL_RPATH "@executable_path/../lib")
elseif(UNIX)
    # $ORIGIN works for the build tree and for a flat release bundle; ../lib
    # makes `make install` (bin/freerar-gui + lib/libfreerar_ffi.so) work.
    set_target_properties(freerar-gui PROPERTIES BUILD_RPATH "$ORIGIN;$ORIGIN/../lib" INSTALL_RPATH "$ORIGIN/../lib")
endif()

add_custom_command(TARGET freerar-gui POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FREERAR_FFI_LIB}" "$<TARGET_FILE_DIR:freerar-gui>"
    COMMENT "Copying FFI library next to freerar-gui"
)

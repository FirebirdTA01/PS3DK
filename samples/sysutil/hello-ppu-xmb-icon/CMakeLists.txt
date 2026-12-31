# hello-ppu-xmb-icon: a package with an animated icon (ICON1.PAM).
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build
# Produces:  build/hello-ppu-xmb-icon{.self,.fake.self,.pkg,.gnpdrm.pkg}

cmake_minimum_required(VERSION 3.20)
project(hello-ppu-xmb-icon C)

include(ps3-self)

# Reuse the double-buffered display from the controller sample.
set(_display "${CMAKE_CURRENT_SOURCE_DIR}/../../input/ds3-bench/source")
add_executable(hello-ppu-xmb-icon source/main.c "${_display}/display.c")
target_include_directories(hello-ppu-xmb-icon PRIVATE "${_display}" ../../gcm/common)
target_compile_features(hello-ppu-xmb-icon PRIVATE c_std_11)
target_link_libraries(hello-ppu-xmb-icon PRIVATE dbgfont gcm_cmd gcm_sys io sysutil_stub sysutil rt lv2 m)

ps3_add_self(hello-ppu-xmb-icon)
get_target_property(_out hello-ppu-xmb-icon PS3_SELF_OUTPUT_DIRECTORY)

# --- the animated icon ------------------------------------------------------
# The video is finished H.264 (media/make_icon.py makes it); pamftool puts it
# into a PAMF.
find_program(PS3_TOOL_pamftool
    NAMES pamftool
    PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
          "${CMAKE_CURRENT_LIST_DIR}/../../../tools/target/release"
          "${CMAKE_CURRENT_LIST_DIR}/../../../tools/target/debug"
    NO_DEFAULT_PATH)
if(NOT PS3_TOOL_pamftool)
    message(FATAL_ERROR "pamftool not found in ${PS3DEV}/bin or ${PS3DK}/bin. "
        "It needs the 'create' command, which came after SDK v0.39.0; or build it with "
        "'cargo build --release -p pamftool' in tools/.")
endif()

# Everything in PKGFILES goes to the root of the package, beside PARAM.SFO.
set(_pkg_files "${_out}/pkg_files")
file(MAKE_DIRECTORY "${_pkg_files}")
add_custom_command(
    OUTPUT "${_pkg_files}/ICON1.PAM"
    COMMAND "${PS3_TOOL_pamftool}" create --force --mux-rate 30000
            --video "${CMAKE_CURRENT_SOURCE_DIR}/media/icon.h264" "${_pkg_files}/ICON1.PAM"
    DEPENDS media/icon.h264 "${PS3_TOOL_pamftool}"
    COMMENT "pamftool: ICON1.PAM"
    VERBATIM)

ps3_add_pkg(hello-ppu-xmb-icon
    TITLE     "Animated XMB icon"
    ICON      "${CMAKE_CURRENT_SOURCE_DIR}/media/ICON0.PNG"
    APPID     "SYUT00041"
    CONTENTID "UP0001-SYUT00041_00-PS3DKSAMPLES0000"
    PKGFILES  "${_pkg_files}")

# The package is made again when the animation changes.
add_custom_command(OUTPUT "${_out}/hello-ppu-xmb-icon.pkg" APPEND
    DEPENDS "${_pkg_files}/ICON1.PAM")

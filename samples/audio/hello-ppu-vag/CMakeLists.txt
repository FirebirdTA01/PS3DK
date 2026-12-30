# hello-ppu-vag: VAG files made by vagconv, decoded on the PPU and played.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build
# Produces:  build/hello-ppu-vag{.self,.fake.self,.pkg,.gnpdrm.pkg}
#            build/tune-{once,loop}.{vag,wav}, which the program reads

cmake_minimum_required(VERSION 3.20)
project(hello-ppu-vag C)

include(ps3-self)

add_executable(hello-ppu-vag source/main.c source/check.c ../common/vag.c)
target_include_directories(hello-ppu-vag PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_compile_features(hello-ppu-vag PRIVATE c_std_11)
target_link_libraries(hello-ppu-vag PRIVATE audio_stub fs_stub sysutil rt lv2)

ps3_add_self(hello-ppu-vag)
get_target_property(_out hello-ppu-vag PS3_SELF_OUTPUT_DIRECTORY)

# --- the sounds -------------------------------------------------------------
# One WAV and two project files: without and with the loop that the WAV stores.
ps3_add_vag(assets/tune-once.vagproj OUT_DIR "${_out}" OUTPUT_VARIABLE _once)
ps3_add_vag(assets/tune-loop.vagproj OUT_DIR "${_out}" OUTPUT_VARIABLE _loop)
set(_sounds ${_once} ${_loop})

# What vagconv itself decodes; the program compares its samples with it.
foreach(_vag IN LISTS _once _loop)
    string(REGEX REPLACE "\\.vag$" ".wav" _wav "${_vag}")
    add_custom_command(
        OUTPUT "${_wav}"
        COMMAND "${PS3_TOOL_vagconv}" decode "${_vag}" "${_wav}"
        DEPENDS "${_vag}" "${PS3_TOOL_vagconv}"
        COMMENT "vagconv decode: ${_wav}"
        VERBATIM)
    list(APPEND _sounds "${_wav}")
endforeach()
add_custom_target(hello-ppu-vag_sounds ALL DEPENDS ${_sounds})

# --- the package ------------------------------------------------------------
# The same files beside EBOOT.BIN.
set(_pkg_files "${CMAKE_CURRENT_BINARY_DIR}/pkg_files")
file(MAKE_DIRECTORY "${_pkg_files}/USRDIR")
ps3_add_pkg(hello-ppu-vag
    TITLE     "VAG playback"
    CONTENTID "UP0001-AUDV00001_00-PS3DKSAMPLES0000"
    PKGFILES  "${_pkg_files}")
set(_packed "")
foreach(_sound IN LISTS _sounds)
    get_filename_component(_name "${_sound}" NAME)
    add_custom_command(
        OUTPUT "${_pkg_files}/USRDIR/${_name}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${_sound}" "${_pkg_files}/USRDIR/${_name}"
        DEPENDS "${_sound}"
        VERBATIM)
    list(APPEND _packed "${_pkg_files}/USRDIR/${_name}")
endforeach()
# The package is made again when a sound changes.
add_custom_command(OUTPUT "${_out}/hello-ppu-vag.pkg" APPEND DEPENDS ${_packed})
# Both targets need the sounds: one of them makes them, not both at once.
add_dependencies(hello-ppu-vag_pkg hello-ppu-vag_sounds)

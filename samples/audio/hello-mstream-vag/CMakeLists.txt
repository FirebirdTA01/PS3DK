# hello-mstream-vag: VAG sounds in libmstream, up to 30 at once, with loops and an echo.
#
# Build:
#   cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build
# Produces:  build/hello-mstream-vag{.self,.fake.self,.pkg,.gnpdrm.pkg}
#            build/{pad,pluck,bass}.vag, which the program reads
cmake_minimum_required(VERSION 3.20)
project(hello-mstream-vag C ASM)
include(ps3-self)

# MSTREAM_SPURS mixes in a task of the program's own SPURS instance, not in an SPU thread;
# MSTREAM_LIBRARY is the archive that fits.
include("${CMAKE_CURRENT_SOURCE_DIR}/../common/mstream.cmake")

set(_common "${CMAKE_CURRENT_SOURCE_DIR}/../common")
add_executable(hello-mstream-vag source/main.c source/scene.c source/check.c ../common/vag.c)
target_include_directories(hello-mstream-vag PRIVATE "${_common}")
target_compile_options(hello-mstream-vag PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(hello-mstream-vag PRIVATE ${MSTREAM_LIBRARY} audio fs_stub sysutil m rt lv2)
if(MSTREAM_SPURS)
    target_compile_definitions(hello-mstream-vag PRIVATE MSTREAM_SPURS)
    target_link_libraries(hello-mstream-vag PRIVATE spurs_stub)
endif()

# The effect: a small SPU program without start-up code (cell/mstream_effect.h).
ps3_add_spu_image(hello-mstream-vag
    NAME    echo
    SOURCES spu/echo.c
    CFLAGS  -O2 -Wextra -Werror "-I${CMAKE_CURRENT_SOURCE_DIR}/source"
    NOSTARTFILES
    LDFLAGS -nostdlib "-Wl,-entry=DSPPlugInSetup")

ps3_add_self(hello-mstream-vag)
get_target_property(_out hello-mstream-vag PS3_SELF_OUTPUT_DIRECTORY)

# --- the sounds: those of hello-spu-vag -------------------------------------
set(_sounds "")
foreach(_name pad pluck bass)
    ps3_add_vag("${CMAKE_CURRENT_SOURCE_DIR}/../hello-spu-vag/assets/${_name}.vagproj" OUT_DIR "${_out}" OUTPUT_VARIABLE _vag)
    list(APPEND _sounds "${_vag}")
endforeach()
add_custom_target(hello-mstream-vag_sounds ALL DEPENDS ${_sounds})

# --- the package: the same files beside EBOOT.BIN ---------------------------
set(_pkg_files "${CMAKE_CURRENT_BINARY_DIR}/pkg_files")
file(MAKE_DIRECTORY "${_pkg_files}/USRDIR")
ps3_add_pkg(hello-mstream-vag
    TITLE     "VAG streams in libmstream"
    CONTENTID "UP0001-AUDV00003_00-PS3DKSAMPLES0000"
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
add_custom_command(OUTPUT "${_out}/hello-mstream-vag.pkg" APPEND DEPENDS ${_packed})
# Both targets need the sounds: one of them makes them, not both at once.
add_dependencies(hello-mstream-vag_pkg hello-mstream-vag_sounds)

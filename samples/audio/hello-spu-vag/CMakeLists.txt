# hello-spu-vag: up to 64 VAG voices, decoded and mixed by one SPU thread.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build
# Produces:  build/hello-spu-vag{.self,.fake.self,.pkg,.gnpdrm.pkg}
#            build/{pad,pluck,bass}.{vag,wav}, which the program reads

cmake_minimum_required(VERSION 3.20)
project(hello-spu-vag C ASM)

include(ps3-self)

set(_common "${CMAKE_CURRENT_SOURCE_DIR}/../common")
add_executable(hello-spu-vag source/main.c source/mixer.c source/scene.c source/check.c
    source/mix.c source/memory_source.c ../common/vag.c)
target_include_directories(hello-spu-vag PRIVATE "${_common}")
target_compile_features(hello-spu-vag PRIVATE c_std_11)
target_compile_options(hello-spu-vag PRIVATE -O2)
target_link_libraries(hello-spu-vag PRIVATE audio_stub fs_stub sysutil rt lv2)

# The mixer and the decoder are the same files on both processors.
ps3_add_spu_image(hello-spu-vag
    NAME    mix_worker
    SOURCES spu/worker.c source/mix.c "${_common}/vag.c"
    CFLAGS  -O2 -std=gnu11 "-I${CMAKE_CURRENT_SOURCE_DIR}/source" "-I${_common}"
    LIBS    sputhread)
# ps3_add_spu_image watches the sources only.  A changed header has to reach
# both programs, or they no longer agree on an order.
foreach(_object worker mix vag)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/spu/mix_worker/${_object}.c.o" APPEND
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/source/mix.h" "${CMAKE_CURRENT_SOURCE_DIR}/source/worker.h"
                "${_common}/vag.h")
endforeach()

ps3_add_self(hello-spu-vag)
get_target_property(_out hello-spu-vag PS3_SELF_OUTPUT_DIRECTORY)

# --- the sounds -------------------------------------------------------------
# Each VAG, and what vagconv itself decodes: the program compares with it.
set(_sounds "")
foreach(_name pad pluck bass)
    ps3_add_vag(assets/${_name}.vagproj OUT_DIR "${_out}" OUTPUT_VARIABLE _vag)
    add_custom_command(
        OUTPUT "${_out}/${_name}.wav"
        COMMAND "${PS3_TOOL_vagconv}" decode "${_vag}" "${_out}/${_name}.wav"
        DEPENDS "${_vag}" "${PS3_TOOL_vagconv}"
        COMMENT "vagconv decode: ${_name}.wav"
        VERBATIM)
    list(APPEND _sounds "${_vag}" "${_out}/${_name}.wav")
endforeach()
add_custom_target(hello-spu-vag_sounds ALL DEPENDS ${_sounds})

# --- the package ------------------------------------------------------------
# The same files beside EBOOT.BIN.
set(_pkg_files "${CMAKE_CURRENT_BINARY_DIR}/pkg_files")
file(MAKE_DIRECTORY "${_pkg_files}/USRDIR")
ps3_add_pkg(hello-spu-vag
    TITLE     "VAG voices on the SPU"
    CONTENTID "UP0001-AUDV00002_00-PS3DKSAMPLES0000"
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
add_custom_command(OUTPUT "${_out}/hello-spu-vag.pkg" APPEND DEPENDS ${_packed})
# Both targets need the sounds: one of them makes them, not both at once.
add_dependencies(hello-spu-vag_pkg hello-spu-vag_sounds)

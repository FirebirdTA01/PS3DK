cmake_minimum_required(VERSION 3.20)
project(spu_sync_interop_regression C ASM)
option(PS3TC_REGRESSION_HOST_STUB "Host cannot run SPU code" OFF)
if(PS3TC_REGRESSION_HOST_STUB)
    return()
endif()
include(ps3-self)

# Each row is a PPU harness (ppu/<row>.c) embedding one SPU program
# (spu/<row>.c).  The PPU side uses the firmware cellSync through the stub;
# the SPU side uses libsync.a on the same object.
#   sync-barrier   one barrier, PPU + SPU, two rounds
#   sync-queue     one depth-3 queue, PPU + SPU, across a ring wrap
set(SPU_SYNC_ROWS
    "sync-barrier:barrier:barrier"
    "sync-queue:queue:queue")

foreach(row ${SPU_SYNC_ROWS})
    string(REPLACE ":" ";" parts "${row}")
    list(GET parts 0 target)
    list(GET parts 1 source)
    list(GET parts 2 image)
    add_executable(${target} ppu/${source}.c)
    target_compile_features(${target} PRIVATE c_std_11)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror=implicit-function-declaration)
    target_link_libraries(${target} PRIVATE sync_stub sysmodule_stub lv2)
    ps3_add_spu_image(${target}
        NAME ${image}
        SOURCES spu/${source}.c
        CFLAGS -O2 -Wall -Wextra -Werror
        LIBS sync dma atomic)
    ps3_add_self(${target})
endforeach()

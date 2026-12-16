# software-cache - SPU code that uses PPU data structures through
# <cell/swcache.h>: Pointer, PatchObject, Variable, virtual functions, and the
# cache underneath.  The SPU checks what it reads; the PPU checks every byte
# that the SPU wrote and that the bytes beside the objects did not change.

cmake_minimum_required(VERSION 3.20)
project(software-cache C CXX ASM)

include(ps3-self)

add_executable(software-cache source/main.cpp)
target_include_directories(software-cache PRIVATE common)
target_link_libraries(software-cache PRIVATE rt lv2 m)

# The tables of virtual functions hold addresses, so no -fpic.
ps3_add_spu_image(software-cache
    NAME software_cache_spu
    SOURCES spu/source/main.cpp
    LIBS sputhread
    CFLAGS -O2 -fno-pic -Wno-pmf-conversions -I${CMAKE_CURRENT_SOURCE_DIR}/common)

ps3_add_self(software-cache)

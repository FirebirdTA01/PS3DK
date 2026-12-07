# hello-spu-sheap-internals -- console-safe SPU + PPU sample for the 13
# low-level libsheap.a internal entry points (<cell/sheap/sheap_internal.h>).
#
# Runs one SPU thread against PPU-allocated 128-byte-aligned main memory and
# SPU local storage, exercising:
#   - cellNodeStateTreeSize / Initialize / AllocateFromLeft / Free /
#     QueryMax / QueryFree
#   - mfc_memset / _cellSheapMemset
#   - _cellSheapInitialize (plain and keyed)
#   - _cellKeySheapNewObject / FinalizeNew / DeleteObject / FinalizeDelete
#
# Prints SHEAP_INT_OK checks=<N> on pass or SHEAP_INT_FAIL on failure.

cmake_minimum_required(VERSION 3.20)
project(hello-spu-sheap-internals C ASM)

include(ps3-self)

add_executable(hello-spu-sheap-internals source/main.c)
target_compile_features(hello-spu-sheap-internals PRIVATE c_std_11)
target_include_directories(hello-spu-sheap-internals PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

target_link_libraries(hello-spu-sheap-internals PRIVATE
    rt lv2 m
)

ps3_add_spu_image(hello-spu-sheap-internals
    NAME hello_spu_sheap_internals
    SOURCES spu/source/main.c
    CFLAGS "-I${CMAKE_CURRENT_SOURCE_DIR}"
    LIBS sheap sync dma atomic sputhread)

ps3_add_self(hello-spu-sheap-internals)

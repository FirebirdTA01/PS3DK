# hello-spu2vmx-check - verify GCC's C++ PPU <spu2vmx.h> emulations against
# real SPU <spu_intrinsics.h> across 18 computable intrinsics (including the
# double-precision FMA family: spu_madd, spu_msub, spu_nmadd, spu_nmsub).
#
# Both the PPU (via <spu2vmx.h>) and an SPU thread (via <spu_intrinsics.h>)
# execute the same check kernel over identical edge-case and pseudo-random
# vectors.  The PPU side is built with -O0 (strictest setting: prevents
# implicit FMA contraction from masking double-rounding bugs in si2vmx.h).
# The PPU compares every output lane and prints SPU2VMX_OK, or
# SPU2VMX_FAIL <name> <lane> on any mismatch.
cmake_minimum_required(VERSION 3.20)
project(hello-spu2vmx-check C CXX ASM)

include(ps3-self)

add_executable(hello-spu2vmx-check source/main.cpp)
target_compile_features(hello-spu2vmx-check PRIVATE cxx_std_17)
target_compile_options(hello-spu2vmx-check PRIVATE -maltivec -O0)
target_include_directories(hello-spu2vmx-check PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../gcm/hello-ppu-gcm-fp16-helpers/source
)

target_link_libraries(hello-spu2vmx-check PRIVATE
    rt lv2 m
)

ps3_add_spu_image(hello-spu2vmx-check
    NAME hello_spu2vmx_check
    SOURCES spu/source/main.cpp
    CFLAGS -I${CMAKE_CURRENT_SOURCE_DIR}/source
    LIBS sputhread)

ps3_add_self(hello-spu2vmx-check)

# hello-ppu-gcm-fp16-helpers - cellGcmGetFloatToHalf, cellGcmGetHalfToFloat and
# cellGcmSwap16Float32 checked on the PPU and on an SPU, results compared.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-gcm-fp16-helpers C ASM)
include(ps3-self)
add_executable(hello-ppu-gcm-fp16-helpers source/main.c)
target_include_directories(hello-ppu-gcm-fp16-helpers PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source)
target_compile_features(hello-ppu-gcm-fp16-helpers PRIVATE c_std_11)
target_compile_options(hello-ppu-gcm-fp16-helpers PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(hello-ppu-gcm-fp16-helpers PRIVATE c_stub rt lv2)
ps3_add_spu_image(hello-ppu-gcm-fp16-helpers
    NAME fp16_spu
    SOURCES spu/main.c
    CFLAGS -O2 -Wall -Wextra -Werror
    LIBS sputhread)
ps3_add_self(hello-ppu-gcm-fp16-helpers OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

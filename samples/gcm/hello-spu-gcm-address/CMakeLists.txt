# hello-spu-gcm-address - the SPU GCM address helpers of <cell/gcm_spu.h>
# (label, notify and report addresses, address to offset, DMA parameters)
# checked against the PPU's cellGcm* answers.
cmake_minimum_required(VERSION 3.20)
project(hello-spu-gcm-address C ASM)
include(ps3-self)
add_executable(hello-spu-gcm-address source/main.c)
target_include_directories(hello-spu-gcm-address PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source
    ${CMAKE_CURRENT_SOURCE_DIR}/../hello-ppu-gcm-fp16-helpers/source)   # spu_finish.h
target_compile_features(hello-spu-gcm-address PRIVATE c_std_11)
target_compile_options(hello-spu-gcm-address PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(hello-spu-gcm-address PRIVATE rsx gcm_cmd gcm_sys sysutil rt lv2)
ps3_add_spu_image(hello-spu-gcm-address
    NAME spu
    SOURCES spu/main.c
    CFLAGS -O2 -Wall -Wextra -Werror
    LIBS gcm_spu)
ps3_add_self(hello-spu-gcm-address OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

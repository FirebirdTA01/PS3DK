# spu-codegen-workload — SPU kernels timed with the SPU decrementer, for
# console A/B runs of SPU compiler and library changes.  The PPU prints one
# SPU_WORKLOAD line per kernel (best of 5 runs, ticks of the 79.8 MHz
# timebase) with a checksum, and the SPU program's .text size.
cmake_minimum_required(VERSION 3.20)
project(spu-codegen-workload C ASM)

include(ps3-self)

add_executable(spu-codegen-workload source/main.c)
target_compile_features(spu-codegen-workload PRIVATE c_std_11)
target_link_libraries(spu-codegen-workload PRIVATE rt lv2)

ps3_add_spu_image(spu-codegen-workload
    NAME spu_codegen_workload
    SOURCES spu/source/main.c
    LIBS sputhread)

ps3_add_self(spu-codegen-workload)

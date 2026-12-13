# hello-spu-codegen-bench - SPU code-generation microbenchmarks.
#
# Eleven kernels in plain C (spu/source/kernels.c) run on one SPU thread:
# copy_words, state_machine, crc32, sort, ray_box, particles, lz_decode,
# mat4_transform, record_gather, entity_flags and bulk_copy.  Each is timed with the SPU decrementer (best of five)
# and self-checked by checksum.  Build the sample with two compilers to
# compare SPU code generation: the ticks column is the speed, the SPU
# image's .text is the size.
cmake_minimum_required(VERSION 3.20)
project(hello-spu-codegen-bench C ASM)

include(ps3-self)

# Optimisation level of the SPU kernels; set -DSPU_CGBENCH_OPT=-Os to compare
# size-optimised code.
set(SPU_CGBENCH_OPT "-O2" CACHE STRING "SPU optimisation flag for the kernels")

add_executable(hello-spu-codegen-bench source/main.c)
target_compile_features(hello-spu-codegen-bench PRIVATE c_std_11)
target_include_directories(hello-spu-codegen-bench PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/source)

target_link_libraries(hello-spu-codegen-bench PRIVATE
    rt lv2 m
)

ps3_add_spu_image(hello-spu-codegen-bench
    NAME hello_spu_codegen_bench
    SOURCES spu/source/main.c spu/source/kernels.c
    CFLAGS ${SPU_CGBENCH_OPT} -ffp-contract=off -I${CMAKE_CURRENT_SOURCE_DIR}/source
    LIBS sputhread)

ps3_add_self(hello-spu-codegen-bench)

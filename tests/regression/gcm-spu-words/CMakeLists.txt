cmake_minimum_required(VERSION 3.20)
project(gcm_spu_words_regression C ASM)
option(PS3TC_REGRESSION_HOST_STUB "Host cannot run SPU code" OFF)
if(PS3TC_REGRESSION_HOST_STUB)
    return()
endif()
include(ps3-self)
# GPU-free equivalence of the SPU GCM writers (<cell/gcm_spu.h>, libgcm_spu.a)
# with the PPU ones.  The ILP32 and LP64 harnesses embed SPU images built from
# the same sources and flags (each run prints the image hash: they must
# match); the mutant self's SPU image changes one word, and its harness must
# report the difference.
set(_spu_flags -O2 -Wall -Wextra -Werror)
foreach(variant ilp32 lp64 mutant)
    set(target gcm-spu-words-${variant})
    add_executable(${target} main.c)
    target_compile_features(${target} PRIVATE c_std_11)
    target_compile_options(${target} PRIVATE -O2 -Wall -Wextra -Werror)
    target_compile_definitions(${target} PRIVATE
        GSW_SPU_HEADER="spu_${variant}_bin.h"
        GSW_SPU_IMAGE=spu_${variant}_bin
        GSW_SPU_IMAGE_SIZE=spu_${variant}_bin_size)
    target_link_libraries(${target} PRIVATE gcm_cmd gcm_sys rt lv2)
    set(_extra)
    if(variant STREQUAL "lp64")
        target_compile_options(${target} PRIVATE -mlp64)
        target_link_options(${target} PRIVATE -mlp64)
    elseif(variant STREQUAL "mutant")
        target_compile_definitions(${target} PRIVATE GSW_MUTANT)
        set(_extra -DGSW_MUTANT)
    endif()
    ps3_add_spu_image(${target}
        NAME spu_${variant}
        SOURCES spu/main.c
        CFLAGS ${_spu_flags} ${_extra}
        LIBS gcm_spu)
    ps3_add_self(${target})
endforeach()

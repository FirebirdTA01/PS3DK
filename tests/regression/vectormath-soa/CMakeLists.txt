cmake_minimum_required(VERSION 3.20)
project(vectormath_soa_regression C CXX ASM)
option(PS3TC_REGRESSION_HOST_STUB "Host cannot run PPU/SPU vector code" OFF)
if(PS3TC_REGRESSION_HOST_STUB)
    return()
endif()
include(ps3-self)
# The C (AoS, AoS _v, SoA, SoA _v) and C++ (AoS + SoA) vector math checks,
# run on the PPU in both data models and, from the same sources, in one SPU
# program per harness.
foreach(abi ilp32 lp64)
    set(target vectormath-soa-${abi})
    add_executable(${target} main.c c_checks.c cxx_checks.cpp)
    target_compile_features(${target} PRIVATE c_std_11 cxx_std_17)
    target_compile_options(${target} PRIVATE -O2 -Wall -Wextra -Werror)
    target_compile_definitions(${target} PRIVATE
        VM_SPU_HEADER="spu_${abi}_bin.h" VM_SPU_IMAGE=spu_${abi}_bin)
    target_link_libraries(${target} PRIVATE lv2 m)
    if(abi STREQUAL "lp64")
        target_compile_options(${target} PRIVATE -mlp64)
        target_link_options(${target} PRIVATE -mlp64)
    endif()
    ps3_add_spu_image(${target}
        NAME spu_${abi}
        SOURCES spu/main.c c_checks.c cxx_checks.cpp
        CFLAGS -O2 -Wall -Wextra -Werror
        LIBS m)
    ps3_add_self(${target})
endforeach()

cmake_minimum_required(VERSION 3.20)
project(spu_mem_patterns_regression C ASM)
option(PS3TC_REGRESSION_HOST_STUB "Host cannot run SPU code" OFF)
if(PS3TC_REGRESSION_HOST_STUB)
    return()
endif()
include(ps3-self)
add_executable(spu-mem-patterns main.c)
target_compile_features(spu-mem-patterns PRIVATE c_std_11)
target_compile_options(spu-mem-patterns PRIVATE -Wall -Wextra -Werror=implicit-function-declaration)
target_link_libraries(spu-mem-patterns PRIVATE lv2)
# The harness (spu/main.c) is built with the pass off; spu/loops_off.c and
# spu/loops_on.c force it off and on with #pragma GCC optimize, so one image
# holds both arms, linked against the same libraries.  The map records which
# archive member provides memcpy, memmove and memset.
ps3_add_spu_image(spu-mem-patterns
    NAME spu
    SOURCES spu/main.c spu/loops_off.c spu/loops_on.c
    CFLAGS -O2 -fno-tree-loop-distribute-patterns -Wall -Wextra -Werror
    LDFLAGS -Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/spu-mem-patterns-spu.map)
ps3_add_self(spu-mem-patterns)

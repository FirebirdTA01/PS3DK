cmake_minimum_required(VERSION 3.20)
project(spu_o3_loops_regression C ASM)
option(PS3TC_REGRESSION_HOST_STUB "Host cannot run SPU code" OFF)
if(PS3TC_REGRESSION_HOST_STUB)
    return()
endif()
include(ps3-self)
add_executable(spu-o3-loops main.c)
target_compile_options(spu-o3-loops PRIVATE -Wall -Wextra -Werror)
target_link_libraries(spu-o3-loops PRIVATE lv2)
ps3_add_spu_image(spu-o3-loops
    NAME spu
    SOURCES spu/main.c
    CFLAGS -O3 -Wall -Wextra -Werror -fno-pic)
ps3_add_self(spu-o3-loops)

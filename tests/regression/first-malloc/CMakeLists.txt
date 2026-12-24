cmake_minimum_required(VERSION 3.20)
project(first_malloc_regression C ASM)
option(PS3TC_REGRESSION_HOST_STUB "Host cannot run SPU code" OFF)
if(PS3TC_REGRESSION_HOST_STUB)
    return()
endif()
include(ps3-self)
# ILP32 only: LP64 has an alignment of two size words, which cannot fail.
add_executable(first-malloc main.c)
target_compile_features(first-malloc PRIVATE c_std_11)
target_compile_options(first-malloc PRIVATE -Wall -Wextra -Werror=implicit-function-declaration)
target_link_libraries(first-malloc PRIVATE lv2)
ps3_add_spu_image(first-malloc
    NAME spu
    SOURCES spu/main.c
    CFLAGS -O2 -Wall -Wextra -Werror)
ps3_add_self(first-malloc)

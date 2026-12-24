cmake_minimum_required(VERSION 3.20)
project(spu_main_return_regression C CXX ASM)
option(PS3TC_REGRESSION_HOST_STUB "Host cannot run SPU code" OFF)
if(PS3TC_REGRESSION_HOST_STUB)
    return()
endif()
include(ps3-self)
add_executable(spu-main-return main.c)
target_compile_features(spu-main-return PRIVATE c_std_11)
target_compile_options(spu-main-return PRIVATE -Wall -Wextra -Werror=implicit-function-declaration)
target_link_libraries(spu-main-return PRIVATE lv2)
ps3_add_spu_image(spu-main-return
    NAME spu
    SOURCES spu/main.cpp
    CFLAGS -O2 -Wall -Wextra -Werror -fno-pic)
ps3_add_self(spu-main-return)

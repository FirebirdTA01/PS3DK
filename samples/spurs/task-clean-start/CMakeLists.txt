# task-clean-start - a SPURS task starts with a .bss of zeros and can print.
#
# One SPU runs the same task three times.  Each run counts the bytes of its
# .bss that are not zero, prints a line, and fills the .bss for the next run.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(task-clean-start CXX ASM)

include(ps3-self)

add_executable(task-clean-start source/main.cpp)
target_compile_features(task-clean-start PRIVATE cxx_std_17)

target_link_libraries(task-clean-start PRIVATE
    spurs_stub c_stub sysmodule_stub sysutil rt lv2 m
)

ps3_add_spu_image(task-clean-start
    NAME clean_task
    SOURCES spu/source/clean_task.c
    CFLAGS -O2 -Wall -Wextra -Wno-cpp
    NOSTARTFILES
    LDSCRIPT ${PS3DK}/spu/ldscripts/spurs_task.ld
    LIBS spurs_task sputhread)

ps3_add_self(task-clean-start)

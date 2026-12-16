# task-plain-link - a SPURS task linked as an ordinary program at 0x3000.
#
# The task has the entry cellSpursMain and uses neither the task linker script
# nor -mspurs-task: -Ttext 0x3000 and -lspurs are enough.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(task-plain-link CXX ASM)

include(ps3-self)

add_executable(task-plain-link source/main.cpp)
target_compile_features(task-plain-link PRIVATE cxx_std_17)
target_link_libraries(task-plain-link PRIVATE spurs_stub c_stub sysutil rt lv2)

ps3_add_spu_image(task-plain-link
    NAME plain_task
    SOURCES spu/plain_task.cpp
    CFLAGS -O2 -Wall -Wextra -fno-pic
    LDFLAGS -Ttext 0x3000
    LIBS spurs)

ps3_add_self(task-plain-link)

# hello-deci3-fsw - CMake build.
#
# Exercises <sys/deci3.h> (syscalls 880-884) and <sys/fsw.h> (syscalls 633-634)
# safely on retail, devkit, and emulator targets.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(hello-deci3-fsw C)

include(ps3-self)

add_executable(hello-deci3-fsw source/main.c)
target_compile_features(hello-deci3-fsw PRIVATE c_std_11)

target_link_libraries(hello-deci3-fsw PRIVATE rt lv2)

ps3_add_self(hello-deci3-fsw)

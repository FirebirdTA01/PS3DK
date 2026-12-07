# hello-lv2-internal-2 - CMake build.
#
# Runs only the console-safe Batch 2 internal LV2 syscall checks
# (invalid-handle negative checks for sys_io_buffer_allocate and
# sys_io_buffer_free).
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(hello-lv2-internal-2 C)

include(ps3-self)

add_executable(hello-lv2-internal-2 source/main.c)
target_compile_features(hello-lv2-internal-2 PRIVATE c_std_11)

target_link_libraries(hello-lv2-internal-2 PRIVATE rt lv2)

ps3_add_self(hello-lv2-internal-2)

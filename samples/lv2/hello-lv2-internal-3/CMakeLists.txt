# hello-lv2-internal-3 - CMake build.
#
# Runs only the console-safe Batch 3 internal LV2 syscall checks
# (invalid-handle negative checks for sys_rsx_memory_free,
# sys_rsx_context_free, and sys_rsx_context_attribute).
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(hello-lv2-internal-3 C)

include(ps3-self)

add_executable(hello-lv2-internal-3 source/main.c)
target_compile_features(hello-lv2-internal-3 PRIVATE c_std_11)

target_link_libraries(hello-lv2-internal-3 PRIVATE rt lv2)

ps3_add_self(hello-lv2-internal-3)

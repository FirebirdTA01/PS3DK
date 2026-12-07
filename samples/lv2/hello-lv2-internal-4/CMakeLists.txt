# hello-lv2-internal-4 - CMake build.
#
# Runs only the console-safe Batch 4 internal LV2 syscall checks
# (read-only storage queries with invalid device ID / count 0).
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(hello-lv2-internal-4 C)

include(ps3-self)

add_executable(hello-lv2-internal-4 source/main.c)
target_compile_features(hello-lv2-internal-4 PRIVATE c_std_11)

target_link_libraries(hello-lv2-internal-4 PRIVATE rt lv2)

ps3_add_self(hello-lv2-internal-4)

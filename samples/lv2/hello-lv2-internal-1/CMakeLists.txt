# hello-lv2-internal-1 - CMake build.
#
# Runs only the console-safe Batch 1 internal LV2 syscall checks
# (sys_process_get_sdk_version, sys_overlay_get_sdk_version with invalid ID,
# sys_event_port_connect_ipc with invalid port/keys).
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(hello-lv2-internal-1 C)

include(ps3-self)

add_executable(hello-lv2-internal-1 source/main.c)
target_compile_features(hello-lv2-internal-1 PRIVATE c_std_11)

target_link_libraries(hello-lv2-internal-1 PRIVATE rt lv2)

ps3_add_self(hello-lv2-internal-1)

# hello-ppu-gcm-debug-check - CMake build.
#
# The debug-checked GCM commands: built with CELL_GCM_DEBUG and linked
# against libgcm_cmddbg.a in place of libgcm_cmd.a (docs/gcm-debug.md).
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(hello-ppu-gcm-debug-check C)

include(ps3-self)

add_executable(hello-ppu-gcm-debug-check source/main.c)
target_compile_features(hello-ppu-gcm-debug-check PRIVATE c_std_11)
target_compile_definitions(hello-ppu-gcm-debug-check PRIVATE CELL_GCM_DEBUG)

# No rsx: librsx.a carries its own unchecked copies of the rsx-legacy
# emitters (and rsxMemalign); libgcm_cmddbg.a provides them, checked.
target_link_libraries(hello-ppu-gcm-debug-check PRIVATE
    gcm_cmddbg gcm_sys io sysutil rt lv2
)

ps3_add_self(hello-ppu-gcm-debug-check)

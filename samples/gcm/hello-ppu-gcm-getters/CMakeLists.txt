# hello-ppu-gcm-getters — CMake build.
#
# Calls the nine read-only cellGcm system getters declared in <cell/gcm.h>
# and prints their values on stdout.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build
# Produces:  build/hello-ppu-gcm-getters{,.stripped.elf,.self,.fake.self}

cmake_minimum_required(VERSION 3.20)
project(hello-ppu-gcm-getters C)

include(ps3-self)

add_executable(hello-ppu-gcm-getters source/main.c)
target_compile_features(hello-ppu-gcm-getters PRIVATE c_std_11)
target_compile_options(hello-ppu-gcm-getters PRIVATE -O2 -Wall -Wextra -Werror)

target_link_libraries(hello-ppu-gcm-getters PRIVATE
    rsx gcm_cmd gcm_sys sysutil rt lv2
)

ps3_add_self(hello-ppu-gcm-getters)

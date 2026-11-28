# hello-ppu-gcm-ring-stress — CMake build.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build
# Produces:  build/hello-ppu-gcm-ring-stress{,.stripped.elf,.self,.fake.self}

cmake_minimum_required(VERSION 3.20)
project(hello-ppu-gcm-ring-stress C)

include(ps3-self)

add_executable(hello-ppu-gcm-ring-stress source/main.c)
target_compile_features(hello-ppu-gcm-ring-stress PRIVATE c_std_11)

target_link_libraries(hello-ppu-gcm-ring-stress PRIVATE
    rsx gcm_cmd gcm_sys io sysutil rt lv2 
)

ps3_add_self(hello-ppu-gcm-ring-stress)

ps3_add_pkg(hello-ppu-gcm-ring-stress
    APPID     "GCMX00077"
    CONTENTID "UP0001-GCMX00077_00-PS3DKSAMPLES0000")

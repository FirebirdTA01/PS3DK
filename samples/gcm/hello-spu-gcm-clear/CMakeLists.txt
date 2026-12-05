# hello-spu-gcm-clear - GCM command lists built on the SPU (<cell/gcm_spu.h>,
# libgcm_spu.a), CALLed by the PPU each frame.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build
# Produces:  hello-spu-gcm-clear{,.self,.fake.self}

cmake_minimum_required(VERSION 3.20)
project(hello-spu-gcm-clear C ASM)

include(ps3-self)

add_executable(hello-spu-gcm-clear source/main.c)
target_compile_features(hello-spu-gcm-clear PRIVATE c_std_11)
target_compile_options(hello-spu-gcm-clear PRIVATE -Wall -Wextra)

target_link_libraries(hello-spu-gcm-clear PRIVATE
    rsx gcm_cmd gcm_sys io sysutil rt lv2
)

# The SPU program: the six clear lists, built with <cell/gcm_spu.h>.
ps3_add_spu_image(hello-spu-gcm-clear
    NAME spu
    SOURCES spu/main.c
    CFLAGS -O2 -Wall -Wextra -Werror
    LIBS gcm_spu)

ps3_add_self(hello-spu-gcm-clear)

ps3_add_pkg(hello-spu-gcm-clear
    APPID     "GCMX00025"
    CONTENTID "UP0001-GCMX00025_00-PS3DKSAMPLES0000")

# hello-spurs-hash - MD5 and SHA-1 SPURS Task2 digest verification sample.
#
# Runs single-task SPURS MD5 (libmd5SPURS.a) and SHA-1 (libsha1SPURS.a)
# across empty, short, boundary, and multi-chunk streamed inputs with both
# auto-allocated and caller-provided queue/event objects and multiple SPU DMA
# buffer sizes, comparing every digest bit-exact against PPU libmd5/libsha1.
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(hello-spurs-hash CXX)

include(ps3-self)

add_executable(hello-spurs-hash source/main.cpp)
target_compile_features(hello-spurs-hash PRIVATE cxx_std_17)
target_compile_options(hello-spurs-hash PRIVATE -O2 -Wall -Wextra)

target_link_libraries(hello-spurs-hash PRIVATE
    md5SPURS sha1SPURS md5 sha1 spurs_stub c_stub sysmodule_stub sysutil rt lv2 m
)

ps3_add_self(hello-spurs-hash)

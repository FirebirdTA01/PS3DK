# edge-zlib-queue - compress and decompress on the SPUs through libedgezlib.
#
# Build:
#   cmake -S . -B build -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(edge-zlib-queue CXX)

include(ps3-self)

add_executable(edge-zlib-queue source/main.cpp)
target_compile_features(edge-zlib-queue PRIVATE cxx_std_17)
target_compile_options(edge-zlib-queue PRIVATE -O2 -Wall -Wextra)

# libedgezlib.a carries the two SPURS tasks; it uses the SPURS and sync modules.
target_link_libraries(edge-zlib-queue PRIVATE
    edgezlib spurs_stub sync_stub c_stub sysmodule_stub sysutil rt lv2 m
)

ps3_add_self(edge-zlib-queue)

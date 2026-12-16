# edge-lz-queue - compress and decompress on the SPUs through libedgelzma and libedgelzo.
#
# Build:
#   cmake -S . -B build -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(edge-lz-queue CXX)

include(ps3-self)

add_executable(edge-lz-queue source/main.cpp)
target_compile_features(edge-lz-queue PRIVATE cxx_std_17)
target_compile_options(edge-lz-queue PRIVATE -O2 -Wall -Wextra)

# The two libraries carry their SPURS tasks; they use the SPURS and sync modules.
target_link_libraries(edge-lz-queue PRIVATE
    edgelzma edgelzo spurs_stub sync_stub c_stub sysmodule_stub sysutil rt lv2 m
)

ps3_add_self(edge-lz-queue)

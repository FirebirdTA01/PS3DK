# hello-spurs-hash - MD5 and SHA-1/224/256/384/512 SPURS Task2 verification sample.
#
# Links all six SPURS hash archives (lib{md5,sha1,sha224,sha256,sha384,sha512}SPURS.a)
# alongside the six PPU hash archives and verifies both the single-task API
# (CreateTask2/ProcessData/CheckStatus/EndTask2) and the concurrent streaming API
# (CreateStreamingTasks/ProcessStreamData/CheckStreamStatus/GetStreamTaskStatus/
# GetStreamResult/TerminateStreamingTasks, including 64 concurrent streams across
# 16 tasks) bit-exact against PPU libhash.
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
    md5SPURS sha1SPURS sha224SPURS sha256SPURS sha384SPURS sha512SPURS
    md5 sha1 sha224 sha256 sha384 sha512
    spurs_stub c_stub sysmodule_stub sysutil rt lv2 m
)

ps3_add_self(hello-spurs-hash)

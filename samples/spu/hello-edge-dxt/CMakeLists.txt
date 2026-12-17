# hello-edge-dxt - DXT1, DXT3 and DXT5 on an SPU through libedgedxt.
cmake_minimum_required(VERSION 3.20)
project(hello-edge-dxt CXX ASM)

include(ps3-self)

add_executable(hello-edge-dxt source/main.cpp)
target_compile_features(hello-edge-dxt PRIVATE cxx_std_17)
target_include_directories(hello-edge-dxt PRIVATE source)
target_link_libraries(hello-edge-dxt PRIVATE c_stub rt lv2 m)

ps3_add_spu_image(hello-edge-dxt
    NAME spu_dxt
    SOURCES spu/dxt.cpp
    LIBS edgedxt)

ps3_add_self(hello-edge-dxt)

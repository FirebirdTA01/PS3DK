# hello-edge-tiled - SPUs work on pictures in tiled memory of the RSX, through libedgepost.
cmake_minimum_required(VERSION 3.20)
project(hello-edge-tiled CXX ASM)

include(ps3-self)

add_executable(hello-edge-tiled source/main.cpp)
target_compile_features(hello-edge-tiled PRIVATE cxx_std_17)
target_include_directories(hello-edge-tiled PRIVATE source)
target_link_libraries(hello-edge-tiled PRIVATE edgepost gcm_cmd gcm_sys rt lv2)

ps3_add_spu_image(hello-edge-tiled
    NAME spu_negative
    SOURCES spu/negative.cpp
    LIBS edgepost)

ps3_add_self(hello-edge-tiled)

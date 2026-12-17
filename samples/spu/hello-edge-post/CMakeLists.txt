# hello-edge-post - glow around bright lights, made by SPUs through libedgepost.
cmake_minimum_required(VERSION 3.20)
project(hello-edge-post CXX ASM)

include(ps3-self)

add_executable(hello-edge-post source/main.cpp)
target_compile_features(hello-edge-post PRIVATE cxx_std_17)
target_include_directories(hello-edge-post PRIVATE source)
target_link_libraries(hello-edge-post PRIVATE edgepost gcm_cmd gcm_sys sysutil rt lv2 m)

ps3_add_spu_image(hello-edge-post
    NAME spu_glow
    SOURCES spu/glow.cpp
    LIBS edgepost)

ps3_add_self(hello-edge-post)

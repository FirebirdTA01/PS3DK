# hello-edge-animtool - animations compressed with libedgeanimtool, played on an SPU.
cmake_minimum_required(VERSION 3.20)
project(hello-edge-animtool CXX ASM)

include(ps3-self)

add_executable(hello-edge-animtool source/main.cpp)
target_compile_features(hello-edge-animtool PRIVATE cxx_std_17)
target_include_directories(hello-edge-animtool PRIVATE source)
target_link_libraries(hello-edge-animtool PRIVATE edgeanimtool edgeanim rt lv2 m)

ps3_add_spu_image(hello-edge-animtool
    NAME spu_play
    SOURCES spu/play.cpp
    LIBS edgeanim)

ps3_add_self(hello-edge-animtool)

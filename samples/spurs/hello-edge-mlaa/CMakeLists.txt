# hello-edge-mlaa - morphological antialiasing by SPURS tasks, through libedgepost.
cmake_minimum_required(VERSION 3.20)
project(hello-edge-mlaa CXX)

include(ps3-self)

add_executable(hello-edge-mlaa source/main.cpp)
target_compile_features(hello-edge-mlaa PRIVATE cxx_std_17)
target_link_libraries(hello-edge-mlaa PRIVATE edgepost spurs_stub gcm_cmd gcm_sys sysutil rt lv2 m)

ps3_add_self(hello-edge-mlaa)

# hello-edge-anim - blended and mirrored animations on an SPU through libedgeanim.
cmake_minimum_required(VERSION 3.20)
project(hello-edge-anim CXX ASM)

include(ps3-self)

add_executable(hello-edge-anim source/main.cpp)
target_compile_features(hello-edge-anim PRIVATE cxx_std_17)
target_include_directories(hello-edge-anim PRIVATE source)
target_link_libraries(hello-edge-anim PRIVATE edgeanim gcm_cmd gcm_sys sysutil rt lv2 m)

ps3_add_cg_shader_rsxcgc(hello-edge-anim shaders/light_v.vcg)
ps3_add_cg_shader_rsxcgc(hello-edge-anim shaders/light_f.fcg)

ps3_add_spu_image(hello-edge-anim
    NAME spu_anim
    SOURCES spu/anim.cpp
    LIBS edgeanim)

ps3_add_self(hello-edge-anim)

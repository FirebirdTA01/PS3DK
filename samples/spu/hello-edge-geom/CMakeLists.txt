# hello-edge-geom - skinning and culling on an SPU through libedgegeom.
cmake_minimum_required(VERSION 3.20)
project(hello-edge-geom CXX ASM)

include(ps3-self)

add_executable(hello-edge-geom source/main.cpp)
target_compile_features(hello-edge-geom PRIVATE cxx_std_17)
target_include_directories(hello-edge-geom PRIVATE source)
target_link_libraries(hello-edge-geom PRIVATE gcm_cmd gcm_sys sysutil rt lv2 m)

ps3_add_cg_shader_rsxcgc(hello-edge-geom shaders/light_v.vcg)
ps3_add_cg_shader_rsxcgc(hello-edge-geom shaders/light_f.fcg)

ps3_add_spu_image(hello-edge-geom
    NAME spu_geom
    SOURCES spu/geom.cpp
    LIBS edgegeom gcm_spu)

ps3_add_self(hello-edge-geom)

# hello-edge-geomtool - a model cut into parts for the SPU with libedgegeomtool.
cmake_minimum_required(VERSION 3.20)
project(hello-edge-geomtool CXX ASM)

include(ps3-self)

add_executable(hello-edge-geomtool source/main.cpp)
target_compile_features(hello-edge-geomtool PRIVATE cxx_std_17)
target_include_directories(hello-edge-geomtool PRIVATE source)
target_link_libraries(hello-edge-geomtool PRIVATE edgegeomtool gcm_cmd gcm_sys sysutil rt lv2 m)

ps3_add_cg_shader_rsxcgc(hello-edge-geomtool shaders/light_v.vcg)
ps3_add_cg_shader_rsxcgc(hello-edge-geomtool shaders/light_f.fcg)

ps3_add_spu_image(hello-edge-geomtool
    NAME spu_geom
    SOURCES spu/geom.cpp
    LIBS edgegeom gcm_spu)

ps3_add_self(hello-edge-geomtool)

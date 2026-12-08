# hello-ppu-gcm-measure - command segments sized exactly with
# cellGcm<X>MeasureSize, written, then CALLed; every pixel judged.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-gcm-measure C ASM)
include(ps3-self)
add_executable(hello-ppu-gcm-measure source/main.c)
target_compile_features(hello-ppu-gcm-measure PRIVATE c_std_11)
target_compile_options(hello-ppu-gcm-measure PRIVATE -Wall -Wextra)
target_link_libraries(hello-ppu-gcm-measure PRIVATE gcm_cmd gcm_sys io sysutil rt lv2 m)
ps3_add_cg_shader_rsxcgc(hello-ppu-gcm-measure shaders/vpshader.vcg)
ps3_add_cg_shader_rsxcgc(hello-ppu-gcm-measure shaders/fpshader.fcg)
ps3_add_self(hello-ppu-gcm-measure)

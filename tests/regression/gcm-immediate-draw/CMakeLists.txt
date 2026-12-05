# gcm-immediate-draw - immediate-mode draws (SetDrawBegin, per-vertex
# attribute writes, SetDrawEnd) interleaved with vertex-array draws whose
# buffer the CPU rewrites every round; every pixel is judged.

cmake_minimum_required(VERSION 3.20)

project(gcm_immediate_draw_regression C ASM)

option(PS3TC_REGRESSION_HOST_STUB "Build with host stubs for CI syntax/link coverage" OFF)

if(PS3TC_REGRESSION_HOST_STUB)
    # This row drives the RSX; nothing to check against host stubs.
    message(STATUS "gcm-immediate-draw: skipped under PS3TC_REGRESSION_HOST_STUB")
    return()
endif()

include(ps3-self)

add_executable(gcm-immediate-draw source/main.c)
target_compile_features(gcm-immediate-draw PRIVATE c_std_11)
target_compile_options(gcm-immediate-draw PRIVATE -Wall -Wextra)
# libgcm_cmd only: librsx carries its own copy of the legacy rsx* writers,
# and linking it first would route rsxDrawVertexBegin to that copy.
target_link_libraries(gcm-immediate-draw PRIVATE gcm_cmd gcm_sys io sysutil rt lv2 m)
ps3_add_cg_shader_rsxcgc(gcm-immediate-draw shaders/imm_vp.vcg)
ps3_add_cg_shader_rsxcgc(gcm-immediate-draw shaders/imm_fp.fcg)
ps3_add_self(gcm-immediate-draw)

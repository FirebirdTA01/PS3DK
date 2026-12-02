# hello-ppu-fp-register-bench - console cost of a fragment register.
#
# Keeps each fragment program's instructions fixed, raises only the
# register count it declares, and times full-screen draws with GPU
# timestamps; the ALU programs differ only in loop length, which gives the
# cost of an instruction.  Prints FRB / FRB-MED lines (see source/main.c).
#
# Build:
#   cmake -S . -B build \
#     -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build

cmake_minimum_required(VERSION 3.20)
project(hello-ppu-fp-register-bench C ASM)

include(ps3-self)

add_executable(hello-ppu-fp-register-bench source/main.c)
target_compile_features(hello-ppu-fp-register-bench PRIVATE c_std_11)

target_link_libraries(hello-ppu-fp-register-bench PRIVATE
    gcm_cmd gcm_sys io sysutil sysutil_stub sysmodule rt lv2 m
)

ps3_add_cg_shader_rsxcgc(hello-ppu-fp-register-bench shaders/vp_quad.vcg)
foreach(fp fp_alu_b1 fp_alu_b2 fp_alu_b4 fp_tex4 fp_texdep4 fp_texalu)
    ps3_add_cg_shader_rsxcgc(hello-ppu-fp-register-bench shaders/${fp}.fcg)
endforeach()

ps3_add_self(hello-ppu-fp-register-bench)

ps3_add_pkg(hello-ppu-fp-register-bench
    APPID     "GCMX00042"
    CONTENTID "UP0001-GCMX00042_00-PS3DKSAMPLES0000")

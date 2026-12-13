# hello-ppu-libm-sysnames - validate the system C maths library's remaining
# export names, supplied by our libm_sysnames.a archive and pulled in by
# libm_stub.a's linker script (GROUP(-lm_sysnames -lm)).
#
# The sample links ONLY -lm_stub (plus the usual runtime); the A3 scalar names
# it calls resolve through libm_sysnames via the GROUP, and the A2 accurate
# vector twins are checked bit-exact against the API they wrap.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-libm-sysnames C)

include(ps3-self)

add_executable(hello-ppu-libm-sysnames source/main.c)
target_compile_features(hello-ppu-libm-sysnames PRIVATE c_std_11)
target_compile_options(hello-ppu-libm-sysnames PRIVATE -Wall -Wextra)

# -lm_stub is the linker script GROUP(-lm_sysnames -lm): it pulls in our
# libm_sysnames addon (the system-libm export names newlib does not provide)
# and then the toolchain newlib libm.  The A3 scalar names the sample calls
# (_f_sinf, _f_rintf, _f_lrintf, ...) resolve from libm_sysnames through it.
target_link_libraries(hello-ppu-libm-sysnames PRIVATE
    lm_stub rt lv2 m
)

ps3_add_self(hello-ppu-libm-sysnames)

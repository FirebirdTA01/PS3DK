# hello-ppu-libm-sysnames - validate the system C maths library's remaining
# export names, supplied by our libm_sysnames.a archive and pulled in by
# libm_stub.a's linker script (GROUP(-lm_sysnames -lm)).
#
# The sample links ONLY -lm_stub (plus the usual runtime); the A3 scalar names
# it calls resolve through libm_sysnames via the GROUP, and the A2 accurate
# vector twins are checked bit-exact against the API they wrap.
#
# Two TUs on purpose (see source/internal.h): main.c includes <simdmath.h> and
# computes the inline reference values; extern_a1a2.c does NOT include
# <simdmath.h> and declares the 60 A1/A2 names `extern` itself, so those calls
# are real external references the archive must satisfy — the proof that the
# archive provides them (a simdmath-including TU would get the header's static
# inline instead, C11 6.2.2p5).
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-libm-sysnames C)

include(ps3-self)

add_executable(hello-ppu-libm-sysnames
    source/main.c
    source/extern_a1a2.c
    source/extern_g4.c
)
target_compile_features(hello-ppu-libm-sysnames PRIVATE c_std_11)
target_compile_options(hello-ppu-libm-sysnames PRIVATE -Wall -Wextra)

# -lm_stub is the linker script GROUP(-lm_sysnames -lm): it pulls in our
# libm_sysnames addon (the system-libm export names newlib does not provide)
# and then the toolchain newlib libm.  The A3 scalar names the sample calls
# (_f_sinf, _f_rintf, _f_lrintf, ...) resolve from libm_sysnames through it.
target_link_libraries(hello-ppu-libm-sysnames PRIVATE
    m_stub rt lv2 m
)

ps3_add_self(hello-ppu-libm-sysnames)

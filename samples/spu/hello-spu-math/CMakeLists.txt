# hello-spu-math - SPU vector math through <math.h>.
#
# The SPU program includes only <math.h> and calls the SIMD math functions
# it declares on the SPU (sincosf4, sqrtf4, tanf4, atan2f4), plus the
# scalar sinf, then DMAs the results to the PPU, which checks every lane
# against its own scalar libm.
cmake_minimum_required(VERSION 3.20)
project(hello-spu-math C ASM)

include(ps3-self)

add_executable(hello-spu-math source/main.c)
target_compile_features(hello-spu-math PRIVATE c_std_11)

target_link_libraries(hello-spu-math PRIVATE
    rt lv2 m
)

ps3_add_spu_image(hello-spu-math
    NAME hello_spu_math
    SOURCES spu/source/main.c
    LIBS sputhread simdmath m)

ps3_add_self(hello-spu-math)

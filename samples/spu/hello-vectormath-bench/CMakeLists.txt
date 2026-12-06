# hello-vectormath-bench - CPU-only math microbenchmarks comparing scalar C++,
# PPU vectormath (VMX) / simdmath, and SPU vectormath / simdmath across five
# workload kernels:
#   1. Matrix4*Matrix4 and Matrix4*Vector4 (1k)
#   2. Frustum cull of 4k spheres vs 6 planes (SoA)
#   3. Particle integrate pos += vel*dt, vel += g*dt (8k, SoA)
#   4. sincosf4 vs sincosf4fast vs scalar sinf/cosf (16k angles in [-pi/4, pi/4])
#   5. Normalize 4k Vector3 vs scalar sqrtf/div
#
# Each SIMD variant is verified against the scalar baseline within a stated
# tolerance (printing max error).  Timing uses the PPU timebase (mftb) and SPU
# decrementer (SPU_RdDec), reported as timebase ticks and core cycles/element
# (40 core cycles per 79.8 MHz tick on Cell BE).
cmake_minimum_required(VERSION 3.20)
project(hello-vectormath-bench C CXX ASM)

include(ps3-self)

add_executable(hello-vectormath-bench
    source/main.cpp
    source/scalar_kernels.cpp
)
target_compile_features(hello-vectormath-bench PRIVATE cxx_std_17)
target_compile_options(hello-vectormath-bench PRIVATE -O2 -maltivec)
target_include_directories(hello-vectormath-bench PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../gcm/hello-ppu-gcm-fp16-helpers/source
)
set_source_files_properties(source/scalar_kernels.cpp
    PROPERTIES COMPILE_OPTIONS "-O2;-fno-tree-vectorize")

target_link_libraries(hello-vectormath-bench PRIVATE
    rt lv2 m
)

ps3_add_spu_image(hello-vectormath-bench
    NAME hello_vectormath_bench
    SOURCES spu/source/main.cpp
    CFLAGS -O2 -I${CMAKE_CURRENT_SOURCE_DIR}/source
    LIBS sputhread simdmath m)

ps3_add_self(hello-vectormath-bench)

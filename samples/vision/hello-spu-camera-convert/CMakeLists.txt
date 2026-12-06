# hello-spu-camera-convert - Eye frames converted on four SPU threads
# (YUV422 to RGBA and to planar Y/U/V), checked against the PPU converter.
# Capture, conversion reference and display come from hello-ppu-camera.
cmake_minimum_required(VERSION 3.20)
project(hello-spu-camera-convert C ASM)
include(ps3-self)
set(EYE ${CMAKE_CURRENT_SOURCE_DIR}/../hello-ppu-camera/source)
add_executable(hello-spu-camera-convert source/main.c source/convert_core.c ${EYE}/eye_capture.c ${EYE}/eye_yuv.c ${EYE}/eye_display.c)
target_include_directories(hello-spu-camera-convert PRIVATE ${EYE} ${CMAKE_CURRENT_SOURCE_DIR}/source)
target_compile_features(hello-spu-camera-convert PRIVATE c_std_11)
target_compile_options(hello-spu-camera-convert PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(hello-spu-camera-convert PRIVATE
    camera_stub sysmodule_stub c_stub gcm_cmd gcm_sys sysutil_stub sysutil rt lv2
)
ps3_add_spu_image(hello-spu-camera-convert
    NAME spu_yuv
    SOURCES spu/source/spu_yuv.c
    CFLAGS -O3 -Wall -Wextra -Werror
    LIBS sputhread)
ps3_add_self(hello-spu-camera-convert OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

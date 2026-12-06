# hello-spu-camera-raw - Eye RAW8 (Bayer) frames demosaiced on four SPU threads,
# checked against the PPU demosaic.  bayer.c comes from hello-ppu-camera-raw,
# the display from hello-ppu-camera, the SPU teardown from hello-spu-camera-convert.
cmake_minimum_required(VERSION 3.20)
project(hello-spu-camera-raw C ASM)
include(ps3-self)
set(EYE ${CMAKE_CURRENT_SOURCE_DIR}/../hello-ppu-camera/source)
set(RAW ${CMAKE_CURRENT_SOURCE_DIR}/../hello-ppu-camera-raw/source)
set(CONV ${CMAKE_CURRENT_SOURCE_DIR}/../hello-spu-camera-convert/source)
add_executable(hello-spu-camera-raw source/main.c ${RAW}/bayer.c ${CONV}/convert_core.c ${EYE}/eye_yuv.c ${EYE}/eye_display.c)
target_include_directories(hello-spu-camera-raw PRIVATE ${EYE} ${RAW} ${CONV} ${CMAKE_CURRENT_SOURCE_DIR}/source)
target_compile_features(hello-spu-camera-raw PRIVATE c_std_11)
target_compile_options(hello-spu-camera-raw PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(hello-spu-camera-raw PRIVATE
    camera_stub sysmodule_stub c_stub gcm_cmd gcm_sys sysutil_stub sysutil rt lv2 m
)
ps3_add_spu_image(hello-spu-camera-raw
    NAME spu_raw
    SOURCES spu/source/spu_raw.c
    CFLAGS -O3 -Wall -Wextra -Werror
    LIBS sputhread)
ps3_add_self(hello-spu-camera-raw OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

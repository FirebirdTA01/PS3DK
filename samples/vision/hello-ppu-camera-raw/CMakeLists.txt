# hello-ppu-camera-raw - the PlayStation Eye's RAW8 (Bayer) format: the order
# measured against a YUV frame, then live RAW frames demosaiced on the PPU.
# Display and the YUV conversion come from hello-ppu-camera.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-camera-raw C)
include(ps3-self)
set(EYE ${CMAKE_CURRENT_SOURCE_DIR}/../hello-ppu-camera/source)
add_executable(hello-ppu-camera-raw source/main.c source/bayer.c ${EYE}/eye_yuv.c ${EYE}/eye_display.c)
target_include_directories(hello-ppu-camera-raw PRIVATE ${EYE})
target_compile_features(hello-ppu-camera-raw PRIVATE c_std_11)
target_compile_options(hello-ppu-camera-raw PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(hello-ppu-camera-raw PRIVATE
    camera_stub sysmodule_stub c_stub gcm_cmd gcm_sys sysutil_stub sysutil rt lv2 m
)
# Diagnostic: also write the YUV and RAW frames to /dev_hdd0/tmp for analysis.
option(CAMERA_RAW_DUMP "write the captured frames to /dev_hdd0/tmp" OFF)
if(CAMERA_RAW_DUMP)
    target_compile_definitions(hello-ppu-camera-raw PRIVATE CAMERA_RAW_DUMP)
    target_link_libraries(hello-ppu-camera-raw PRIVATE fs_stub)
endif()
ps3_add_self(hello-ppu-camera-raw OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

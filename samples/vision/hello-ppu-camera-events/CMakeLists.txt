# hello-ppu-camera-events - PlayStation Eye capture driven by libcamera's
# event queue, in function-call and direct read modes.  Conversion and
# display come from hello-ppu-camera.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-camera-events C)
include(ps3-self)
set(EYE ${CMAKE_CURRENT_SOURCE_DIR}/../hello-ppu-camera/source)
add_executable(hello-ppu-camera-events source/main.c source/events_core.c ${EYE}/eye_yuv.c ${EYE}/eye_display.c)
target_include_directories(hello-ppu-camera-events PRIVATE ${EYE})
target_compile_features(hello-ppu-camera-events PRIVATE c_std_11)
target_compile_options(hello-ppu-camera-events PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(hello-ppu-camera-events PRIVATE
    camera_stub sysmodule_stub c_stub gcm_cmd gcm_sys sysutil_stub sysutil rt lv2
)
ps3_add_self(hello-ppu-camera-events OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

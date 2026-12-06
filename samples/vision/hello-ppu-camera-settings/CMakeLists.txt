# hello-ppu-camera-settings - the Eye picture with an on-screen panel of its
# settings, adjustable with the controller.  Capture and conversion come from
# hello-ppu-camera; settings_display.c scales the picture with the RSX.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-camera-settings C)
include(ps3-self)
set(EYE ${CMAKE_CURRENT_SOURCE_DIR}/../hello-ppu-camera/source)
add_executable(hello-ppu-camera-settings source/main.c source/settings_core.c source/settings_display.c ${EYE}/eye_capture.c ${EYE}/eye_yuv.c)
target_include_directories(hello-ppu-camera-settings PRIVATE ${EYE})
target_compile_features(hello-ppu-camera-settings PRIVATE c_std_11)
target_compile_options(hello-ppu-camera-settings PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(hello-ppu-camera-settings PRIVATE
    camera_stub sysmodule_stub c_stub io gcm_cmd gcm_sys sysutil_stub sysutil rt lv2
)
ps3_add_self(hello-ppu-camera-settings OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

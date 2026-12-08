# hello-snd3-1 -- console-safe sample for libsnd3 Batch 1 (32
# foundation internal entry points: HD3 parser, pitch/velocity math,
# double-buffered request queue, and software VAG/ADPCM synthesizer).
#
# Synthesizes float PCM directly into caller-provided buffers for the checks,
# then, on the console, plays a short melody through a cellAudio port.
# Prints SND3_1_OK checks=<N> on pass or SND3_1_FAIL on failure.

cmake_minimum_required(VERSION 3.20)
project(hello-snd3-1 C)

include(ps3-self)

add_executable(hello-snd3-1 source/main.c)
target_include_directories(hello-snd3-1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_features(hello-snd3-1 PRIVATE c_std_11)

target_link_libraries(hello-snd3-1 PRIVATE
    snd3 audio_stub sysutil rt lv2 m
)

ps3_add_self(hello-snd3-1)

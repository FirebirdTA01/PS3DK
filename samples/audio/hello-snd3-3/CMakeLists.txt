# hello-snd3-3 -- console-safe sample for libsnd3 Batch 3 (35 core
# API symbols: 31 documented public cellSnd3* functions + 4 bounded internal
# bind/query helpers).
#
# Exercises cellSnd3Init/Exit, caller-supplied request queue, 2ch/4ch output
# modes, bounded HD3/BD3 sound-bank binding, queued NoteOn/KeyOn/Voice*
# triggers and controls, sustain hold, NoteOff/KeyOffByID/AllKeyOff, effect
# delay return, voice bitmask queries, and cellSnd3Synthesis/SynthesisEx
# in memory,
# then, on the console, plays a short melody through a cellAudio port.
# Prints SND3_3_OK checks=<N> on pass or SND3_3_FAIL on failure.

cmake_minimum_required(VERSION 3.20)
project(hello-snd3-3 C)

include(ps3-self)

add_executable(hello-snd3-3 source/main.c)
target_include_directories(hello-snd3-3 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_features(hello-snd3-3 PRIVATE c_std_11)

target_link_libraries(hello-snd3-3 PRIVATE
    snd3 audio_stub sysutil rt lv2 m
)

ps3_add_self(hello-snd3-3)

# hello-snd3-2 -- console-safe sample for libsnd3 Batch 2 (34
# voice-management symbols).
#
# Exercises reservation, priority/state stealing, group mutual exclusion,
# sustain hold, live pitch/bend/velocity/pan/panEx controls, lookups by ID,
# group, MIDI note, and channel, and synthesis tick refresh in memory,
# then, on the console, plays a short melody through a cellAudio port.
# Prints SND3_2_OK checks=<N> on pass or SND3_2_FAIL on failure.

cmake_minimum_required(VERSION 3.20)
project(hello-snd3-2 C)

include(ps3-self)

add_executable(hello-snd3-2 source/main.c)
target_include_directories(hello-snd3-2 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_features(hello-snd3-2 PRIVATE c_std_11)

target_link_libraries(hello-snd3-2 PRIVATE
    snd3 audio_stub sysutil rt lv2 m
)

ps3_add_self(hello-snd3-2)

# hello-snd3-4 -- console-safe sample for libsnd3 Batch 4 (26 SMF
# sequencer core symbols: 25 internal _cellSnd3Smf* functions plus
# cellSnd3SMFSetPlayPitch).
#
# Exercises Format 0 and Format 1 SMF binding, 2ch/4ch playback via
# cellSnd3Synthesis/cellSnd3SynthesisEx and _cellSnd3SmfAtick, pause/resume
# with MIDI sustain pedal, stop, looping, tempo delta, live velocity/pan/
# panEx/pitch controls, channel mute controls, keyOnID voice queries, and
# sound-bank rebinding in memory,
# then, on the console, plays a short melody through a cellAudio port.
# Prints SND3_4_OK checks=<N> on pass or SND3_4_FAIL on failure.

cmake_minimum_required(VERSION 3.20)
project(hello-snd3-4 C)

include(ps3-self)

add_executable(hello-snd3-4 source/main.c)
target_include_directories(hello-snd3-4 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_features(hello-snd3-4 PRIVATE c_std_11)

target_link_libraries(hello-snd3-4 PRIVATE
    snd3 audio_stub sysutil rt lv2 m
)

ps3_add_self(hello-snd3-4)

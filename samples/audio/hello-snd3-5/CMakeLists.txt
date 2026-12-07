# hello-snd3-5 -- console-safe CPU-only sample for libsnd3 Batch 5 (52
# remaining symbols: 18 implemented public cellSnd3SMF* functions + 1
# documented unsupported cellSnd3SMFBind compatibility stub + 20 internal
# _cellSnd3SMF* wrappers + 13 internal _cellSnd3* core wrappers).
#
# Exercises all Batch 5 symbols purely in memory (no audio port) in both 2ch
# and 4ch output modes.
# Prints SND3_5_OK checks=<N> on pass or SND3_5_FAIL on failure.

cmake_minimum_required(VERSION 3.20)
project(hello-snd3-5 C)

include(ps3-self)

add_executable(hello-snd3-5 source/main.c)
target_compile_features(hello-snd3-5 PRIVATE c_std_11)

target_link_libraries(hello-snd3-5 PRIVATE
    snd3 rt lv2
)

ps3_add_self(hello-snd3-5)

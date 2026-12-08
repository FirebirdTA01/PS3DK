# hello-ppu-voice - libvoice PCM loopback you can hear: a short phrase is
# written into an IN_PCMAUDIO port, read back from the connected
# OUT_PCMAUDIO port and played through a cellAudio port
# (samples/audio/common/snd3_audio_out.h).  Ends VOICE EXIT clean.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-voice C)

include(ps3-self)

add_executable(hello-ppu-voice source/main.c)
target_include_directories(hello-ppu-voice PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_features(hello-ppu-voice PRIVATE c_std_11)

target_link_libraries(hello-ppu-voice PRIVATE
    voice_stub audio_stub sysmodule_stub c_stub sysutil rt lv2 m
)

ps3_add_self(hello-ppu-voice)

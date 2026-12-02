# hello-ppu-audio-out-devices - list the console's audio output devices.
#
# Read-only: the primary output's devices and modes through
# cellAudioOutGetDeviceInfo, then every device the system knows through the
# multi-device queries cellAudioOutGetAvailableDeviceInfo and
# cellAudioOutGetDeviceInfo2 (module avconf_ext).  Changes no setting.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-audio-out-devices C)

include(ps3-self)

add_executable(hello-ppu-audio-out-devices source/main.c)
target_compile_features(hello-ppu-audio-out-devices PRIVATE c_std_11)

target_link_libraries(hello-ppu-audio-out-devices PRIVATE
    sysutil_avconf_ext_stub sysutil_audio_out_stub sysmodule sysutil rt lv2
)

ps3_add_self(hello-ppu-audio-out-devices)

ps3_add_pkg(hello-ppu-audio-out-devices
    APPID     "AUDM00002"
    CONTENTID "UP0001-AUDM00002_00-PS3DKSAMPLES0000")

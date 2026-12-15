# hello-ppu-padfilter - smooth the DualShock 3 motion sensors with libpadfilter.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-padfilter C)

include(ps3-self)

add_executable(hello-ppu-padfilter source/main.c)
target_compile_features(hello-ppu-padfilter PRIVATE c_std_11)
target_compile_options(hello-ppu-padfilter PRIVATE -Wall -Wextra)
target_link_libraries(hello-ppu-padfilter PRIVATE padfilter io_stub sysutil rt lv2)

ps3_add_self(hello-ppu-padfilter)

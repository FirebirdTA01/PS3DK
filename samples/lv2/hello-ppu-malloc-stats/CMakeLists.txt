cmake_minimum_required(VERSION 3.20)
project(hello-ppu-malloc-stats C)

include(ps3-self)

add_executable(hello-ppu-malloc-stats source/main.c)
target_compile_features(hello-ppu-malloc-stats PRIVATE c_std_11)

target_link_libraries(hello-ppu-malloc-stats PRIVATE
    c_stub rt lv2
)

ps3_add_self(hello-ppu-malloc-stats)

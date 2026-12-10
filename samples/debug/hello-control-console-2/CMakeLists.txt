# hello-control-console-2: console variables through a scripted TTY connection.
cmake_minimum_required(VERSION 3.20)
project(hello_control_console_2 C)
include(ps3-self)

add_executable(hello-control-console-2 source/main.c)
target_compile_options(hello-control-console-2 PRIVATE -Wall -Wextra -Werror)
target_link_libraries(hello-control-console-2 PRIVATE control_console_ppu sysutil rt lv2)
ps3_add_self(hello-control-console-2)

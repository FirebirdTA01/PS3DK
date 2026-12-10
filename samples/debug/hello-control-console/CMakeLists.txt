# hello-control-console: the control console with a scripted TTY connection.
cmake_minimum_required(VERSION 3.20)
project(hello_control_console C)
include(ps3-self)

add_executable(hello-control-console source/main.c)
target_compile_options(hello-control-console PRIVATE -Wall -Wextra -Werror)
target_link_libraries(hello-control-console PRIVATE control_console_ppu sysutil rt lv2)
ps3_add_self(hello-control-console)

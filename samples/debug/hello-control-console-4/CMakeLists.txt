# hello-control-console-4: the TCP console server, tested over loopback.
cmake_minimum_required(VERSION 3.20)
project(hello_control_console_4 C)
include(ps3-self)

add_executable(hello-control-console-4 source/main.c)
target_compile_options(hello-control-console-4 PRIVATE -Wall -Wextra -Werror)
target_link_libraries(hello-control-console-4 PRIVATE control_console_ppu net_stub sysmodule_stub sysutil rt lv2)
ps3_add_self(hello-control-console-4)

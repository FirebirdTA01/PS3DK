# hello-control-console-5: the screenshot plugin, with PSGL providing glReadPixels.
cmake_minimum_required(VERSION 3.20)
project(hello_control_console_5 C)
include(ps3-self)

add_executable(hello-control-console-5 source/main.c)
target_compile_options(hello-control-console-5 PRIVATE -Wall -Wextra -Werror)
target_link_libraries(hello-control-console-5 PRIVATE control_console_ppu PSGL PSGLU cgb fs_stub gcm_cmd gcm_sys rsx
                      sysutil_stub sysutil m rt lv2)
ps3_add_self(hello-control-console-5)

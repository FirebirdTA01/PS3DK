# app-home-probe: the application's data served from the host (ps3dk-run --app-home).  Configure with the hook
# injection (-DCMAKE_PROJECT_INCLUDE=tests/hardware/psgl-sample-boot/run-hook-inject.cmake
# -DPS3DK_RUN_HOOK_DIR=tools/ps3dk-run); run with make-data.py's directory as --app-home.
cmake_minimum_required(VERSION 3.20)
project(app_home_probe C)
include(ps3-self)

add_executable(app-home-probe main.c)
target_compile_options(app-home-probe PRIVATE -Wall -Wextra -Werror)
target_link_libraries(app-home-probe PRIVATE sysutil_game_stub fs_stub sysmodule_stub sysutil rt lv2)
ps3_add_self(app-home-probe)

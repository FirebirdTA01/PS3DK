# hello-mstream-1: MultiStream - two tones, a chord, pause, equaliser and fade.
cmake_minimum_required(VERSION 3.20)
project(hello_mstream_1 C)
include(ps3-self)

# The libmstream archive to link (the installed library once it ships; a
# bring-up archive path during development).
# MSTREAM_SPURS selects the SPURS initializer (the application's SPURS instance)
# instead of the SPU-thread one.
option(MSTREAM_SPURS "run the mixer as a task on a SPURS instance" OFF)
if(MSTREAM_SPURS)
    set(MSTREAM_ARCHIVE "mstreamSPURSAT3" CACHE STRING "libmstream archive (name or path)")
else()
    set(MSTREAM_ARCHIVE "mstreamThreadAT3" CACHE STRING "libmstream archive (name or path)")
endif()

add_executable(hello-mstream-1 source/main.c)
target_compile_options(hello-mstream-1 PRIVATE -Wall -Wextra -Werror)
target_link_libraries(hello-mstream-1 PRIVATE ${MSTREAM_ARCHIVE} audio sysutil m rt lv2)
if(MSTREAM_SPURS)
    target_compile_definitions(hello-mstream-1 PRIVATE MSTREAM_SPURS)
    target_link_libraries(hello-mstream-1 PRIVATE spurs_stub)
endif()
ps3_add_self(hello-mstream-1)

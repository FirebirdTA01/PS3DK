# hello-mstream-1: MultiStream - two tones, a chord, pause and fade.
cmake_minimum_required(VERSION 3.20)
project(hello_mstream_1 C)
include(ps3-self)

# The libmstream archive to link (the installed library once it ships; a
# bring-up archive path during development).
set(MSTREAM_ARCHIVE "mstreamThreadAT3" CACHE STRING "libmstream archive (name or path)")

add_executable(hello-mstream-1 source/main.c)
target_compile_options(hello-mstream-1 PRIVATE -Wall -Wextra -Werror)
target_link_libraries(hello-mstream-1 PRIVATE ${MSTREAM_ARCHIVE} audio sysutil m rt lv2)
ps3_add_self(hello-mstream-1)

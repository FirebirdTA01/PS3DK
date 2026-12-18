# hello-mstream-effects: the SPU effects of libmstream - an echo on a stream
# and a low-pass on a bus.
cmake_minimum_required(VERSION 3.20)
project(hello_mstream_effects C ASM)
include(ps3-self)

# The libmstream archive to link (the installed library once it ships; a
# bring-up archive path during development).
set(MSTREAM_ARCHIVE "mstreamThreadAT3" CACHE STRING "libmstream archive (name or path)")

add_executable(hello-mstream-effects source/main.c)
target_compile_options(hello-mstream-effects PRIVATE -Wall -Wextra -Werror)
target_link_libraries(hello-mstream-effects PRIVATE ${MSTREAM_ARCHIVE} audio sysutil m rt lv2)

# The two SPU effects.  An effect is a position-independent SPU program with no
# start-up code: it is linked -fpic -nostartfiles -nostdlib with its entry point
# at DSPPlugInSetup, which fills in the CellMSEffect the library calls.  ps3_add_spu_image
# compiles with -fpic and links with the LDFLAGS below; NOSTARTFILES adds
# -nostartfiles.  The echo's delay line is static data of its image (the page
# holds 12 KiB in all), shared by every slot that loads it, so the sample uses
# it in one slot only.
ps3_add_spu_image(hello-mstream-effects
    NAME echo
    SOURCES source/echo.c
    NOSTARTFILES
    LDFLAGS -nostdlib "-Wl,-entry=DSPPlugInSetup")
ps3_add_spu_image(hello-mstream-effects
    NAME lowpass
    SOURCES source/lowpass.c
    NOSTARTFILES
    LDFLAGS -nostdlib "-Wl,-entry=DSPPlugInSetup")

ps3_add_self(hello-mstream-effects)

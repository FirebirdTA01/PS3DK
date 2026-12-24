# hello-mstream-bus-effects: the ready-made effects for whole buses.
cmake_minimum_required(VERSION 3.20)
project(hello_mstream_bus_effects C ASM)
include(ps3-self)

# The libmstream archive to link (name or path) and the folder of the effects.
set(MSTREAM_ARCHIVE "mstreamThreadAT3" CACHE STRING "libmstream archive (name or path)")
if(CMAKE_C_FLAGS MATCHES "-mlp64")
    set(_effects "${PS3DK}/ppu/lib/lp64/pic/multistream")
else()
    set(_effects "${PS3DK}/ppu/lib/pic/multistream")
endif()
set(MSTREAM_EFFECTS "" CACHE PATH "folder of the mstream_dsp_*.ppu.o objects (empty: the SDK's)")
if(MSTREAM_EFFECTS)
    set(_effects "${MSTREAM_EFFECTS}")
endif()

add_executable(hello-mstream-bus-effects source/main.c)
target_compile_options(hello-mstream-bus-effects PRIVATE -Wall -Wextra -Werror)

# An effect is linked as an object: it holds the SPU program between two symbols,
# _binary_mstream_dsp_<name>_pic_start and _end.
# It goes with the sources, not the libraries: those are on the link line twice.
foreach(effect para_eq eq meter multi_compressor multi_compressor_TD aux_send aux_return delay reverb)
    target_sources(hello-mstream-bus-effects PRIVATE "${_effects}/mstream_dsp_${effect}.ppu.o")
endforeach()
target_link_libraries(hello-mstream-bus-effects PRIVATE ${MSTREAM_ARCHIVE} audio sysutil m rt lv2)

ps3_add_self(hello-mstream-bus-effects)

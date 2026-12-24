cmake_minimum_required(VERSION 3.20)
project(hello-raw-spu-printf C ASM)

include(ps3-self)

add_executable(hello-raw-spu-printf source/main.c)
target_compile_features(hello-raw-spu-printf PRIVATE c_std_11)
target_link_libraries(hello-raw-spu-printf PRIVATE c_stub rt lv2)

# -mraw leaves the SPU thread library out; spuraw has the call of spu_printf.
ps3_add_spu_image(hello-raw-spu-printf
    NAME spu_hello
    SOURCES spu/hello.c
    LDFLAGS -mraw
    LIBS spuraw)

ps3_add_self(hello-raw-spu-printf)

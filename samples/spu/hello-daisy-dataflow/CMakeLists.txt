# hello-daisy-dataflow - a picture worked on by two SPUs through libdaisy:
# StrideRemote, memory readers and writers, ScatterPipe, GatherPipe, Glue.
cmake_minimum_required(VERSION 3.20)
project(hello-daisy-dataflow CXX ASM)

include(ps3-self)

add_executable(hello-daisy-dataflow source/main.cpp)
target_compile_features(hello-daisy-dataflow PRIVATE cxx_std_11)
target_include_directories(hello-daisy-dataflow PRIVATE source)
target_link_libraries(hello-daisy-dataflow PRIVATE c_stub rt lv2)

ps3_add_spu_image(hello-daisy-dataflow
    NAME spu_dataflow
    SOURCES spu/dataflow.cpp)

ps3_add_self(hello-daisy-dataflow)

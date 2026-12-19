# libedgegeomtool for tools on this computer, with any C++17 compiler:
#
#   add_subdirectory($ENV{PS3DK}/share/edgegeomtool edgegeomtool)
#   target_link_libraries(my-tool PRIVATE edgegeomtool)
#
# A program for the PPU links -ledgegeomtool instead.
cmake_minimum_required(VERSION 3.16)
project(edgegeomtool CXX)

add_library(edgegeomtool STATIC src/geomtool_buffers.cpp src/geomtool_partition.cpp src/geomtool_scene.cpp)
target_include_directories(edgegeomtool PUBLIC include PRIVATE src)
target_compile_features(edgegeomtool PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(edgegeomtool PUBLIC /wd4200)     # an array without a size at the end of a structure
endif()

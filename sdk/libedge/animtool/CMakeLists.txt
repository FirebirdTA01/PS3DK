# libedgeanimtool for tools on this computer, with any C++17 compiler:
#
#   add_subdirectory($ENV{PS3DK}/share/edgeanimtool edgeanimtool)
#   target_link_libraries(my-tool PRIVATE edgeanimtool)
#
# A program for the PPU links -ledgeanimtool instead.
cmake_minimum_required(VERSION 3.12)
project(edgeanimtool CXX)

add_library(edgeanimtool STATIC src/animtool_common.cpp src/animtool_packing.cpp src/animtool_skeleton.cpp src/animtool_animation.cpp)
target_include_directories(edgeanimtool PUBLIC include PRIVATE src)
target_compile_features(edgeanimtool PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(edgeanimtool PUBLIC /wd4200)     # an array without a size at the end of a structure
endif()

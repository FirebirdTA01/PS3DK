cmake_minimum_required(VERSION 3.20)

project(fifo-extent-guest C)

option(PS3TC_REGRESSION_HOST_STUB "Build with host stubs for CI syntax/link coverage" OFF)

if(PS3TC_REGRESSION_HOST_STUB)
    # The probe needs a real RSX FIFO.
    message(STATUS "fifo-extent-guest: skipped under PS3TC_REGRESSION_HOST_STUB")
    return()
endif()

include(ps3-self)

add_executable(fifo-extent-guest main.c)
target_compile_options(fifo-extent-guest PRIVATE -Wall -Wextra -Werror)
target_link_libraries(fifo-extent-guest PRIVATE gcm_cmd gcm_sys rt lv2)
ps3_add_self(fifo-extent-guest)

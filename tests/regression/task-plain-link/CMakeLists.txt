cmake_minimum_required(VERSION 3.20)

project(task_plain_link_regression C CXX ASM)

# Builds samples/spurs/task-plain-link and stages its .fake.self here.

option(PS3TC_REGRESSION_HOST_STUB "Build with host stubs for CI syntax/link coverage" OFF)

if(PS3TC_REGRESSION_HOST_STUB)
    message(STATUS "task-plain-link: skipped under PS3TC_REGRESSION_HOST_STUB")
    return()
endif()

set(_out "${CMAKE_CURRENT_BINARY_DIR}/task-plain-link")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../samples/spurs/task-plain-link" "${_out}")

add_custom_target(task-plain-link-stage ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/task-plain-link.fake.self"
            "${CMAKE_CURRENT_SOURCE_DIR}/task-plain-link.fake.self"
    DEPENDS task-plain-link
    COMMENT "task-plain-link: staging the program"
    VERBATIM)

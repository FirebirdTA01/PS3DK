cmake_minimum_required(VERSION 3.20)

project(task_clean_start_regression C CXX ASM)

# Builds samples/spurs/task-clean-start and stages its .fake.self here, from the folder
# ps3-self.cmake wrote it to (PS3_SELF_OUTPUT_DIRECTORY when the caller sets it).

option(PS3TC_REGRESSION_HOST_STUB "Build with host stubs for CI syntax/link coverage" OFF)

if(PS3TC_REGRESSION_HOST_STUB)
    message(STATUS "task-clean-start: skipped under PS3TC_REGRESSION_HOST_STUB")
    return()
endif()

set(_out "${CMAKE_CURRENT_BINARY_DIR}/task-clean-start")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../samples/spurs/task-clean-start" "${_out}")

add_custom_target(task-clean-start-stage ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_PROPERTY:task-clean-start,PS3_SELF_OUTPUT_DIRECTORY>/task-clean-start.fake.self"
            "${CMAKE_CURRENT_SOURCE_DIR}/task-clean-start.fake.self"
    DEPENDS task-clean-start
    COMMENT "task-clean-start: staging the program"
    VERBATIM)

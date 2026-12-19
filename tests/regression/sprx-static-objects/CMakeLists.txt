cmake_minimum_required(VERSION 3.20)

project(sprx_static_objects_regression C CXX)

# Builds samples/sprx/static-objects (constructors and destructors of static
# objects in a module) and stages each loader next to the
# module it needs: a .fake.self loads the .fake.sprx.

option(PS3TC_REGRESSION_HOST_STUB "Build with host stubs for CI syntax/link coverage" OFF)

if(PS3TC_REGRESSION_HOST_STUB)
    message(STATUS "sprx-static-objects: skipped under PS3TC_REGRESSION_HOST_STUB")
    return()
endif()

set(_sample "${CMAKE_CURRENT_SOURCE_DIR}/../../../samples/sprx/static-objects")
if(NOT EXISTS "${_sample}/CMakeLists.txt")
    message(FATAL_ERROR "sprx-static-objects: expected the sample at ${_sample}")
endif()

set(_out "${CMAKE_CURRENT_BINARY_DIR}/static-objects")
add_subdirectory("${_sample}" "${_out}")

add_custom_target(sprx-static-objects ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/static_objects.fake.sprx"
            "${CMAKE_CURRENT_SOURCE_DIR}/static_objects.fake.sprx"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/static-objects-loader.fake.self"
            "${CMAKE_CURRENT_SOURCE_DIR}/sprx-static-objects.fake.self"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/static_objects_lp64.fake.sprx"
            "${CMAKE_CURRENT_SOURCE_DIR}/static_objects_lp64.fake.sprx"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/static-objects-loader_lp64.fake.self"
            "${CMAKE_CURRENT_SOURCE_DIR}/sprx-static-objects-lp64.fake.self"
    DEPENDS static_objects static_objects_lp64
            static-objects-loader static-objects-loader_lp64
    COMMENT "sprx-static-objects: staging the modules beside their loaders"
    VERBATIM)

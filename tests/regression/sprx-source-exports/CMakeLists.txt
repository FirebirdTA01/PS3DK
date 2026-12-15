cmake_minimum_required(VERSION 3.20)

project(sprx_source_exports_regression C CXX)

# Builds samples/sprx/source-exports (exports declared in source, import
# archives made from the built module) and stages each loader next to the
# module it needs: a .fake.self loads the .fake.sprx.

option(PS3TC_REGRESSION_HOST_STUB "Build with host stubs for CI syntax/link coverage" OFF)

if(PS3TC_REGRESSION_HOST_STUB)
    message(STATUS "sprx-source-exports: skipped under PS3TC_REGRESSION_HOST_STUB")
    return()
endif()

set(_sample "${CMAKE_CURRENT_SOURCE_DIR}/../../../samples/sprx/source-exports")
if(NOT EXISTS "${_sample}/CMakeLists.txt")
    message(FATAL_ERROR "sprx-source-exports: expected the sample at ${_sample}")
endif()

set(_out "${CMAKE_CURRENT_BINARY_DIR}/source-exports")
add_subdirectory("${_sample}" "${_out}")

add_custom_target(sprx-source-exports ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/source_exports.fake.sprx"
            "${CMAKE_CURRENT_SOURCE_DIR}/source_exports.fake.sprx"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/source-exports-loader.fake.self"
            "${CMAKE_CURRENT_SOURCE_DIR}/sprx-source-exports.fake.self"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/source_exports_lp64.fake.sprx"
            "${CMAKE_CURRENT_SOURCE_DIR}/source_exports_lp64.fake.sprx"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_out}/source-exports-loader_lp64.fake.self"
            "${CMAKE_CURRENT_SOURCE_DIR}/sprx-source-exports-lp64.fake.self"
    DEPENDS source_exports source_exports_lp64
            source-exports-loader source-exports-loader_lp64
    COMMENT "sprx-source-exports: staging the modules beside their loaders"
    VERBATIM)

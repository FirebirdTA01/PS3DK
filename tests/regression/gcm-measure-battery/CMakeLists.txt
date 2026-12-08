# gcm-measure-battery: every cellGcm<X>Measure / <X>MeasureSize against the
# words X writes (no RSX), in both ABIs.
cmake_minimum_required(VERSION 3.20)

project(gcm_measure_battery_regression C)

option(PS3TC_REGRESSION_HOST_STUB "Build with host stubs for CI syntax/link coverage" OFF)

if(PS3TC_REGRESSION_HOST_STUB)
    # The probe is about what the PPU gcm library emits; nothing to check on a host.
    message(STATUS "gcm-measure-battery: skipped under PS3TC_REGRESSION_HOST_STUB")
    return()
endif()

include(ps3-self)

foreach(abi ilp32 lp64)
    set(t gcm-measure-battery-${abi})
    add_executable(${t} main.c)
    target_compile_options(${t} PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(${t} PRIVATE gcm_cmd gcm_sys rt lv2)
    if(abi STREQUAL "lp64")
        target_compile_options(${t} PRIVATE -mlp64)
        target_link_options(${t} PRIVATE -mlp64)
    endif()
    ps3_add_self(${t})
endforeach()

# The same battery against the debug-checked library: run_debug() checks that
# a check callback cannot reenter a Measure.
add_executable(gcm-measure-battery-dbg main.c)
target_compile_options(gcm-measure-battery-dbg PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(gcm-measure-battery-dbg PRIVATE CELL_GCM_DEBUG)
target_link_libraries(gcm-measure-battery-dbg PRIVATE gcm_cmddbg gcm_sys rt lv2)
ps3_add_self(gcm-measure-battery-dbg)

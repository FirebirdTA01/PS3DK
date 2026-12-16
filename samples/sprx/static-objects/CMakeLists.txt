cmake_minimum_required(VERSION 3.20)
project(sample-sprx-static-objects C CXX)

include(ps3-self)

# In-tree builds use the repository's SDK headers, also with an older SDK.
get_filename_component(_repo_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
if(IS_DIRECTORY "${_repo_root}/sdk/include")
    include_directories(SYSTEM "${_repo_root}/sdk/include")
endif()

# One module and one loader per ABI.
foreach(_abi ilp32 lp64)
    set(_sfx "")
    set(_flag "")
    if(_abi STREQUAL "lp64")
        set(_sfx "_lp64")
        set(_flag -mlp64)
    endif()

    add_executable(static_objects${_sfx} module/module.cpp)
    target_include_directories(static_objects${_sfx} PRIVATE include)
    target_compile_options(static_objects${_sfx} PRIVATE ${_flag})
    target_link_options(static_objects${_sfx} PRIVATE ${_flag})
    ps3_add_prx(static_objects${_sfx}
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/static_objects${_sfx}.prx"
        RUNTIME SIGN)

    ps3_prx_stub_library(objects${_sfx}_stub
        MODULE static_objects${_sfx} LIBRARY objects ABI ${_abi})

    add_executable(static-objects-loader${_sfx} loader/main.c)
    target_compile_features(static-objects-loader${_sfx} PRIVATE c_std_11)
    target_include_directories(static-objects-loader${_sfx} PRIVATE include)
    target_compile_definitions(static-objects-loader${_sfx} PRIVATE
        MODULE_STEM="static_objects${_sfx}")
    target_compile_options(static-objects-loader${_sfx} PRIVATE ${_flag})
    target_link_options(static-objects-loader${_sfx} PRIVATE ${_flag})
    target_link_libraries(static-objects-loader${_sfx} PRIVATE
        objects${_sfx}_stub rt lv2)
    ps3_add_self(static-objects-loader${_sfx}
        OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

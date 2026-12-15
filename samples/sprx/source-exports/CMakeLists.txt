cmake_minimum_required(VERSION 3.20)
project(sample-sprx-source-exports C CXX)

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

    add_executable(source_exports${_sfx} module/math.c module/state.cpp)
    target_include_directories(source_exports${_sfx} PRIVATE include)
    target_compile_options(source_exports${_sfx} PRIVATE ${_flag})
    target_link_options(source_exports${_sfx} PRIVATE ${_flag})
    ps3_add_prx(source_exports${_sfx}
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/source_exports${_sfx}.prx"
        SIGN)

    # Import archives, one per library, made from the built module.
    ps3_prx_stub_library(src_math${_sfx}_stub
        MODULE source_exports${_sfx} LIBRARY src_math ABI ${_abi})
    ps3_prx_stub_library(src_state${_sfx}_stub
        MODULE source_exports${_sfx} LIBRARY src_state ABI ${_abi})

    add_executable(source-exports-loader${_sfx} loader/main.c)
    target_compile_features(source-exports-loader${_sfx} PRIVATE c_std_11)
    target_include_directories(source-exports-loader${_sfx} PRIVATE include)
    target_compile_definitions(source-exports-loader${_sfx} PRIVATE
        MODULE_STEM="source_exports${_sfx}")
    target_compile_options(source-exports-loader${_sfx} PRIVATE ${_flag})
    target_link_options(source-exports-loader${_sfx} PRIVATE ${_flag})
    target_link_libraries(source-exports-loader${_sfx} PRIVATE
        src_math${_sfx}_stub src_state${_sfx}_stub rt lv2)
    ps3_add_self(source-exports-loader${_sfx}
        OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

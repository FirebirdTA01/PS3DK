# Add the loader hook once, even if the compatibility include and the
# toolchain refer to different copies of this module.
get_property(_ps3dk_try GLOBAL PROPERTY IN_TRY_COMPILE)
get_property(_ps3dk_registered GLOBAL PROPERTY _ps3dk_hook_registered)
if(_ps3dk_try OR _ps3dk_registered)
    return()
endif()
set_property(GLOBAL PROPERTY _ps3dk_hook_registered TRUE)

set(_ps3dk_inject_dir "${CMAKE_CURRENT_LIST_DIR}")
set(_ps3dk_files hook/ps3dk_run_hook.c hook/ps3dk_run_hook.h hook/ps3dk_run_appfs.c
    common/prn_net.c common/prn_sha256.c common/prn_hmac.c)
# Only legacy, externally supplied test providers may lack direct exit support.
if(PS3_LOADER_HOOK OR NOT PS3DK_RUN_HOOK_DIR)
    list(APPEND _ps3dk_files hook/ps3dk_run_exit.c hook/exit_gate.h hook/exit_journal.h
        common/prn_net.h common/prn_sha256.h common/prn_hmac.h common/ps3dk_run_proto.h)
endif()
if(NOT PS3DK_RUN_HOOK_DIR)
    get_filename_component(PS3DK_RUN_HOOK_DIR "${CMAKE_CURRENT_LIST_DIR}/../tools/ps3dk-run" ABSOLUTE)
endif()
foreach(file IN LISTS _ps3dk_files)
    if(NOT EXISTS "${PS3DK_RUN_HOOK_DIR}/${file}")
        message(FATAL_ERROR "PS3_LOADER_HOOK: missing ${PS3DK_RUN_HOOK_DIR}/${file}")
    endif()
endforeach()
if(NOT EXISTS "${_ps3dk_inject_dir}/ps3-loader-main.c")
    message(FATAL_ERROR "PS3_LOADER_HOOK: missing ${_ps3dk_inject_dir}/ps3-loader-main.c")
endif()

# The hook is C even in a C++-only project.
enable_language(C)

# Keep object paths short on Windows. Track the originals so that a
# change to the installed hook refreshes the copies on the next build.
foreach(part hook common)
    file(GLOB inputs "${PS3DK_RUN_HOOK_DIR}/${part}/*.c" "${PS3DK_RUN_HOOK_DIR}/${part}/*.h")
    foreach(input IN LISTS inputs)
        get_filename_component(name "${input}" NAME)
        configure_file("${input}" "${CMAKE_BINARY_DIR}/run-hook/${part}/${name}" COPYONLY)
    endforeach()
endforeach()

function(_ps3dk_inject_in_target t)
    set(hook "${CMAKE_BINARY_DIR}/run-hook")
    get_target_property(sources ${t} SOURCES)
    set(cxx 0)
    foreach(s ${sources})
        if(s MATCHES "\\.(cpp|cc|cxx|C)$")
            set(cxx 1)
        endif()
    endforeach()
    if(cxx)
        set(wrapper "${CMAKE_BINARY_DIR}/run-hook/hook_main_${t}.cpp")
    else()
        set(wrapper "${CMAKE_BINARY_DIR}/run-hook/hook_main_${t}.c")
    endif()
    configure_file("${_ps3dk_inject_dir}/ps3-loader-main.c" "${wrapper}" COPYONLY)
    set(loader_sources "${wrapper}"
        "${hook}/hook/ps3dk_run_hook.c"
        "${hook}/hook/ps3dk_run_appfs.c"
        "${hook}/common/prn_net.c"
        "${hook}/common/prn_sha256.c"
        "${hook}/common/prn_hmac.c")
    # Older external hook providers only handle exits through newlib.
    if(EXISTS "${PS3DK_RUN_HOOK_DIR}/hook/ps3dk_run_exit.c")
        list(APPEND loader_sources "${hook}/hook/ps3dk_run_exit.c")
        target_link_options(${t} PRIVATE "-Wl,--wrap=sysProcessExit,--wrap=sys_process_exit")
    endif()
    target_sources(${t} PRIVATE ${loader_sources})
    # Loader entry and transport can run before profiler registration or
    # after teardown. Keep them outside application function observation.
    foreach(s IN LISTS loader_sources)
        set_property(SOURCE "${s}" TARGET_DIRECTORY ${t}
                     APPEND PROPERTY COMPILE_OPTIONS -fno-instrument-functions)
    endforeach()
    target_include_directories(${t} PRIVATE "${hook}/hook")
    # libnet loads its sysmodule through the sysmodule stubs.  Appended to the target's own property, not
    # through target_link_libraries: called from the top-level walk, that would resolve the names in the top
    # directory (CMP0079), where a net or sysmodule_stub target defined in the sample's subdirectory is not
    # visible; property entries resolve in the target's own directory.
    set_property(TARGET ${t} APPEND PROPERTY LINK_LIBRARIES net sysmodule_stub)
    # The application's data from the host (ps3dk-run --app-home; docs/design/ps3dk-run-app-data.md): the hook's
    # file layer wraps these calls.  Outside a loader run, or without --app-home, every wrapper passes straight
    # through.  The fs and game stubs are linked so the wrappers' __real_ references resolve in every application.
    set(_ps3dk_appfs_wraps
        cellFsOpen cellFsRead cellFsClose cellFsLseek cellFsFstat cellFsStat cellFsOpendir cellFsReaddir cellFsClosedir
        cellGameContentPermit
        __librt_open_r __librt_read_r __librt_close_r __librt_lseek_r __librt_lseek64_r __librt_fstat_r
        __librt_fstat64_r __librt_stat_r __librt_stat64_r __librt_opendir_r __librt_readdir_r __librt_readdir_r_r
        __librt_closedir_r __librt_rewinddir_r __librt_seekdir_r __librt_telldir_r)
    foreach(w IN LISTS _ps3dk_appfs_wraps)
        target_link_options(${t} PRIVATE "-Wl,--wrap=${w}")
    endforeach()
    target_link_options(${t} PRIVATE "-Wl,--wrap=main")
    set_property(TARGET ${t} APPEND PROPERTY LINK_LIBRARIES fs_stub sysutil_game_stub)
    set_property(TARGET ${t} PROPERTY _ps3dk_hooked TRUE)
endfunction()

function(_ps3dk_inject_count)
    get_property(n GLOBAL PROPERTY _ps3dk_inject_count)
    math(EXPR n "${n} + 1")
    set_property(GLOBAL PROPERTY _ps3dk_inject_count "${n}")
endfunction()

function(_ps3dk_inject_run_hook_dir dir)
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t ${targets})
        get_target_property(type ${t} TYPE)
        if(NOT type STREQUAL "EXECUTABLE")
            continue()
        endif()
        get_target_property(prx ${t} _ps3dk_prx)
        if(prx)
            if(t IN_LIST PS3DK_RUN_HOOK_TARGETS)
                message(FATAL_ERROR "PS3DK_RUN_HOOK_TARGETS names a PRX module: ${t}")
            endif()
            set_property(GLOBAL PROPERTY _ps3dk_inject_has_prx TRUE)
            continue()
        endif()
        if(PS3DK_RUN_HOOK_TARGETS AND NOT t IN_LIST PS3DK_RUN_HOOK_TARGETS)
            continue()
        endif()
        get_target_property(hooked ${t} _ps3dk_hooked)
        if(hooked)
            continue()   # never twice (one renamed main, one injected main)
        endif()
        _ps3dk_inject_in_target(${t})
        _ps3dk_inject_count()
        message(STATUS "run-hook-inject: hook linked into ${t}")
    endforeach()
endfunction()

function(_ps3dk_inject_walk_subdirs dir)
    # SUBDIRECTORIES lists source directories, and a DIRECTORY lookup by source path always finds the first
    # add_subdirectory of that directory: a second instance (the same source with another binary directory)
    # cannot be reached, so its executables would go unhooked.  Refuse that layout instead.
    get_property(seen GLOBAL PROPERTY _ps3dk_inject_seen)
    if(dir IN_LIST seen)
        message(FATAL_ERROR "run-hook-inject.cmake: ${dir} is added more than once (add_subdirectory with "
            "different binary directories); hooking that layout is not supported")
    endif()
    set_property(GLOBAL APPEND PROPERTY _ps3dk_inject_seen "${dir}")
    get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    _ps3dk_inject_run_hook_dir("${dir}")
    foreach(s IN LISTS subdirs)
        _ps3dk_inject_walk_subdirs("${s}")
    endforeach()
endfunction()

# Deferred calls run in the order they are scheduled, after the sample's CMakeLists.txt is read, so by the
# time _ps3dk_inject_check runs the walk below has counted every executable of the whole tree.
function(_ps3dk_inject_check)
    # Every name PS3DK_RUN_HOOK_TARGETS lists must exist and be an executable, hooked or not: a misspelled
    # name or a library would otherwise be silently skipped while the real targets go to the console fine.
    set(missing "")
    set(not_an_executable "")
    foreach(t IN LISTS PS3DK_RUN_HOOK_TARGETS)
        if(NOT TARGET ${t})
            list(APPEND missing "${t}")
        else()
            get_target_property(type ${t} TYPE)
            if(NOT type STREQUAL "EXECUTABLE")
                list(APPEND not_an_executable "${t}")
            endif()
        endif()
    endforeach()
    if(missing)
        message(FATAL_ERROR "run-hook-inject.cmake: PS3DK_RUN_HOOK_TARGETS names a target that does not exist: "
            "${missing} (check the spelling and that every add_subdirectory of the sample was configured)")
    endif()
    if(not_an_executable)
        message(FATAL_ERROR "run-hook-inject.cmake: PS3DK_RUN_HOOK_TARGETS names a target that is not an executable: "
            "${not_an_executable}")
    endif()
    get_property(count GLOBAL PROPERTY _ps3dk_inject_count)
    if(count GREATER 0)
        message(STATUS "run-hook-inject: hook linked into ${count} target(s)")
        return()
    endif()
    get_property(has_prx GLOBAL PROPERTY _ps3dk_inject_has_prx)
    if(has_prx AND NOT PS3DK_RUN_HOOK_TARGETS)
        message(STATUS "PS3_LOADER_HOOK: PRX-only project, no PPU program to hook")
        return()
    endif()
    # A project where nothing gets hooked would configure and build silently and send an unhooked SELF to
    # the console; fail at configure time instead.
    message(FATAL_ERROR "run-hook-inject.cmake: no executable target found")
endfunction()

set_property(GLOBAL PROPERTY _ps3dk_inject_count 0)
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _ps3dk_inject_walk_subdirs "${CMAKE_SOURCE_DIR}")
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _ps3dk_inject_check)

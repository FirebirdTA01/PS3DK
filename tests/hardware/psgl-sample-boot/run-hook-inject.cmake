# Links the ps3dk-run protocol-2 run hook into an unmodified sample.
#
# Configure a sample with
#   -DCMAKE_PROJECT_INCLUDE=<this file> [-DPS3DK_RUN_HOOK_DIR=<dir>] [-DPS3DK_RUN_HOOK_TARGETS=<t1;t2>]
# where <dir> holds hook/ and common/ (default: this repository's
# tools/ps3dk-run).  At the end of the sample's CMakeLists.txt, every executable
# target of the source tree, however deep its add_subdirectory, gets:
#   - its own sources compiled with main renamed to ps3dk_sample_main;
#   - hook_main.c (or .cpp for a C++ sample) as the new main, which starts
#     the hook and then calls the sample's main with the remaining argv;
#   - the hook sources, libnet and the sysmodule stubs.
# -DPS3DK_RUN_HOOK_TARGETS=<t1;t2> limits the hook to exactly those targets
# (a PRX module is an EXECUTABLE to CMake too, ps3_add_prx, and must not get
# the hook or a main); a name that matches no executable fails the configure.
# The sample's sources are not changed.  Without the loader's marker in argv
# the hook stays inert, so the same SELF also boots in RPCS3.
# tools/ps3dk-run/hook-check.py (or hook-check.ps1) checks a built SELF actually carries the hook.
include_guard(GLOBAL)
if(NOT PS3DK_RUN_HOOK_DIR)
    get_filename_component(PS3DK_RUN_HOOK_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../tools/ps3dk-run" ABSOLUTE)
endif()
if(NOT EXISTS "${PS3DK_RUN_HOOK_DIR}/hook/ps3dk_run_hook.c")
    message(FATAL_ERROR "run-hook-inject.cmake: no hook/ps3dk_run_hook.c in ${PS3DK_RUN_HOOK_DIR}")
endif()

# The hook is C; C++-only samples need the language too.
enable_language(C)

set(_ps3dk_inject_dir "${CMAKE_CURRENT_LIST_DIR}")

function(_ps3dk_inject_in_target t)
    # Compile the hook from a copy in the build tree: objects of sources
    # outside the project get paths long enough to break the Windows limit.
    set(hook "${CMAKE_BINARY_DIR}/run-hook")
    file(COPY "${PS3DK_RUN_HOOK_DIR}/hook" "${PS3DK_RUN_HOOK_DIR}/common"
         DESTINATION "${hook}")
    get_target_property(sources ${t} SOURCES)
    set(cxx 0)
    foreach(s ${sources})
        if(s MATCHES "\\.(cpp|cc|cxx)$")
            set(cxx 1)
        endif()
    endforeach()
    # The rename is a property of this target, not of its source files: a source property follows the file into
    # every target in the directory, so an excluded target sharing main.c (an ILP32 and an LP64 build of one
    # loader) would lose its main too.  The wrapper below #undefs main before defining its own; the hook
    # sources never use the token.
    target_compile_definitions(${t} PRIVATE main=ps3dk_sample_main)
    if(cxx)
        set(wrapper "${CMAKE_BINARY_DIR}/run-hook/hook_main_${t}.cpp")
    else()
        set(wrapper "${CMAKE_BINARY_DIR}/run-hook/hook_main_${t}.c")
    endif()
    configure_file("${_ps3dk_inject_dir}/hook_main.c" "${wrapper}" COPYONLY)
    set(loader_sources "${wrapper}"
        "${hook}/hook/ps3dk_run_hook.c"
        "${hook}/hook/ps3dk_run_appfs.c"
        "${hook}/common/prn_net.c"
        "${hook}/common/prn_sha256.c"
        "${hook}/common/prn_hmac.c")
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
        # -DPS3DK_RUN_HOOK_TARGETS="a;b" limits the injection to those targets: a PRX module is an EXECUTABLE to
        # CMake too (ps3_add_prx), and must not get the hook or a main.  The filter applies wherever the target
        # is defined, so a named target of an add_subdirectory project is found as well.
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
    # A project where nothing gets hooked would configure and build silently and send an unhooked SELF to
    # the console; fail at configure time instead.
    message(FATAL_ERROR "run-hook-inject.cmake: no executable target found")
endfunction()

set_property(GLOBAL PROPERTY _ps3dk_inject_count 0)
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _ps3dk_inject_walk_subdirs "${CMAKE_SOURCE_DIR}")
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _ps3dk_inject_check)

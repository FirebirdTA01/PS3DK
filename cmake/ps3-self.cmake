# PS3 Custom Toolchain — CMake helper for the PPU strip → sprxlinker
# → make_self / fself post-build pipeline.
#
# Sample usage (in a sample CMakeLists.txt):
#
#     include(ps3-self)
#
#     add_executable(my_app source/main.cpp)
#     target_link_libraries(my_app PRIVATE sysutil m)
#
#     ps3_add_self(my_app)
#
# Produces:
#     <build>/my_app             # raw unstripped .elf  (CMake's executable target)
#     <out-dir>/my_app.elf       # stripped + sprxlinker-rewritten .elf
#     <out-dir>/my_app.self      # CEX-signed (boots in RPCS3 / signed HW)
#     <out-dir>/my_app.fake.self # fake-signed (boots in CFW / ps3load)
#
# By default, <out-dir> is CMAKE_CURRENT_BINARY_DIR. SELF, PRX and PKG outputs
# stay with the build. The raw CMake executable is an intermediate; LV2 needs
# the sprxlinker post-link rewrite.
#
# Output directory override:
#   Callers can select another output directory:
#     - Per-target:   ps3_add_self(my_app OUTPUT_DIRECTORY <dir>)
#     - Project-wide: set(PS3_SELF_OUTPUT_DIRECTORY <dir>)
#   Relative paths resolve against CMAKE_CURRENT_BINARY_DIR.
#   When overridden, ps3_add_pkg automatically places .pkg and .gnpdrm.pkg
#   in the same output directory and reads the stripped .elf from there.
#
# To restore source-directory placement explicitly:
#   set(PS3_SELF_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

include_guard(GLOBAL)

# Capability read by sweep-samples.ps1 before configuring an extracted SDK.
set(PS3_PACKAGING_OUTPUT_LAYOUT "binary-v1")

# Captured once at file load so functions defined below resolve their
# default asset / template paths against the toolchain root rather
# than against the caller's CMakeLists dir.  CMAKE_CURRENT_LIST_DIR
# inside a function body evaluates lazily at the call site.
set(_PS3_SELF_CMAKE_DIR    "${CMAKE_CURRENT_LIST_DIR}")
include("${_PS3_SELF_CMAKE_DIR}/ps3-prx-identity.cmake")
get_filename_component(_PS3_TOOLCHAIN_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# -----------------------------------------------------------------------------
# One-time host-tool probe
# -----------------------------------------------------------------------------
if(NOT _PS3_SELF_TOOLS_PROBED)
    set(_PS3_SELF_TOOLS_PROBED TRUE)

    set(_ps3_self_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_self_exe ".exe")
    endif()

    # Locate the four host tools.  $PS3DEV/bin (Linux native install)
    # is checked first; $PS3DK/bin (Windows release zip) is the
    # fallback.  NO_DEFAULT_PATH is critical here — sprxlinker /
    # make_self / fself are not standard system binaries, and a
    # find-anywhere search would just confuse diagnostics if they're
    # missing.
    foreach(tool sprxlinker make_self make_self_npdrm fself)
        find_program(PS3_TOOL_${tool}
            NAMES "${tool}${_ps3_self_exe}" "${tool}"
            PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
            NO_DEFAULT_PATH)
        if(NOT PS3_TOOL_${tool})
            message(FATAL_ERROR
                "ps3-self: required host tool '${tool}${_ps3_self_exe}' not found.\n"
                "  Searched: ${PS3DEV}/bin and ${PS3DK}/bin.\n"
                "  Run scripts/build-psl1ght.sh (Linux) or extract the Windows release zip.")
        endif()
    endforeach()
endif()

# -----------------------------------------------------------------------------
# Optional PRX host-tool probe
# -----------------------------------------------------------------------------
if(NOT _PS3_PRX_TOOLS_PROBED)
    set(_PS3_PRX_TOOLS_PROBED TRUE)

    set(_ps3_prx_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_prx_exe ".exe")
    endif()

    find_program(PS3_TOOL_prx_gen
        NAMES "prx-gen${_ps3_prx_exe}" "prx-gen"
        PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
        NO_DEFAULT_PATH)
    find_program(PS3_TOOL_nidgen
        NAMES "nidgen${_ps3_prx_exe}" "nidgen"
        PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
        NO_DEFAULT_PATH)
    find_program(PS3_TOOL_make_sprx
        NAMES "make_sprx${_ps3_prx_exe}" "make_sprx"
        PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
        NO_DEFAULT_PATH)
endif()

# -----------------------------------------------------------------------------
# One-time installed-SDK freshness probe
# -----------------------------------------------------------------------------
if(NOT _PS3_SELF_SDK_INSTALL_PROBED)
    set(_PS3_SELF_SDK_INSTALL_PROBED TRUE)

    # The advice printed by every FATAL_ERROR below.  Defined ONCE: it used
    # to be pasted at each site, and a pasted block is how the next person to
    # improve the wording updates three of eight and leaves the rest lying.
    #
    # string(CONCAT) rather than a bracket argument: bracket syntax does not
    # process escape sequences, so \n inside [[ ]] would print as the two
    # characters backslash-n instead of a line break.
    string(CONCAT _ps3_sdk_install_advice
        "\n  Source tree: run scripts/build-sdk.sh"
        "\n  Extracted release: re-extract the SDK archive -- an installed tree has"
        "\n    no sdk/ sources or build scripts to run this from.")

    # Required artifacts come from ps3-required-artifacts.txt, the single
    # source of truth shared with scripts/package-windows-release.sh's
    # payload validation.  The two lists drifted before -- the packager
    # validated only flat ppu/lib stubs while this probe also required the
    # lp64 variants, liblv2.a, librsx.a and cell/sdk_version.h -- so a
    # release could validate clean and then fail here at configure time.
    # Do not re-inline this list.
    set(_ps3_manifest_file "${_PS3_SELF_CMAKE_DIR}/ps3-required-artifacts.txt")
    if(NOT EXISTS "${_ps3_manifest_file}")
        message(FATAL_ERROR
            "ps3-self: required-artifact manifest missing: ${_ps3_manifest_file}")
    endif()
    file(STRINGS "${_ps3_manifest_file}" _ps3_sdk_core_lines REGEX "^sdk_core[ 	]+")
    if(NOT _ps3_sdk_core_lines)
        message(FATAL_ERROR
            "ps3-self: no sdk_core entries parsed from ${_ps3_manifest_file}")
    endif()
    foreach(_line IN LISTS _ps3_sdk_core_lines)
        string(REGEX REPLACE "^sdk_core[ 	]+" "" _rel "${_line}")
        string(STRIP "${_rel}" _rel)
        if(NOT EXISTS "${PS3DK}/${_rel}")
            message(FATAL_ERROR
                "ps3-self: required SDK artifact missing: ${PS3DK}/${_rel}"
                "${_ps3_sdk_install_advice}")
        endif()
    endforeach()

    # Stub aliases, checked on EVERY host.  sdk/Makefile installs them as
    # symlinks; the Windows packager materializes them into real copies because
    # Explorer and 7-Zip cannot restore NTFS symlinks.  Accept either shape here
    # -- the Unix block below additionally enforces strict symlink semantics for
    # source-tree installs.  Before this ran on Windows, a broken alias produced
    # a bare ld error with nothing pointing at the cause.
    file(STRINGS "${_ps3_manifest_file}" _ps3_alias_lines REGEX "^alias[ 	]+")
    foreach(_line IN LISTS _ps3_alias_lines)
        string(REGEX REPLACE "^alias[ 	]+" "" _row "${_line}")
        string(REGEX MATCH "^[^ 	]+" _rel "${_row}")
        string(REGEX REPLACE "^[^ 	]+[ 	]+" "" _tgt "${_row}")
        string(STRIP "${_tgt}" _tgt)
        get_filename_component(_adir "${PS3DK}/${_rel}" DIRECTORY)
        if(NOT EXISTS "${PS3DK}/${_rel}")
            message(FATAL_ERROR
                "ps3-self: required stub alias missing: ${PS3DK}/${_rel} (expected ${_tgt})"
                "  Reinstall the SDK, or re-extract the release zip.")
        endif()
        # SHA-compare unconditionally rather than skipping symlinks: file(SHA256)
        # reads THROUGH a symlink, so one code path covers the packaged copy, a
        # correct symlink, AND a symlink pointing at the wrong file -- which an
        # IS_SYMLINK early-out would have waved through.  The Unix block below
        # separately enforces that source-tree installs use real symlinks.
        if(NOT EXISTS "${_adir}/${_tgt}")
            message(FATAL_ERROR
                "ps3-self: stub alias target missing: ${_adir}/${_tgt}")
        endif()
        file(SHA256 "${PS3DK}/${_rel}" _ps3_alias_sha)
        file(SHA256 "${_adir}/${_tgt}" _ps3_target_sha)
        if(NOT _ps3_alias_sha STREQUAL _ps3_target_sha)
            message(FATAL_ERROR
                "ps3-self: stub alias ${_rel} does not match its target ${_tgt}."
                "  Expected a symlink to it or a byte-identical copy.  A ~17-byte alias"
                "  here means the zip was extracted by a tool that could not restore"
                "  symlinks; re-extract with the packaged release, or reinstall the SDK.")
        endif()
    endforeach()

    if(CMAKE_HOST_UNIX)
        set(_ps3_manifest "${PS3DK}/.ps3dk-install-manifest")
        if(NOT EXISTS "${_ps3_manifest}")
            message(FATAL_ERROR
                "ps3-self: SDK install manifest missing: ${_ps3_manifest}\n"
                "${_ps3_sdk_install_advice}")
        endif()

        execute_process(
            COMMAND "${_PS3_TOOLCHAIN_ROOT}/scripts/version.sh" --format=plain
            WORKING_DIRECTORY "${_PS3_TOOLCHAIN_ROOT}"
            OUTPUT_VARIABLE _ps3_expected_version
            OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE _ps3_version_rc)
        if(NOT _ps3_version_rc EQUAL 0)
            message(FATAL_ERROR "ps3-self: failed to compute source SDK version")
        endif()

        if(NOT EXISTS "${PS3DK}/VERSION")
            message(FATAL_ERROR
                "ps3-self: SDK VERSION marker missing: ${PS3DK}/VERSION\n"
                "${_ps3_sdk_install_advice}")
        endif()
        file(READ "${PS3DK}/VERSION" _ps3_installed_version)
        string(STRIP "${_ps3_installed_version}" _ps3_installed_version)
        if(NOT _ps3_installed_version STREQUAL _ps3_expected_version)
            message(FATAL_ERROR
                "ps3-self: stale SDK install.\n"
                "  source:    ${_ps3_expected_version}\n"
                "  installed: ${_ps3_installed_version}\n"
                "${_ps3_sdk_install_advice}")
        endif()

        set(_ps3_source_video_header "${_PS3_TOOLCHAIN_ROOT}/sdk/include/sysutil/video.h")
        set(_ps3_installed_video_header "${PS3DK}/ppu/include/sysutil/video.h")
        foreach(path "${_ps3_source_video_header}" "${_ps3_installed_video_header}")
            if(NOT EXISTS "${path}")
                message(FATAL_ERROR
                    "ps3-self: required SDK header missing: ${path}\n"
                    "${_ps3_sdk_install_advice}")
            endif()
        endforeach()
        file(SHA256 "${_ps3_source_video_header}" _ps3_source_video_sha)
        file(SHA256 "${_ps3_installed_video_header}" _ps3_installed_video_sha)
        if(NOT _ps3_source_video_sha STREQUAL _ps3_installed_video_sha)
            message(FATAL_ERROR
                "ps3-self: stale sysutil/video.h in SDK install.\n"
                "  source:    ${_ps3_source_video_sha}\n"
                "  installed: ${_ps3_installed_video_sha}\n"
                "${_ps3_sdk_install_advice}")
        endif()


        # Source-tree installs are strict: the aliases must be real symlinks
        # pointing at their target, which is what sdk/Makefile installs.  The
        # host-agnostic block above already accepted a byte-identical copy,
        # which is what a Windows package legitimately ships.
        foreach(_line IN LISTS _ps3_alias_lines)
            string(REGEX REPLACE "^alias[ 	]+" "" _row "${_line}")
            string(REGEX MATCH "^[^ 	]+" _rel "${_row}")
            string(REGEX REPLACE "^[^ 	]+[ 	]+" "" _tgt "${_row}")
            string(STRIP "${_tgt}" _tgt)
            if(NOT IS_SYMLINK "${PS3DK}/${_rel}")
                message(FATAL_ERROR
                    "ps3-self: ${PS3DK}/${_rel} must be a symlink to ${_tgt}"
                    "${_ps3_sdk_install_advice}")
            endif()
            file(READ_SYMLINK "${PS3DK}/${_rel}" _ps3_alias_target)
            if(NOT _ps3_alias_target STREQUAL "${_tgt}")
                message(FATAL_ERROR
                    "ps3-self: ${PS3DK}/${_rel} points to ${_ps3_alias_target}, expected ${_tgt}"
                    "${_ps3_sdk_install_advice}")
            endif()
        endforeach()
    endif()
endif()

# -----------------------------------------------------------------------------
# Rebuild everything once when the installed SDK changes
# -----------------------------------------------------------------------------
# The release packager stamps every SDK file with the commit time minus a day,
# so after an upgrade the new headers are OLDER than the objects already built:
# ninja/make kept objects compiled against the previous SDK and the link mixed
# ABIs (v0.15.0 changed uint32_t's C++ mangling).  No timestamp can signal an
# upgrade, $PS3DK/VERSION included, so compare CONTENT instead: every build
# rewrites ps3dk_sdk_stamp.h from $PS3DK/VERSION with copy_if_different, and
# every C/C++ compile force-includes it.  The header's timestamp changes only
# when the SDK version text does, and the compilers' own dependency files then
# rebuild every object exactly once.  (A tree configured before this existed
# still needs one clean build.)
if(NOT _PS3_SDK_STAMP_DONE AND DEFINED PS3DK AND EXISTS "${PS3DK}/VERSION")
    set(_PS3_SDK_STAMP_DONE TRUE)
    set(_ps3_stamp        "${CMAKE_BINARY_DIR}/ps3dk_sdk_stamp.h")
    set(_ps3_stamp_script "${CMAKE_BINARY_DIR}/ps3dk_sdk_stamp.cmake")
    file(WRITE "${_ps3_stamp_script}"
        "file(READ \"${PS3DK}/VERSION\" v)\n"
        "string(STRIP \"\${v}\" v)\n"
        "file(WRITE \"${_ps3_stamp}.tmp\" \"/* generated: the PS3DK this tree was built against */\\n#define __PS3DK_BUILT_AGAINST__ \\\"\${v}\\\"\\n\")\n"
        "execute_process(COMMAND \"\${CMAKE_COMMAND}\" -E copy_if_different \"${_ps3_stamp}.tmp\" \"${_ps3_stamp}\" RESULT_VARIABLE rc)\n"
        "file(REMOVE \"${_ps3_stamp}.tmp\")\n"
        "if(NOT rc EQUAL 0)\n"
        "  message(FATAL_ERROR \"ps3-self: could not update ${_ps3_stamp} (\${rc}); a stale stamp would keep objects built against another SDK\")\n"
        "endif()\n")
    # Exists before the first compile, and is refreshed before every build.
    # Fail closed: a stamp that could not be written must stop the build.
    execute_process(COMMAND "${CMAKE_COMMAND}" -P "${_ps3_stamp_script}"
        RESULT_VARIABLE _ps3_stamp_rc)
    if(NOT _ps3_stamp_rc EQUAL 0 OR NOT EXISTS "${_ps3_stamp}")
        message(FATAL_ERROR "ps3-self: could not create ${_ps3_stamp}")
    endif()
    add_custom_target(ps3dk_sdk_stamp
        COMMAND "${CMAKE_COMMAND}" -P "${_ps3_stamp_script}"
        BYPRODUCTS "${_ps3_stamp}"
        COMMENT "Checking the installed PS3DK version")
    # Every target that compiles force-includes the stamp and refreshes it
    # first.  Done per TARGET, walking the whole tree at the end of the
    # top-level directory: directory-scoped flags would miss the parent and
    # sibling directories whenever this file is first included from a
    # subdirectory (include_guard makes that first include the only one).
    # The joined -include<path> form is one argument, so CMake's option
    # de-duplication cannot merge it with a project's own -include.
    # Assembly is not stamped: gcc applies -include only to preprocessed C
    # and C++.  A target created by a DIFFERENT deferred call scheduled after
    # this one is not covered.
    function(_ps3_sdk_stamp_attach dir stamp)
        get_property(_targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
        foreach(_t IN LISTS _targets)
            get_target_property(_type ${_t} TYPE)
            if(_type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
                target_compile_options(${_t} PRIVATE
                    "$<$<COMPILE_LANGUAGE:C,CXX>:-include${stamp}>")
                add_dependencies(${_t} ps3dk_sdk_stamp)
            endif()
        endforeach()
        get_property(_subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
        foreach(_d IN LISTS _subdirs)
            _ps3_sdk_stamp_attach("${_d}" "${stamp}")
        endforeach()
    endfunction()
    # EVAL, because a deferred call expands its arguments when it RUNS, at the
    # end of the top-level directory, where a _ps3_stamp set in a
    # subdirectory's scope no longer exists.  Bake the path in now.
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.19)
        cmake_language(EVAL CODE
            "cmake_language(DEFER DIRECTORY \"${CMAKE_SOURCE_DIR}\" CALL _ps3_sdk_stamp_attach \"${CMAKE_SOURCE_DIR}\" \"${_ps3_stamp}\")")
    endif()
endif()

# -----------------------------------------------------------------------------
# ps3_add_self(target [OUTPUT_DIRECTORY dir] [TITLE str] [APPID str] [CONTENTID str])
# -----------------------------------------------------------------------------
# TITLE, APPID and CONTENTID are accepted and dropped with a warning: they have
# no effect here, they belong to ps3_add_pkg (which reads them for the .pkg).
#
# OUTPUT_DIRECTORY overrides the destination directory for the post-build
# artefacts (.elf, .self, .fake.self). Default: CMAKE_CURRENT_BINARY_DIR.
# Relative paths resolve against CMAKE_CURRENT_BINARY_DIR.
# Project-wide default can be set via PS3_SELF_OUTPUT_DIRECTORY.
function(ps3_add_self target)
    cmake_parse_arguments(_PSA "" "TITLE;APPID;CONTENTID;OUTPUT_DIRECTORY" "" ${ARGN})

    if(_PSA_UNPARSED_ARGUMENTS)
        message(WARNING "ps3_add_self: unrecognised arguments ignored: ${_PSA_UNPARSED_ARGUMENTS}")
    endif()

    set(_psa_pkg_keywords)
    foreach(_kw TITLE APPID CONTENTID)
        if(DEFINED _PSA_${_kw})
            list(APPEND _psa_pkg_keywords ${_kw})
        endif()
    endforeach()
    if(_psa_pkg_keywords)
        string(REPLACE ";" ", " _psa_pkg_keywords "${_psa_pkg_keywords}")
        message(WARNING "ps3_add_self: ignored here: ${_psa_pkg_keywords}; pass to ps3_add_pkg instead")
    endif()

    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_add_self: target '${target}' does not exist")
    endif()

    if(_PSA_OUTPUT_DIRECTORY)
        set(_self_out_dir "${_PSA_OUTPUT_DIRECTORY}")
    elseif(PS3_SELF_OUTPUT_DIRECTORY)
        set(_self_out_dir "${PS3_SELF_OUTPUT_DIRECTORY}")
    else()
        set(_self_out_dir "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    get_filename_component(_self_out_dir "${_self_out_dir}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")

    # The unstripped .elf comes from CMake's add_executable target and
    # lives in the build dir; post-build artefacts move to the destination
    # directory (default CMAKE_CURRENT_BINARY_DIR; override per-call with
    # OUTPUT_DIRECTORY or globally with PS3_SELF_OUTPUT_DIRECTORY).
    set(_elf       "$<TARGET_FILE:${target}>")
    set(_stripped  "${_self_out_dir}/${target}.elf")
    set(_self      "${_self_out_dir}/${target}.self")
    set(_fake_self "${_self_out_dir}/${target}.fake.self")

    # LP64 call sites get their TOC restore from the sprxlinker post-link pass,
    # which finds them by stub shape, so the `--lp64` flag it is passed is a
    # no-op kept for compatibility with legacy build rules. Still, every LP64
    # executable is post-linked with it: the LP64 toolchain file sets that
    # globally, and a target that opts into LP64 itself (-mlp64 in its link
    # options, under the ILP32 toolchain file) gets it here.
    set(_sprx_lp64 "")
    if(NOT "--lp64" IN_LIST PS3_SPRXLINKER_FLAGS)
        set(_sprx_lp64 "$<$<IN_LIST:-mlp64,$<TARGET_PROPERTY:${target},LINK_OPTIONS>>:--lp64>")
    endif()

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_self_out_dir}"
        COMMAND "${CMAKE_STRIP}" "${_elf}" -o "${_stripped}"
        COMMAND "${PS3_TOOL_sprxlinker}" ${PS3_SPRXLINKER_FLAGS} ${_sprx_lp64} "${_stripped}"
        COMMAND "${PS3_TOOL_make_self}"  "${_stripped}" "${_self}"
        COMMAND "${PS3_TOOL_fself}"      "${_stripped}" "${_fake_self}"
        BYPRODUCTS "${_stripped}" "${_self}" "${_fake_self}"
        COMMENT "ps3-self: ${target}.{self,fake.self}"
        # Drops the empty result of the --lp64 expression for ILP32 targets;
        # without it sprxlinker receives a literal "" argument.
        COMMAND_EXPAND_LISTS
        VERBATIM)

    set_property(TARGET ${target} PROPERTY PS3_SELF_OUTPUT_DIRECTORY "${_self_out_dir}")
endfunction()

# -----------------------------------------------------------------------------
# ps3_add_debug_rpcs3(target [GDB_SERVER host:port] [BREAK symbol])
# -----------------------------------------------------------------------------
# Debug a ps3_add_self() target in RPCS3 with the SDK's GDB.
#
# Writes <out-dir>/<target>.gdbinit, which loads the UNSTRIPPED executable
# (symbols and DWARF; the .elf beside the SELF is stripped), connects to
# RPCS3's GDB server and sets a breakpoint (default: main), and adds a
# `debug-<target>` build target that runs scripts/ps3dk-debug-rpcs3 on the
# target's .fake.self. The launcher boots RPCS3 with a per-run copy of its
# configuration (PPU interpreter, GDB server address); the shared RPCS3
# configuration is never modified. RPCS3 only honours breakpoints with the
# PPU interpreter, has no detach and debugs PPU threads only; see
# docs/debugging-rpcs3.md.
function(ps3_add_debug_rpcs3 target)
    cmake_parse_arguments(_PDR "" "GDB_SERVER;BREAK" "" ${ARGN})
    if(_PDR_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "ps3_add_debug_rpcs3: unrecognised arguments: ${_PDR_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_add_debug_rpcs3: target '${target}' does not exist")
    endif()
    get_property(_out_dir TARGET ${target} PROPERTY PS3_SELF_OUTPUT_DIRECTORY)
    if(NOT _out_dir)
        message(FATAL_ERROR "ps3_add_debug_rpcs3: call ps3_add_self(${target}) first")
    endif()
    if(NOT _PDR_GDB_SERVER)
        set(_PDR_GDB_SERVER "127.0.0.1:2345")
    endif()
    if(NOT _PDR_GDB_SERVER MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+:[0-9]+$")
        message(FATAL_ERROR "ps3_add_debug_rpcs3: GDB_SERVER must be IPv4 address:port, got '${_PDR_GDB_SERVER}'")
    endif()
    if(NOT _PDR_BREAK)
        set(_PDR_BREAK "main")
    endif()

    # RPCS3 starts a command-line-booted game at once; this constructor holds
    # the program before main while the launcher's marker file exists, until
    # the .gdbinit below releases it (cmake/ps3dk-debug-wait.c).
    target_sources(${target} PRIVATE "${_PS3_TOOLCHAIN_ROOT}/cmake/ps3dk-debug-wait.c")

    set(_gdbinit   "${_out_dir}/${target}.gdbinit")
    set(_fake_self "${_out_dir}/${target}.fake.self")
    file(GENERATE OUTPUT "${_gdbinit}" CONTENT
"# Generated by ps3_add_debug_rpcs3(${target}); do not edit.
set pagination off
set confirm off
file \"$<TARGET_FILE:${target}>\"
target remote ${_PDR_GDB_SERVER}
set var __ps3dk_debug_go = 1
break ${_PDR_BREAK}
")

    if(CMAKE_HOST_WIN32)
        set(_launcher powershell -NoProfile -ExecutionPolicy Bypass
            -File "${_PS3_TOOLCHAIN_ROOT}/scripts/ps3dk-debug-rpcs3.ps1"
            -Self "${_fake_self}" -GdbInit "${_gdbinit}" -GdbServer "${_PDR_GDB_SERVER}")
    else()
        set(_launcher sh "${_PS3_TOOLCHAIN_ROOT}/scripts/ps3dk-debug-rpcs3.sh"
            --self "${_fake_self}" --gdbinit "${_gdbinit}" --gdb-server "${_PDR_GDB_SERVER}")
    endif()
    add_custom_target(debug-${target}
        COMMAND ${_launcher}
        DEPENDS ${target}
        USES_TERMINAL
        COMMENT "ps3-debug: ${target} in RPCS3 (GDB server ${_PDR_GDB_SERVER})"
        VERBATIM)
endfunction()

# -----------------------------------------------------------------------------
# ps3_add_prx(target [NAME name] [VERSION M.m] [ATTRIBUTES hex] [RUNTIME] [SIGN])
# NAME is required unless the module source declares SYS_MODULE_INFO.
# RUNTIME runs constructors of static objects before module_start, and their
# destructors after module_stop; a C++ module with static objects needs it.
# Leave it out of a plain C module, which stays smaller without it.  It does
# not add exceptions, iostreams or the heap: those need TLS, which a module
# does not have.
# EXPORTS <exports.yml> is the module's export YAML; it is recorded for
#   ps3_prx_export_roundtrip.
# OUTPUT <path> is the full output path (relative paths resolve against the
#   binary dir); OUTPUT_NAME <file> is the output file name (default
#   <target>.prx); OUTPUT_DIRECTORY <dir> is the output directory (default
#   PS3_SELF_OUTPUT_DIRECTORY, else the current binary dir).
# SIGN also emits <stem>.sprx (with make_sprx) and <stem>.fake.sprx (with
#   fself) beside the .prx.
# ps3_add_sprx(...) is an alias kept for callers that prefer the file suffix.
# -----------------------------------------------------------------------------
function(ps3_add_prx target)
    cmake_parse_arguments(_PSP "RUNTIME;SIGN" "NAME;VERSION;ATTRIBUTES;EXPORTS;OUTPUT;OUTPUT_NAME;OUTPUT_DIRECTORY" "" ${ARGN})

    if(_PSP_UNPARSED_ARGUMENTS)
        message(WARNING "ps3_add_prx: unrecognised arguments ignored: ${_PSP_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_add_prx: target '${target}' does not exist")
    endif()
    set_property(TARGET ${target} PROPERTY _ps3dk_prx TRUE)
    # NAME / VERSION / ATTRIBUTES may instead come from SYS_MODULE_INFO in the
    # module source (<sys/moduleexport.h>); prx-gen refuses a module that
    # declares neither a name here nor one in its source, and one whose
    # source and arguments disagree.
    _ps3_prx_identity_args(_psp_identity_args _PSP)
    if(NOT PS3_TOOL_prx_gen)
        message(FATAL_ERROR
            "ps3_add_prx: required host tool 'prx-gen${_ps3_prx_exe}' not found.\n"
            "  Searched: ${PS3DEV}/bin and ${PS3DK}/bin.")
    endif()
    # SIGN emits BOTH containers, mirroring ps3_add_self exactly:
    #
    #   <stem>.sprx        make_sprx  -- real-signed, pairs with <target>.self
    #   <stem>.fake.sprx   fself      -- s_flags 0x8000, pairs with <target>.fake.self
    #
    # The pairing is the point. A module's container has to match the
    # executable's: ship a real .self and its modules must be real .sprx, boot a
    # .fake.self and the modules it loads must be fake too. Emitting both means
    # a project never has to choose at configure time -- it loads whichever
    # matches how it was built, exactly as it already picks .self vs .fake.self.
    #
    # Real signing is a genuine option, not a placeholder: the retail keys have
    # been public since the 2010 ECDSA nonce-reuse disclosure, which is why
    # community CFW installs through the official updater. What is unresolved is
    # narrower -- RPCS3 rejects make_sprx's current output with
    # CELL_PRX_ERROR_UNSUPPORTED_PRX_TYPE ("Failed to decrypt file") before it
    # parses the ELF, i.e. its key table has no entry matching the container's
    # (program type, s_flags, sceversion) triple. Whether real hardware accepts
    # it is untested. See t_09bf2ec9.
    if(_PSP_SIGN AND NOT PS3_TOOL_make_sprx)
        message(FATAL_ERROR
            "ps3_add_prx: SIGN requested but 'make_sprx${_ps3_prx_exe}' was not found.\n"
            "  Searched: ${PS3DEV}/bin and ${PS3DK}/bin.")
    endif()
    if(_PSP_SIGN AND NOT PS3_TOOL_fself)
        message(FATAL_ERROR
            "ps3_add_prx: SIGN requested but 'fself${_ps3_prx_exe}' was not found.\n"
            "  Searched: ${PS3DEV}/bin and ${PS3DK}/bin.")
    endif()

    set(_prx_files ppu/lib/lv2-prx.specs ppu/lib/lv2-prx.ld ppu/lib/lv2-prx-crt.o)
    if(_PSP_RUNTIME)
        list(APPEND _prx_files ppu/lib/lv2-prx-crt-cxx.o)
    endif()
    foreach(_rel IN LISTS _prx_files)
        if(NOT EXISTS "${PS3DK}/${_rel}")
            message(FATAL_ERROR
                "ps3_add_prx: required PRX runtime artifact missing: ${PS3DK}/${_rel}\n"
                "  Run scripts/build-runtime-lv2.sh after the PRX runtime lane lands.")
        endif()
    endforeach()


    if(NOT _PS3_PRX_SKIP_LINK_FLAGS AND (CMAKE_CROSSCOMPILING OR CMAKE_C_COMPILER_ID MATCHES "GNU|Clang"))
        # lv2-prx.ld links a code segment and a separate data segment, so ld
        # has no RWX segment to warn about; a warning here is a real finding.
        target_link_options(${target} PRIVATE
            "-specs=${PS3DK}/ppu/lib/lv2-prx.specs"
            "-nostartfiles"
            "-Wl,-q"
            "-Wl,-T,${PS3DK}/ppu/lib/lv2-prx.ld")
        # lv2-prx-crt.o holds only data words and two two-instruction stubs,
        # so the ILP32 and LP64 builds of it are the same bytes; LP64 modules
        # link this one too.
        if(_PSP_RUNTIME)
            # This one holds code; -l: picks the ABI's copy.
            target_link_libraries(${target} PRIVATE "-l:lv2-prx-crt-cxx.o")
        else()
            target_link_libraries(${target} PRIVATE "${PS3DK}/ppu/lib/lv2-prx-crt.o")
        endif()
        # A module's sys_ppu_thread_create / sys_ppu_thread_exit come from
        # liblv2prx.a (no TLS, no heap), not librt's TLS-based pthread.o.
        # The toolchain file's link_libraries(rt) puts -lrt ahead of
        # everything a target adds, and lv2-prx.specs names liblv2prx only
        # after that, so put it first here; -l lets the driver pick the ABI's
        # copy from its -L list.
        get_target_property(_prx_libs ${target} LINK_LIBRARIES)
        if(NOT _prx_libs)
            set(_prx_libs "")
        endif()
        set_property(TARGET ${target} PROPERTY LINK_LIBRARIES lv2prx ${_prx_libs})
    endif()

    set(_prx_output "${_PSP_OUTPUT}")
    if(_prx_output)
        get_filename_component(_prx_output "${_prx_output}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
        get_filename_component(_prx_dir "${_prx_output}" DIRECTORY)
    else()
        set(_prx_name "${_PSP_OUTPUT_NAME}")
        if(NOT _prx_name)
            set(_prx_name "${target}.prx")
        endif()
        if(_PSP_OUTPUT_DIRECTORY)
            set(_prx_out_dir "${_PSP_OUTPUT_DIRECTORY}")
        elseif(PS3_SELF_OUTPUT_DIRECTORY)
            set(_prx_out_dir "${PS3_SELF_OUTPUT_DIRECTORY}")
        else()
            set(_prx_out_dir "${CMAKE_CURRENT_BINARY_DIR}")
        endif()
        get_filename_component(_prx_out_dir "${_prx_out_dir}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
        set(_prx_output "${_prx_out_dir}/${_prx_name}")
        set(_prx_dir "${_prx_out_dir}")
    endif()

    set(_byproducts "${_prx_output}")
    set(_sign_commands "")
    if(_PSP_SIGN)
        get_filename_component(_prx_stem "${_prx_output}" NAME_WE)
        set(_sprx_output      "${_prx_dir}/${_prx_stem}.sprx")
        set(_fake_sprx_output "${_prx_dir}/${_prx_stem}.fake.sprx")
        list(APPEND _byproducts "${_sprx_output}" "${_fake_sprx_output}")
        list(APPEND _sign_commands
            COMMAND "${PS3_TOOL_make_sprx}" "${_prx_output}" "${_sprx_output}"
            COMMAND "${PS3_TOOL_fself}"     "${_prx_output}" "${_fake_sprx_output}")
    endif()

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_prx_dir}"
        COMMAND "${PS3_TOOL_prx_gen}" build "$<TARGET_FILE:${target}>"
                -o "${_prx_output}"
                ${_psp_identity_args}
        COMMAND "${PS3_TOOL_prx_gen}" check "${_prx_output}"
        ${_sign_commands}
        BYPRODUCTS ${_byproducts}
        COMMENT "ps3-prx: ${target} -> ${_prx_output}"
        VERBATIM)

    set_property(TARGET ${target} PROPERTY PS3_PRX_OUTPUT "${_prx_output}")
    set_property(TARGET ${target} PROPERTY PS3_PRX_EXPORTS "${_PSP_EXPORTS}")
    set_property(TARGET ${target} PROPERTY PS3_SELF_OUTPUT_DIRECTORY "${_prx_dir}")
endfunction()

# -----------------------------------------------------------------------------
# ps3_prx_export_roundtrip(<target>)
#
# Proves the export round trip on a module built by ps3_add_prx: read the
# built module's export table back out with `prx-gen exports`, and check it
# describes the same library as the YAML that produced it.
#
# The comparison is deliberately NOT a text diff of the two YAMLs. An export
# table cannot carry everything a hand-written YAML holds -- archive_name and
# the C signature have nowhere to live in a .lib.ent record -- so the files
# legitimately differ. What must match is the part that a linker consumes:
# the library name, and the export names and NIDs in order. Running both
# through `nidgen entgen` reduces each to exactly that, so a byte comparison
# of the generated assembly is the real equivalence check.
#
# Failure here means a module's own export table disagrees with the source of
# truth it was generated from -- which is precisely the bug that would ship a
# stub archive nothing can link against.
# -----------------------------------------------------------------------------
function(ps3_prx_export_roundtrip target)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_prx_export_roundtrip: target '${target}' does not exist")
    endif()
    if(NOT PS3_TOOL_nidgen)
        message(FATAL_ERROR
            "ps3_prx_export_roundtrip: required host tool 'nidgen${_ps3_prx_exe}' not found.\n"
            "  Searched: ${PS3DEV}/bin and ${PS3DK}/bin.")
    endif()

    get_property(_rt_prx TARGET ${target} PROPERTY PS3_PRX_OUTPUT)
    get_property(_rt_yml TARGET ${target} PROPERTY PS3_PRX_EXPORTS)
    if(NOT _rt_prx OR NOT _rt_yml)
        message(FATAL_ERROR
            "ps3_prx_export_roundtrip: call ps3_add_prx(${target} ... EXPORTS <yml>) first")
    endif()
    if(NOT IS_ABSOLUTE "${_rt_yml}")
        set(_rt_yml "${CMAKE_CURRENT_SOURCE_DIR}/${_rt_yml}")
    endif()

    set(_rt_dir "${CMAKE_CURRENT_BINARY_DIR}/${target}-roundtrip")
    set(_rt_stamp "${_rt_dir}/roundtrip.stamp")

    add_custom_command(
        OUTPUT "${_rt_stamp}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_rt_dir}"
        COMMAND "${PS3_TOOL_prx_gen}" exports "${_rt_prx}" -o "${_rt_dir}/extracted.yml"
        COMMAND "${PS3_TOOL_nidgen}" entgen --input "${_rt_yml}"
                -o "${_rt_dir}/from-source.S"
        COMMAND "${PS3_TOOL_nidgen}" entgen --input "${_rt_dir}/extracted.yml"
                -o "${_rt_dir}/from-module.S"
        COMMAND "${CMAKE_COMMAND}"
                "-DPS3_RT_SOURCE=${_rt_dir}/from-source.S"
                "-DPS3_RT_MODULE=${_rt_dir}/from-module.S"
                "-DPS3_RT_TARGET=${target}"
                -P "${_PS3_SELF_CMAKE_DIR}/ps3-prx-roundtrip-check.cmake"
        COMMAND "${CMAKE_COMMAND}" -E touch "${_rt_stamp}"
        DEPENDS ${target} "${_rt_yml}"
        COMMENT "ps3-prx: export round trip for ${target}"
        VERBATIM)

    add_custom_target(${target}_export_roundtrip ALL DEPENDS "${_rt_stamp}")
endfunction()

function(ps3_add_sprx target)
    ps3_add_prx(${target} ${ARGN})
endfunction()

# -----------------------------------------------------------------------------
# ps3_prx_stub_library(target EXPORTS exports.yml [ARCHIVE_NAME name] [ABI mode])
# ps3_prx_stub_library(target MODULE prx-target LIBRARY name [ABI mode])
#
# MODULE reads the exports from a module that ps3_add_prx builds in the same
# project (call ps3_add_prx first).  LIBRARY names the library in that module;
# the archive is lib<name>_stub.a.
# -----------------------------------------------------------------------------
function(ps3_prx_stub_library target)
    cmake_parse_arguments(_PSS "" "EXPORTS;ARCHIVE_NAME;ABI;MODULE;LIBRARY" "" ${ARGN})

    if(_PSS_UNPARSED_ARGUMENTS)
        message(WARNING "ps3_prx_stub_library: unrecognised arguments ignored: ${_PSS_UNPARSED_ARGUMENTS}")
    endif()
    if(TARGET ${target})
        message(FATAL_ERROR "ps3_prx_stub_library: target '${target}' already exists")
    endif()
    if((_PSS_EXPORTS AND _PSS_MODULE) OR NOT (_PSS_EXPORTS OR _PSS_MODULE))
        message(FATAL_ERROR "ps3_prx_stub_library: give either EXPORTS or MODULE")
    endif()
    if((_PSS_LIBRARY AND NOT _PSS_MODULE) OR (_PSS_MODULE AND NOT _PSS_LIBRARY))
        message(FATAL_ERROR "ps3_prx_stub_library: MODULE and LIBRARY go together")
    endif()
    if(NOT PS3_TOOL_nidgen)
        message(FATAL_ERROR
            "ps3_prx_stub_library: required host tool 'nidgen${_ps3_prx_exe}' not found.\n"
            "  Searched: ${PS3DEV}/bin and ${PS3DK}/bin.")
    endif()

    set(_out_dir "${CMAKE_CURRENT_BINARY_DIR}/${target}")
    set(_archive_name "${_PSS_ARCHIVE_NAME}")
    if(_PSS_MODULE)
        if(_archive_name)
            message(FATAL_ERROR
                "ps3_prx_stub_library: with MODULE the archive is named after the library")
        endif()
        if(NOT TARGET ${_PSS_MODULE})
            message(FATAL_ERROR "ps3_prx_stub_library: target '${_PSS_MODULE}' does not exist")
        endif()
        get_property(_module_prx TARGET ${_PSS_MODULE} PROPERTY PS3_PRX_OUTPUT)
        if(NOT _module_prx)
            message(FATAL_ERROR
                "ps3_prx_stub_library: call ps3_add_prx(${_PSS_MODULE} ...) first")
        endif()
        set(_archive_name "${_PSS_LIBRARY}")
        set(_exports "${_out_dir}/exports.yml")
        add_custom_command(
            OUTPUT "${_exports}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_out_dir}"
            COMMAND "${PS3_TOOL_prx_gen}" exports "${_module_prx}"
                    --library "${_PSS_LIBRARY}" -o "${_exports}"
            DEPENDS ${_PSS_MODULE}
            COMMENT "ps3-prx: ${target} exports of ${_PSS_MODULE}"
            VERBATIM)
    else()
        if(IS_ABSOLUTE "${_PSS_EXPORTS}")
            set(_exports "${_PSS_EXPORTS}")
        else()
            set(_exports "${CMAKE_CURRENT_SOURCE_DIR}/${_PSS_EXPORTS}")
        endif()
        if(NOT EXISTS "${_exports}")
            message(FATAL_ERROR "ps3_prx_stub_library: exports YAML not found: ${_exports}")
        endif()
    endif()

    if(NOT _archive_name)
        set(_archive_name "${target}")
        string(REGEX REPLACE "_stub$" "" _archive_name "${_archive_name}")
    endif()

    set(_abi "${_PSS_ABI}")
    if(NOT _abi)
        if("--lp64" IN_LIST PS3_SPRXLINKER_FLAGS)
            set(_abi "lp64")
        else()
            set(_abi "ilp32")
        endif()
    endif()

    get_filename_component(_ppu_tool_bin "${CMAKE_C_COMPILER}" DIRECTORY)
    set(_tool_suffix "")
    if(CMAKE_HOST_WIN32)
        set(_tool_suffix ".exe")
    endif()

    set(_archive "${_out_dir}/lib${_archive_name}_stub.a")
    add_custom_command(
        OUTPUT "${_archive}"
        COMMAND "${PS3_TOOL_nidgen}" archive
                --input "${_exports}"
                --toolchain-bin "${_ppu_tool_bin}"
                --asm "powerpc64-ps3-elf-as${_tool_suffix}"
                --ar "powerpc64-ps3-elf-ar${_tool_suffix}"
                --out-dir "${_out_dir}"
                --abi "${_abi}"
        DEPENDS "${_exports}"
        COMMENT "ps3-prx: ${target} import stub"
        VERBATIM)
    add_custom_target(${target}_archive DEPENDS "${_archive}")

    add_library(${target} STATIC IMPORTED GLOBAL)
    set_target_properties(${target} PROPERTIES IMPORTED_LOCATION "${_archive}")
    add_dependencies(${target} ${target}_archive)
endfunction()

# -----------------------------------------------------------------------------
# bin2s tool probe + ps3_bin2s(target file)
# -----------------------------------------------------------------------------
# bin2s converts a binary file into a .s assembly source (with byte
# data + extern symbols) plus a generated .h declaring three externs:
# <id>[], <id>_end[], <id>_size.  The generated .o is then linked
# into the target like any other source file, so the C/C++ code can
# `#include "<id>.h"` and reference the symbols directly.
#
# ID derivation matches PSL1GHT's data_rules: replace dots with
# underscores and prefix a leading-digit name with `_` (so `9.png`
# becomes `_9_png`).
if(NOT _PS3_BIN2S_PROBED)
    set(_PS3_BIN2S_PROBED TRUE)
    set(_ps3_self_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_self_exe ".exe")
    endif()
    find_program(PS3_TOOL_bin2s
        NAMES "bin2s${_ps3_self_exe}" "bin2s"
        PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
        NO_DEFAULT_PATH)
    # bin2s is optional — only samples that embed binary data need it.
    # We don't FATAL_ERROR if it's missing; ps3_bin2s will surface a
    # clear error if anyone calls it.
endif()

# Path to the cmake -P implementation script — runs in a child CMake
# process so we can use execute_process(... OUTPUT_FILE ...) and
# file(WRITE ...) cross-platform without resorting to bash -c / shell
# redirection.
set(_PS3_BIN2S_IMPL "${CMAKE_CURRENT_LIST_DIR}/ps3-bin2s-impl.cmake")

function(ps3_bin2s target file)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_bin2s: target '${target}' does not exist")
    endif()
    if(NOT PS3_TOOL_bin2s)
        message(FATAL_ERROR "ps3_bin2s: bin2s host tool not found in ${PS3DEV}/bin or ${PS3DK}/bin")
    endif()

    # Resolve absolute path of the input file (relative to source dir
    # if not already absolute).
    if(IS_ABSOLUTE "${file}")
        set(_input "${file}")
    else()
        set(_input "${CMAKE_CURRENT_SOURCE_DIR}/${file}")
    endif()
    if(NOT EXISTS "${_input}")
        # File may be a build-time generated artifact (e.g. an SPU
        # ELF produced by ps3_add_spu_image).  Don't FATAL_ERROR at
        # configure time; the dependency arrow will surface a clear
        # error at build time if the source genuinely doesn't exist.
        # Still skip the EXISTS check on absolute generated paths.
    endif()

    get_filename_component(_basename "${_input}" NAME)
    string(REGEX REPLACE "^([0-9])" "_\\1" _id "${_basename}")
    string(REPLACE "." "_" _id "${_id}")

    # Two programs of one folder may embed same-named files.  A folder-scope
    # counter gives the first embed of a basename the bare path and each later
    # one its own __N folder, so no two custom commands share an OUTPUT.
    set(_bin2s_outdir "${CMAKE_CURRENT_BINARY_DIR}")
    get_directory_property(_b2s_count _PS3_BIN2S_COUNT_${_basename})
    if(NOT _b2s_count)
        set(_b2s_count 0)
    endif()
    if(_b2s_count GREATER 0)
        set(_bin2s_outdir "${CMAKE_CURRENT_BINARY_DIR}/${_basename}__${_b2s_count}")
    endif()
    math(EXPR _b2s_count "${_b2s_count} + 1")
    set_directory_properties(PROPERTIES _PS3_BIN2S_COUNT_${_basename} "${_b2s_count}")

    set(_outdir "${_bin2s_outdir}")
    set(_s   "${_outdir}/${_basename}.s")
    set(_hdr "${_outdir}/${_id}.h")

    add_custom_command(
        OUTPUT  "${_s}" "${_hdr}"
        COMMAND "${CMAKE_COMMAND}"
                "-DPS3_BIN2S_TOOL=${PS3_TOOL_bin2s}"
                "-DPS3_BIN2S_INPUT=${_input}"
                "-DPS3_BIN2S_S=${_s}"
                "-DPS3_BIN2S_HDR=${_hdr}"
                "-DPS3_BIN2S_ID=${_id}"
                -P "${_PS3_BIN2S_IMPL}"
        DEPENDS "${_input}"
        COMMENT "ps3-bin2s: ${_basename} -> ${_id}.{s,h}"
        VERBATIM)

    target_sources(${target} PRIVATE "${_s}")
    target_include_directories(${target} PRIVATE "${_outdir}")
endfunction()

# -----------------------------------------------------------------------------
# ps3_make_sdata(<output> <input> [BLOCK_KB <n>] [COMPRESS] [FORMAT 2|3])
# -----------------------------------------------------------------------------
# Adds a build rule that wraps <input> into a developer SDATA file <output>
# (read with cellFsSdataOpen) using the make_sdata host tool.  Relative
# paths: <input> against the source dir, <output> against the binary dir.
# Something must depend on <output>: embed it with ps3_bin2s, or list it in
# a custom target that stages the application's files.
if(NOT _PS3_SDATA_TOOL_PROBED)
    set(_PS3_SDATA_TOOL_PROBED TRUE)
    set(_ps3_sdata_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_sdata_exe ".exe")
    endif()
    find_program(PS3_TOOL_make_sdata
        NAMES "make_sdata${_ps3_sdata_exe}" "make_sdata"
        PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
              "${CMAKE_CURRENT_LIST_DIR}/../tools/target/release"
              "${CMAKE_CURRENT_LIST_DIR}/../tools/target/debug"
        NO_DEFAULT_PATH)
endif()

function(ps3_make_sdata output input)
    cmake_parse_arguments(_PMS "COMPRESS" "BLOCK_KB;FORMAT" "" ${ARGN})
    if(NOT PS3_TOOL_make_sdata)
        message(FATAL_ERROR "ps3_make_sdata: make_sdata host tool not found in ${PS3DEV}/bin or ${PS3DK}/bin")
    endif()
    if(NOT IS_ABSOLUTE "${input}")
        set(input "${CMAKE_CURRENT_SOURCE_DIR}/${input}")
    endif()
    if(NOT IS_ABSOLUTE "${output}")
        set(output "${CMAKE_CURRENT_BINARY_DIR}/${output}")
    endif()
    set(_args)
    if(_PMS_BLOCK_KB)
        list(APPEND _args -b ${_PMS_BLOCK_KB})
    endif()
    if(_PMS_COMPRESS)
        list(APPEND _args -z)
    endif()
    if(_PMS_FORMAT)
        if(NOT _PMS_FORMAT MATCHES "^[23]$")
            message(FATAL_ERROR "ps3_make_sdata: FORMAT is 2 or 3 (the default is the current format)")
        endif()
        list(APPEND _args --format${_PMS_FORMAT})
    endif()
    get_filename_component(_name "${output}" NAME)
    add_custom_command(
        OUTPUT "${output}"
        COMMAND "${PS3_TOOL_make_sdata}" ${_args} "${input}" "${output}"
        DEPENDS "${input}"
        COMMENT "ps3-sdata: ${_name}"
        VERBATIM)
endfunction()

# With an 8.3 build path, NMake and the dependency lists can name the
# same output differently. Check each directory and warn once per configure.
function(_ps3_warn_nmake_short_path)
    get_property(_short_path_said GLOBAL PROPERTY _PS3_NMAKE_SHORT_PATH_SAID)
    if(CMAKE_GENERATOR STREQUAL "NMake Makefiles" AND NOT _short_path_said
            AND CMAKE_CURRENT_BINARY_DIR MATCHES "~[0-9]+(\\.[^/]*)?(/|$)")
        set_property(GLOBAL PROPERTY _PS3_NMAKE_SHORT_PATH_SAID TRUE)
        message(WARNING "The build folder has a short Windows name: "
            "${CMAKE_CURRENT_BINARY_DIR}\n"
            "With NMake, SPU programs or shaders may not be built again when a header changes. "
            "Give the folder by its long path, or use Ninja.")
    endif()
endfunction()

# -----------------------------------------------------------------------------
# ps3_add_vag(<project.vagproj> [STEREO] [OUT_DIR <dir>] [OUTPUT_VARIABLE <var>])
# -----------------------------------------------------------------------------
# Adds a build rule that makes the VAG file of a vagconv project file
# (docs/tools/vagconv.md, "Project files") with `vagconv build`.  It runs again
# when the project file, the sound it names, or vagconv changes.
#
# The output lands below OUT_DIR (default: the binary dir) under the name that
# the project gives.  A stereo sound makes two files, <name>_L.vag and
# <name>_R.vag, and needs STEREO.  OUTPUT_VARIABLE receives the full paths.
# Relative paths: the project against the source dir, OUT_DIR against the
# binary dir.  The sound must exist when CMake configures.
# Something must depend on the files, for example a custom target:
#
#     ps3_add_vag(assets/tune.vagproj OUTPUT_VARIABLE _vag)
#     add_custom_target(my_sounds ALL DEPENDS ${_vag})
if(NOT _PS3_VAG_TOOL_PROBED)
    set(_PS3_VAG_TOOL_PROBED TRUE)
    set(_ps3_vag_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_vag_exe ".exe")
    endif()
    find_program(PS3_TOOL_vagconv
        NAMES "vagconv${_ps3_vag_exe}" "vagconv"
        PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
              "${CMAKE_CURRENT_LIST_DIR}/../tools/target/release"
              "${CMAKE_CURRENT_LIST_DIR}/../tools/target/debug"
        NO_DEFAULT_PATH)
endif()

# Why vagconv refuses `path` as the output of a project, or an empty text: the
# rules of check_path in tools/project-file/src/lib.rs, in their order.  They are
# needed here because CMake declares the file, and deletes it on clean, before
# vagconv has seen the project.  tests/sdk/cmake-add-vag-test.sh asks both.
function(_ps3_vag_output_fault path result)
    string(ASCII 1 _first)
    string(ASCII 31 _last)
    string(TOUPPER "${path}" _upper)
    set(_why "")
    if(path MATCHES "\\\\")
        set(_why "has a backslash; write / between folders")
    elseif(path MATCHES "^/" OR path MATCHES "^.:")
        set(_why "is an absolute path")
    elseif(path MATCHES "(^|/)\\.\\.(/|$)")
        set(_why "leaves the output folder")
    elseif(path STREQUAL "" OR path MATCHES "^/|//|/$")
        set(_why "has an empty name")
    elseif(path MATCHES "(^|/)\\.$")
        set(_why "names a folder, not a file")
    elseif(path MATCHES "[<>:\"|?*]" OR path MATCHES "[${_first}-${_last}]")
        set(_why "has a character that Windows does not allow in a name")
    elseif(path MATCHES "[^/][. ](/|$)" OR path MATCHES "(^|/) (/|$)")
        set(_why "has a name that ends with a dot or a space, which Windows does not keep")
    elseif(_upper MATCHES "(^|/)(CON|PRN|AUX|NUL|(COM|LPT)([1-9]|¹|²|³)) *(\\.[^/]*)?(/|$)")
        set(_why "has a name that stands for a device on Windows")
    elseif(path MATCHES "[][;]")
        set(_why "has one of the characters ; [ ], which CMake cannot keep in a list of files")
    endif()
    set(${result} "${_why}" PARENT_SCOPE)
endfunction()

function(ps3_add_vag project)
    # PARSE_ARGV keeps a semicolon inside an argument, so that it can be named.
    cmake_parse_arguments(PARSE_ARGV 1 _PAV "STEREO" "OUT_DIR;OUTPUT_VARIABLE" "")
    if(_PAV_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "ps3_add_vag: unknown arguments: ${_PAV_UNPARSED_ARGUMENTS}")
    endif()

    set(_get "build it with 'cargo build --release -p vagconv' in tools/ and pass -DPS3_TOOL_vagconv=<path>")
    if(NOT PS3_TOOL_vagconv)
        message(FATAL_ERROR "ps3_add_vag: vagconv not found in ${PS3DEV}/bin or ${PS3DK}/bin; ${_get}")
    endif()
    execute_process(COMMAND "${PS3_TOOL_vagconv}" --help
        OUTPUT_VARIABLE _help ERROR_VARIABLE _help RESULT_VARIABLE _rc)
    if(NOT _help MATCHES "vagconv build")
        message(FATAL_ERROR "ps3_add_vag: ${PS3_TOOL_vagconv} is too old, it has no 'build' command; "
            "take a newer SDK, or ${_get}")
    endif()

    get_filename_component(_project "${project}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(_out_dir "${_PAV_OUT_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    foreach(_path IN ITEMS _project _out_dir)
        if(${_path} MATCHES ";")
            message(FATAL_ERROR "ps3_add_vag: ${${_path}} has a semicolon, at which CMake splits a path")
        endif()
    endforeach()
    if(NOT EXISTS "${_project}")
        message(FATAL_ERROR "ps3_add_vag: the project file ${_project} does not exist")
    endif()
    # Only the two names are read here; vagconv checks the whole file.
    file(READ "${_project}" _json)
    foreach(_entry input output)
        string(JSON _type ERROR_VARIABLE _error TYPE "${_json}" ${_entry})
        if(_error)
            message(FATAL_ERROR "ps3_add_vag: cannot read \"${_entry}\" in ${_project}: ${_error}")
        elseif(NOT _type STREQUAL "STRING")
            message(FATAL_ERROR "ps3_add_vag: \"${_entry}\" in ${_project} is not a text")
        endif()
        string(JSON _${_entry} GET "${_json}" ${_entry})
    endforeach()
    _ps3_vag_output_fault("${_output}" _why)
    if(_why)
        message(FATAL_ERROR "ps3_add_vag: \"output\" in ${_project}: \"${_output}\" ${_why}")
    endif()
    # As check_output there: the names in the project, whatever OUT_DIR is.
    # TOLOWER knows only ASCII: names that differ in the case of another letter
    # (an umlaut) are refused by vagconv, when it builds.
    foreach(_entry input output)
        string(REGEX REPLACE "(^|/)(\\./)+" "\\1" _plain_${_entry} "${_${_entry}}")
        string(TOLOWER "${_plain_${_entry}}" _plain_${_entry})
    endforeach()
    get_filename_component(_name "${_project}" NAME)
    string(TOLOWER "${_name}" _name)
    if(_plain_output STREQUAL _plain_input)
        message(FATAL_ERROR "ps3_add_vag: \"output\" in ${_project}: \"${_output}\" is an input and the output")
    elseif(_plain_output STREQUAL _name)
        message(FATAL_ERROR "ps3_add_vag: \"output\" in ${_project}: \"${_output}\" is the project file itself")
    endif()
    get_filename_component(_dir "${_project}" DIRECTORY)
    get_filename_component(_input "${_input}" ABSOLUTE BASE_DIR "${_dir}")
    if(_input MATCHES ";")
        message(FATAL_ERROR "ps3_add_vag: ${_input}, the input of ${_project}, has a semicolon, at which CMake splits a path")
    endif()
    if(NOT EXISTS "${_input}")
        message(FATAL_ERROR "ps3_add_vag: ${_input}, the input of ${_project}, does not exist")
    endif()
    # Configure again when either changes: another project can name another
    # input or output, and another sound can have another number of channels.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_project}" "${_input}")

    execute_process(COMMAND "${PS3_TOOL_vagconv}" info "${_input}"
        OUTPUT_VARIABLE _info ERROR_VARIABLE _error RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0 OR NOT _info MATCHES "Channels: ([0-9]+)")
        message(FATAL_ERROR "ps3_add_vag: vagconv cannot use ${_input}, the input of ${_project}: ${_error}")
    endif()
    set(_channels "${CMAKE_MATCH_1}")
    if(_channels EQUAL 2 AND NOT _PAV_STEREO)
        message(FATAL_ERROR "ps3_add_vag: ${_input} is stereo and makes two VAG files; add STEREO")
    elseif(_PAV_STEREO AND NOT _channels EQUAL 2)
        message(FATAL_ERROR "ps3_add_vag: STEREO is given, but ${_input} has one channel")
    endif()

    set(_files "${_out_dir}/${_output}")
    if(_PAV_STEREO)
        # As vagconv: _L.vag and _R.vag take the place of the last extension.
        # A dot in front of the whole name starts no extension (.tone).
        string(REGEX REPLACE "([^/])\\.[^./]*$" "\\1" _stem "${_output}")
        set(_files "${_out_dir}/${_stem}_L.vag" "${_out_dir}/${_stem}_R.vag")
    endif()
    # An unpaired [ in OUT_DIR would join the two names.
    list(LENGTH _files _count)
    if(NOT _count EQUAL _channels)
        message(FATAL_ERROR "ps3_add_vag: CMake cannot keep the paths in ${_out_dir} in a list; use a folder without [ and ]")
    endif()
    # Clean deletes the output: it must not be the sound or the project.  In
    # small letters, because Windows does not tell them from capitals.
    # CMake 4 warns about REAL_PATH of a file that is not there yet: such an
    # output is compared by its absolute path.
    file(REAL_PATH "${_input}" _real_input)
    file(REAL_PATH "${_project}" _real_project)
    foreach(_path IN ITEMS _input _project)
        string(TOLOWER "${_real${_path}}" _real${_path})
        string(TOLOWER "${${_path}}" _absolute${_path})
    endforeach()
    foreach(_file IN LISTS _files)
        if(EXISTS "${_file}")
            file(REAL_PATH "${_file}" _real)
        else()
            get_filename_component(_real "${_file}" ABSOLUTE)
        endif()
        string(TOLOWER "${_real}" _real)
        if(_real STREQUAL _real_input OR _real STREQUAL _absolute_input)
            message(FATAL_ERROR "ps3_add_vag: \"output\" in ${_project} is ${_file}, which is the input")
        elseif(_real STREQUAL _real_project OR _real STREQUAL _absolute_project)
            message(FATAL_ERROR "ps3_add_vag: \"output\" in ${_project} is ${_file}, which is the project file")
        endif()
    endforeach()
    add_custom_command(
        OUTPUT ${_files}
        COMMAND "${PS3_TOOL_vagconv}" build --force --out-dir "${_out_dir}" "${_project}"
        DEPENDS "${_project}" "${_input}" "${PS3_TOOL_vagconv}"
        COMMENT "ps3-vag: ${_output}"
        VERBATIM)
    if(_PAV_OUTPUT_VARIABLE)
        set(${_PAV_OUTPUT_VARIABLE} "${_files}" PARENT_SCOPE)
    endif()
endfunction()

# -----------------------------------------------------------------------------
# ps3_add_spu_image(target NAME <name> SOURCES <files...> [LIBS <libs...>])
# -----------------------------------------------------------------------------
# Compiles SPU sources via $PS3DEV/spu/bin/spu-elf-gcc into a single
# spu/${NAME}.elf, then bin2s-embeds that ELF into <target> (the PPU
# executable).  PPU code can `#include "${NAME}_elf.h"` and reference
# the symbols (${NAME}_elf, ${NAME}_elf_end, ${NAME}_elf_size) to
# pass to sys_spu_image_import.
#
# This avoids the recursive-cmake / ExternalProject_Add dance —
# SPU compilation is small (typically 1-3 files) and the spu-elf
# toolchain is in a known location alongside the PPU one, so we
# invoke it directly with add_custom_command.  Flags mirror the
# spu_rules MACHDEP defaults (-Os, -fpic, -fno-exceptions / -fno-rtti
# for C++).
#
# PPU_OBJECT: embed the ELF with spu-elf-to-ppu-obj instead of bin2s.  Needed
# when the SPU code holds PPU addresses (CELL_SPURS_PPU_SYM): the tool turns
# each reference into a PPU relocation, so the PPU link fills it in.  The
# generated "${NAME}_bin.h" keeps the bin2s names (${NAME}_bin,
# ${NAME}_bin_end, ${NAME}_bin_size), as macros.  The paths that copy raw
# bytes (bin2s, JOBBIN) refuse an image with PPU references when the tool
# is available, instead of shipping it with the addresses left 0.
#
# Overlays (libovis, <cell/ovis.h>):
#   OVIS_CONFIG <file.xml>  sections laid out by an <ovis_config> file
#                           (cellOvisMkLdscript); objects are named
#                           <source file>.o, e.g. <object name="sort.c.o"/>
#   OVIS_AUTO <sources...>  one overlay region, one section per source, every
#                           global function wrapped so a call maps its
#                           section (cellOvisConfigAuto); the sources must
#                           also be in SOURCES
# Either adds the generated script, the wrappers, -Wl,--no-overlays and
# -lovis to the link.  The PPU builds the overlay table with
# cellOvisInitializeOverlayTable and drops the overlay segments from the
# image with cellOvisFixSpuSegments (link -lovis on the PPU too).
#
# A change in a header that a source includes (C, C++, .S) builds the program
# again.  With Makefiles and a CMake before 4.0, the objects that included a
# header that is now deleted build every time until cmake runs again.
#
# SOURCES paths are resolved against CMAKE_CURRENT_SOURCE_DIR.  LIBS
# are -l-style names that exist in $PS3DEV/spu/powerpc-..-lib or
# $PS3DK/spu/lib (e.g. simdmath, sputhread).  The SPU link command
# adds -L for both directories automatically.
# CFLAGS <flags...> and LDFLAGS <flags...> are appended to the SPU compile
# and link commands.  LDSCRIPT <file> adds -T <file> to the SPU link.
# NOSTARTFILES adds -nostartfiles.  The compile flags: FREESTANDING gives
# -ffreestanding -fno-exceptions; JOBBIN gives -fno-exceptions without
# -fpic (a job is linked position-dependent); everything else -fpic
# -fno-exceptions (plus -fno-rtti for C++).  Jobs (JOBBIN, JOBBIN_WRAP)
# link with -Wl,--require-defined=_start.
if(NOT _PS3_SPU_TOOLS_PROBED)
    set(_PS3_SPU_TOOLS_PROBED TRUE)
    set(_ps3_self_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_self_exe ".exe")
    endif()
    find_program(PS3_SPU_GCC
        NAMES "spu-elf-gcc${_ps3_self_exe}" "spu-elf-gcc"
        PATHS "${PS3DEV}/spu/bin"
        NO_DEFAULT_PATH)
    find_program(PS3_SPU_OBJCOPY
        NAMES "spu-elf-objcopy${_ps3_self_exe}" "spu-elf-objcopy"
        PATHS "${PS3DEV}/spu/bin"
        NO_DEFAULT_PATH)
    find_program(PS3_TOOL_spu_elf_to_ppu_obj
        NAMES "spu-elf-to-ppu-obj${_ps3_self_exe}" "spu-elf-to-ppu-obj"
        PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
              "${CMAKE_CURRENT_LIST_DIR}/../tools/target/release"
              "${CMAKE_CURRENT_LIST_DIR}/../tools/target/debug"
        NO_DEFAULT_PATH)
    if(NOT PS3_TOOL_spu_elf_to_ppu_obj)
        find_program(PS3_TOOL_spu_elf_to_ppu_obj
            NAMES "spu-elf-to-ppu-obj${_ps3_self_exe}" "spu-elf-to-ppu-obj")
    endif()
    # Optional reference-helper path for black-box diff/debug only.
    # Normal JOBBIN_WRAP builds use the independent spu-elf-to-ppu-obj tool.
    set(_ps3_ref_spu_elf_to_ppu_obj "$ENV{PS3_SPU_ELF_TO_PPU_OBJ}")
    if(_ps3_ref_spu_elf_to_ppu_obj)
        set(PS3_TOOL_ref_spu_elf_to_ppu_obj "${_ps3_ref_spu_elf_to_ppu_obj}" CACHE FILEPATH
            "Optional external spu_elf-to-ppu_obj.exe for JOBBIN_WRAP diff/debug")
    endif()
    set(_ps3_jobbin2_use_reference_helper FALSE)
    if(PS3_TOOL_ref_spu_elf_to_ppu_obj)
        set(_ps3_jobbin2_use_reference_helper TRUE)
    endif()
    if(NOT CMAKE_HOST_WIN32 AND PS3_TOOL_ref_spu_elf_to_ppu_obj)
        find_program(PS3_TOOL_wine NAMES "wine")
    endif()
    set(_ps3_jobbin2_wine_path "$ENV{PS3_PPU_LV2_GCC_BIN_DIR}")
    set(PS3_TOOL_ppu_lv2_gcc_dir "${_ps3_jobbin2_wine_path}" CACHE PATH
        "Directory containing the external helper's compiler driver for wine PATH")
    # Optional — only samples that embed SPU code need the SPU compiler.
endif()

# A function keeps the policies of the place where it is defined.  CMP0116 NEW:
# CMake adapts the depfiles below to Ninja, also in a subdirectory and in a
# project whose minimum version does not know the policy.
cmake_policy(PUSH)
if(POLICY CMP0116)
    cmake_policy(SET CMP0116 NEW)
endif()
function(ps3_add_spu_image target)
    cmake_parse_arguments(_PSI
        "NOSTARTFILES;FREESTANDING;JOBBIN;JOBBIN_WRAP;PPU_OBJECT"  # boolean flags
        "NAME;LDSCRIPT;OVIS_CONFIG"                     # single-value
        "SOURCES;LIBS;CFLAGS;LDFLAGS;OVIS_AUTO"         # multi-value
        ${ARGN})

    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_add_spu_image: target '${target}' does not exist")
    endif()
    if(NOT _PSI_NAME)
        message(FATAL_ERROR "ps3_add_spu_image: NAME is required")
    endif()
    if(NOT _PSI_SOURCES)
        message(FATAL_ERROR "ps3_add_spu_image: SOURCES is required")
    endif()
    if(NOT PS3_SPU_GCC)
        message(FATAL_ERROR "ps3_add_spu_image: spu-elf-gcc not found at ${PS3DEV}/spu/bin")
    endif()
    if(_PSI_PPU_OBJECT AND (_PSI_JOBBIN OR _PSI_JOBBIN_WRAP))
        message(FATAL_ERROR "ps3_add_spu_image: PPU_OBJECT embeds an ELF image; it does not combine with JOBBIN or JOBBIN_WRAP")
    endif()
    if(_PSI_PPU_OBJECT AND NOT PS3_TOOL_spu_elf_to_ppu_obj)
        message(FATAL_ERROR "ps3_add_spu_image: PPU_OBJECT needs spu-elf-to-ppu-obj (install it under ${PS3DEV}/bin, ${PS3DK}/bin, or put it on PATH)")
    endif()

    # Two programs of one folder may embed same-named SPU images.  A folder-scope
    # counter gives the first image of a NAME the bare path and each later one
    # its own __N folder, so no two custom commands share an OUTPUT.
    set(_spu_name "${_PSI_NAME}")
    get_directory_property(_psi_count _PS3_SPU_IMAGE_COUNT_${_spu_name})
    if(NOT _psi_count)
        set(_psi_count 0)
    endif()
    set(_spu_dir "${CMAKE_CURRENT_BINARY_DIR}/spu/${_spu_name}")
    if(_psi_count GREATER 0)
        set(_spu_dir "${CMAKE_CURRENT_BINARY_DIR}/spu/${_spu_name}__${_psi_count}")
    endif()
    math(EXPR _psi_count "${_psi_count} + 1")
    set_directory_properties(PROPERTIES _PS3_SPU_IMAGE_COUNT_${_spu_name} "${_psi_count}")
    file(MAKE_DIRECTORY "${_spu_dir}")
    # Output name uses the .bin extension so bin2s emits symbols
    # that match the existing Makefile-driven convention
    # (<NAME>_bin / <NAME>_bin_end / <NAME>_bin_size + <NAME>_bin.h).
    # PPU code that does `#include "<NAME>_bin.h"` keeps working
    # without source edits.
    set(_spu_elf "${_spu_dir}/${_PSI_NAME}.bin")
    # The SPU linker records the -o name in the image's .note.spu_name
    # (docs/abi/spurs-job-entry-point.md section 2.1), and the image is
    # embedded byte for byte, so the link runs in ${_spu_dir} with -o the bare
    # file name: an absolute -o put the build directory into every PPU
    # executable that carries the image.
    get_filename_component(_spu_elf_name "${_spu_elf}" NAME)

    # SPU compile flags.  Defaults match PSL1GHT spu_rules MACHDEP
    # (code-size, position-independent, no C++ EH/RTTI).  Caller can
    # extend via CFLAGS or replace the freestanding/-fpic posture
    # entirely with FREESTANDING.
    set(_spu_cflags -Os -Wall -ffunction-sections -fdata-sections)
    set(_spu_cxx_only_flags)
    if(_PSI_FREESTANDING)
        list(APPEND _spu_cflags -ffreestanding -fno-exceptions)
    elseif(_PSI_JOBBIN)
        # A job chain job (JOBBIN) is linked where the job manager loads it
        # (spurs_job.ld, LS 0x4c00), so it is built position-dependent like
        # the system default: addresses held in its data are final.
        list(APPEND _spu_cflags -fno-exceptions)
        set(_spu_cxx_only_flags -fno-rtti)
    else()
        list(APPEND _spu_cflags -fpic -fno-exceptions)
        # -fno-rtti is C++-only; GCC warns when it reaches a C compile, and
        # -Werror images failed on that warning.  Added per source below.
        set(_spu_cxx_only_flags -fno-rtti)
    endif()
    list(APPEND _spu_cflags "-I${PS3DK}/spu/include" ${_PSI_CFLAGS})

    _ps3_warn_nmake_short_path()

    # Compile each source -> .o via add_custom_command
    set(_spu_objs)
    foreach(src ${_PSI_SOURCES})
        if(IS_ABSOLUTE "${src}")
            set(_in "${src}")
        else()
            set(_in "${CMAKE_CURRENT_SOURCE_DIR}/${src}")
        endif()
        get_filename_component(_in_name "${src}" NAME)
        get_filename_component(_in_ext "${src}" LAST_EXT)
        set(_spu_src_extra)
        if(_in_ext MATCHES "^\\.(cpp|cc|cxx|C)$")
            set(_spu_src_extra ${_spu_cxx_only_flags})
        endif()
        set(_out "${_spu_dir}/${_in_name}.o")
        # The compiler lists the headers it read, and a change in one of them
        # builds the object again.  A .s, .i or .ii is not preprocessed: no list
        # is written, and naming one would build the object every time.
        set(_spu_dep_flags)
        set(_spu_depfile)
        if(NOT _in_ext MATCHES "^\\.(s|i|ii)$")
            set(_spu_dep_flags -MD -MF "${_out}.d" -MQ "${_out}")
            set(_spu_depfile DEPFILE "${_out}.d")
        endif()
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND "${PS3_SPU_GCC}" ${_spu_cflags} ${_spu_src_extra} ${_spu_dep_flags} -c "${_in}" -o "${_out}"
            DEPENDS "${_in}"
            ${_spu_depfile}
            COMMENT "ps3-spu: ${_PSI_NAME}/${_in_name}"
            VERBATIM)
        list(APPEND _spu_objs "${_out}")
    endforeach()

    # Link flags + libs
    set(_spu_link_flags)
    if(NOT _PSI_FREESTANDING AND NOT _PSI_JOBBIN)
        list(APPEND _spu_link_flags -fpic)
    endif()
    list(APPEND _spu_link_flags -Wl,--gc-sections "-L${PS3DK}/spu/lib" ${_PSI_LDFLAGS})
    if(_PSI_NOSTARTFILES)
        list(APPEND _spu_link_flags -nostartfiles)
    endif()
    # A job image with no startup links clean but ships empty: _start stays
    # undefined, --gc-sections drops the job entry, and the job faults on
    # its first dispatch (NOSTARTFILES with -mspurs-job and no job library).
    if(_PSI_JOBBIN OR _PSI_JOBBIN_WRAP)
        list(APPEND _spu_link_flags -Wl,--require-defined=_start)
    endif()
    set(_link_deps ${_spu_objs})
    set(_spu_link_objs ${_spu_objs})
    if(_PSI_LDSCRIPT)
        list(APPEND _spu_link_flags "-T" "${_PSI_LDSCRIPT}")
        list(APPEND _link_deps "${_PSI_LDSCRIPT}")
    endif()

    # Overlays (libovis).  The overlay linker script names objects as the
    # link sees them, so an overlaid image links from its own directory
    # with objects named <source file>.o, the names OVIS_CONFIG uses.
    if(_PSI_OVIS_CONFIG AND _PSI_OVIS_AUTO)
        message(FATAL_ERROR "ps3_add_spu_image: OVIS_CONFIG and OVIS_AUTO are two ways to lay out overlays; use one")
    endif()
    if(_PSI_OVIS_CONFIG OR _PSI_OVIS_AUTO)
        if(_PSI_JOBBIN OR _PSI_JOBBIN_WRAP)
            message(FATAL_ERROR "ps3_add_spu_image: overlays (OVIS_CONFIG / OVIS_AUTO) are for SPU thread and task images, not jobs")
        endif()
        set(_ovis_tool_name cellOvisMkLdscript)
        if(_PSI_OVIS_AUTO)
            set(_ovis_tool_name cellOvisConfigAuto)
        endif()
        find_program(PS3_TOOL_${_ovis_tool_name}
            NAMES "${_ovis_tool_name}${_ps3_self_exe}" "${_ovis_tool_name}"
            PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
                  "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/target/release"
                  "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/target/debug"
            NO_DEFAULT_PATH)
        if(NOT PS3_TOOL_${_ovis_tool_name})
            message(FATAL_ERROR "ps3_add_spu_image: overlays need the ${_ovis_tool_name} host tool (in ${PS3DEV}/bin or ${PS3DK}/bin)")
        endif()
        set(_ovis_ld "${_spu_dir}/ovis.ld")
        set(_ovis_flags "${_spu_dir}/ovis.flags")
        set(_ovis_wrap_s "${_spu_dir}/ovis_wrap.s")
        set(_ovis_wrap_o "${_spu_dir}/ovis_wrap.o")
        if(_PSI_OVIS_CONFIG)
            if(IS_ABSOLUTE "${_PSI_OVIS_CONFIG}")
                set(_ovis_xml "${_PSI_OVIS_CONFIG}")
            else()
                set(_ovis_xml "${CMAKE_CURRENT_SOURCE_DIR}/${_PSI_OVIS_CONFIG}")
            endif()
            add_custom_command(
                OUTPUT "${_ovis_ld}" "${_ovis_flags}" "${_ovis_wrap_s}"
                COMMAND "${PS3_TOOL_cellOvisMkLdscript}"
                        "--ldscript=${_ovis_ld}" "--ldflags=${_ovis_flags}"
                        "--wrapper=${_ovis_wrap_s}" "${_ovis_xml}"
                DEPENDS "${_ovis_xml}"
                COMMENT "ps3-spu: overlay layout for ${_PSI_NAME}"
                VERBATIM)
        else()
            # the objects of the OVIS_AUTO sources, by the names the link uses
            set(_ovis_auto_objs)
            set(_ovis_auto_deps)
            foreach(src ${_PSI_OVIS_AUTO})
                get_filename_component(_in_name "${src}" NAME)
                list(FIND _spu_objs "${_spu_dir}/${_in_name}.o" _ovis_idx)
                if(_ovis_idx LESS 0)
                    message(FATAL_ERROR "ps3_add_spu_image: OVIS_AUTO source ${src} is not in SOURCES")
                endif()
                list(APPEND _ovis_auto_objs "${_in_name}.o")
                list(APPEND _ovis_auto_deps "${_spu_dir}/${_in_name}.o")
            endforeach()
            add_custom_command(
                OUTPUT "${_ovis_ld}" "${_ovis_flags}" "${_ovis_wrap_s}"
                COMMAND "${PS3_TOOL_cellOvisConfigAuto}"
                        "--ldscript=${_ovis_ld}" "--ldflags=${_ovis_flags}"
                        "--wrapper=${_ovis_wrap_s}" ${_ovis_auto_objs}
                WORKING_DIRECTORY "${_spu_dir}"
                DEPENDS ${_ovis_auto_deps}
                COMMENT "ps3-spu: automatic overlays for ${_PSI_NAME}"
                VERBATIM)
        endif()
        add_custom_command(
            OUTPUT "${_ovis_wrap_o}"
            COMMAND "${PS3_SPU_GCC}" -c "${_ovis_wrap_s}" -o "${_ovis_wrap_o}"
            DEPENDS "${_ovis_wrap_s}"
            COMMENT "ps3-spu: ${_PSI_NAME}/ovis_wrap.s"
            VERBATIM)
        set(_spu_link_objs)
        foreach(o ${_spu_objs})
            get_filename_component(_o_name "${o}" NAME)
            list(APPEND _spu_link_objs "${_o_name}")
        endforeach()
        list(APPEND _spu_link_objs ovis_wrap.o)
        # response file: --no-overlays plus one --wrap per wrapped function
        list(APPEND _spu_link_flags "-T" "${_ovis_ld}" "@${_ovis_flags}")
        list(APPEND _link_deps "${_ovis_ld}" "${_ovis_flags}" "${_ovis_wrap_o}")
        list(APPEND _PSI_LIBS ovis)
    endif()
    # Wrap multi-lib lists in --start-group/--end-group so the linker
    # re-scans for cross-archive symbols (e.g. libspurs_job's _start
    # references cellSpursJobMain2 which lives in libspurs_jq).
    # Single-lib lists go through unwrapped - --start-group breaks
    # JOB CHAIN's hello-spu-job for unknown reasons.
    set(_spu_libs)
    list(LENGTH _PSI_LIBS _spu_libs_count)
    if(_spu_libs_count GREATER 1)
        list(APPEND _spu_libs "-Wl,--start-group")
        foreach(lib ${_PSI_LIBS})
            list(APPEND _spu_libs "-l${lib}")
        endforeach()
        list(APPEND _spu_libs "-Wl,--end-group")
    else()
        foreach(lib ${_PSI_LIBS})
            list(APPEND _spu_libs "-l${lib}")
        endforeach()
    endif()

    # An image embedded as raw bytes cannot carry PPU references.  It is
    # linked under its final name (a scratch name would be recorded in
    # .note.spu_name), so the check script removes a refused image: the next
    # build then re-links it instead of picking up an image that failed.
    if(NOT _PSI_PPU_OBJECT AND NOT _PSI_JOBBIN_WRAP AND PS3_TOOL_spu_elf_to_ppu_obj)
        add_custom_command(
            OUTPUT "${_spu_elf}"
            COMMAND "${PS3_SPU_GCC}"
                    ${_spu_link_flags}
                    ${_spu_link_objs} ${_spu_libs}
                    -o "${_spu_elf_name}"
            COMMAND "${CMAKE_COMMAND}"
                    "-DPS3_SPU_CHECK_TOOL=${PS3_TOOL_spu_elf_to_ppu_obj}"
                    "-DPS3_SPU_ELF=${_spu_elf}"
                    -P "${_PS3_SELF_CMAKE_DIR}/ps3-spu-image-check.cmake"
            DEPENDS ${_link_deps} "${_PS3_SELF_CMAKE_DIR}/ps3-spu-image-check.cmake"
            WORKING_DIRECTORY "${_spu_dir}"
            COMMENT "ps3-spu: link ${_PSI_NAME}.elf"
            VERBATIM)
    else()
        add_custom_command(
            OUTPUT "${_spu_elf}"
            COMMAND "${PS3_SPU_GCC}"
                    ${_spu_link_flags}
                    ${_spu_link_objs} ${_spu_libs}
                    -o "${_spu_elf_name}"
            DEPENDS ${_link_deps}
            WORKING_DIRECTORY "${_spu_dir}"
            COMMENT "ps3-spu: link ${_PSI_NAME}.elf"
            VERBATIM)
    endif()

    # JOBBIN: the SPRX JOB-CHAIN dispatcher DMAs raw bytes from
    # descriptor.eaBinary straight into LS — no ELF wrapper.  Convert the
    # linked SPU ELF to a flat binary image via objcopy -O binary so
    # eaBinary points at the LS-image start (.SpuGUID magic at offset 0).
    #
    # JOBBIN_WRAP: SPURS JOB-QUEUE workloads need jobbin2 wrapper bytes:
    # a 0x100-byte ELF32/SPU prefix, a patched LS image at blob+0x100,
    # and a byte-correct CellSpursJobHeader template.  The independent
    # spu-elf-to-ppu-obj host tool emits a .ppu.o with .spu_image and
    # .spu_image.jobheader plus transition sidecars that the current
    # bin2s embedding path consumes.
    if(_PSI_JOBBIN_WRAP)
        if(NOT PS3_TOOL_spu_elf_to_ppu_obj AND NOT _ps3_jobbin2_use_reference_helper)
            message(FATAL_ERROR "ps3_add_spu_image: JOBBIN_WRAP needs spu-elf-to-ppu-obj (install it under ${PS3DEV}/bin, ${PS3DK}/bin, or put it on PATH)")
        endif()
        if(NOT CMAKE_HOST_WIN32 AND _ps3_jobbin2_use_reference_helper AND NOT PS3_TOOL_wine)
            message(FATAL_ERROR "ps3_add_spu_image: external-helper JOBBIN_WRAP requires wine on PATH")
        endif()
        if(NOT CMAKE_HOST_WIN32 AND _ps3_jobbin2_use_reference_helper AND NOT PS3_TOOL_ppu_lv2_gcc_dir)
            message(FATAL_ERROR "ps3_add_spu_image: external-helper JOBBIN_WRAP needs the external helper's compiler directory on wine PATH (set PS3_PPU_LV2_GCC_BIN_DIR env)")
        endif()
        find_program(PS3_PPU_OBJCOPY
            NAMES "${PS3_PPU_TARGET}-objcopy${_ps3_self_exe}"
                  "powerpc64-ps3-elf-objcopy${_ps3_self_exe}"
                  "powerpc64-ps3-elf-objcopy"
            PATHS "${PS3DEV}/ppu/bin"
            NO_DEFAULT_PATH)
        if(NOT PS3_PPU_OBJCOPY)
            message(FATAL_ERROR "ps3_add_spu_image: JOBBIN_WRAP requires powerpc64-ps3-elf-objcopy")
        endif()
        set(_spu_jobbin_dir "${_spu_dir}/jobbin")
        file(MAKE_DIRECTORY "${_spu_jobbin_dir}")
        set(_spu_jobbin_ppu_o   "${_spu_jobbin_dir}/${_PSI_NAME}.ppu.o")
        set(_spu_jobbin_blob    "${_spu_jobbin_dir}/${_PSI_NAME}.jobbin2")
        set(_spu_jobbin_bin     "${_spu_jobbin_dir}/${_PSI_NAME}.bin")
        set(_spu_jobheader_bin  "${_spu_jobbin_dir}/${_PSI_NAME}_jobheader.bin")
        if(NOT _ps3_jobbin2_use_reference_helper AND PS3_TOOL_spu_elf_to_ppu_obj)
            add_custom_command(
                OUTPUT "${_spu_jobbin_ppu_o}" "${_spu_jobbin_blob}" "${_spu_jobbin_bin}" "${_spu_jobheader_bin}"
                COMMAND "${PS3_TOOL_spu_elf_to_ppu_obj}"
                        wrap
                        --spu-elf "${_spu_elf}"
                        --output "${_spu_jobbin_ppu_o}"
                        --symbol-base "${_PSI_NAME}"
                        --emit-sidecars
                COMMAND ${CMAKE_COMMAND} -E copy "${_spu_jobbin_blob}" "${_spu_jobbin_bin}"
                DEPENDS "${_spu_elf}"
                COMMENT "ps3-spu: spu-elf-to-ppu-obj ${_PSI_NAME}.jobbin2"
                VERBATIM)
        elseif(CMAKE_HOST_WIN32)
            add_custom_command(
                OUTPUT "${_spu_jobbin_ppu_o}" "${_spu_jobbin_blob}" "${_spu_jobbin_bin}" "${_spu_jobheader_bin}"
                COMMAND ${CMAKE_COMMAND} -E copy "${_spu_elf}" "${_spu_jobbin_dir}/${_PSI_NAME}.elf"
                COMMAND "${PS3_TOOL_ref_spu_elf_to_ppu_obj}"
                        --format=jobbin2
                        --objcopy-style-symbol
                        "${_spu_jobbin_dir}/${_PSI_NAME}.elf"
                        "${_spu_jobbin_ppu_o}"
                COMMAND ${CMAKE_COMMAND} -E copy "${_spu_jobbin_blob}" "${_spu_jobbin_bin}"
                COMMAND "${PS3_PPU_OBJCOPY}" --output-target=binary
                        --only-section=.spu_image.jobheader
                        "${_spu_jobbin_ppu_o}" "${_spu_jobheader_bin}"
                DEPENDS "${_spu_elf}"
                COMMENT "ps3-spu: spu-elf-to-ppu-obj ${_PSI_NAME}.jobbin2 (reference helper)"
                VERBATIM)
        else()
            add_custom_command(
                OUTPUT "${_spu_jobbin_ppu_o}" "${_spu_jobbin_blob}" "${_spu_jobbin_bin}" "${_spu_jobheader_bin}"
                COMMAND ${CMAKE_COMMAND} -E copy "${_spu_elf}" "${_spu_jobbin_dir}/${_PSI_NAME}.elf"
                COMMAND ${CMAKE_COMMAND} -E env
                        "WINEPATH=Z:${PS3_TOOL_ppu_lv2_gcc_dir}"
                        "${PS3_TOOL_wine}"
                        "${PS3_TOOL_ref_spu_elf_to_ppu_obj}"
                        --format=jobbin2
                        --objcopy-style-symbol
                        "${_spu_jobbin_dir}/${_PSI_NAME}.elf"
                        "${_spu_jobbin_ppu_o}"
                COMMAND ${CMAKE_COMMAND} -E copy "${_spu_jobbin_blob}" "${_spu_jobbin_bin}"
                COMMAND "${PS3_PPU_OBJCOPY}" --output-target=binary
                        --only-section=.spu_image.jobheader
                        "${_spu_jobbin_ppu_o}" "${_spu_jobheader_bin}"
                DEPENDS "${_spu_elf}"
                COMMENT "ps3-spu: spu-elf-to-ppu-obj ${_PSI_NAME}.jobbin2 (wine reference helper)"
                VERBATIM)
        endif()
        ps3_bin2s(${target} "${_spu_jobbin_bin}")
        ps3_bin2s(${target} "${_spu_jobheader_bin}")
    elseif(_PSI_JOBBIN)
        if(NOT PS3_SPU_OBJCOPY)
            message(FATAL_ERROR "ps3_add_spu_image: JOBBIN requires spu-elf-objcopy at ${PS3DEV}/spu/bin")
        endif()
        set(_spu_jobbin_dir "${_spu_dir}/jobbin")
        file(MAKE_DIRECTORY "${_spu_jobbin_dir}")
        set(_spu_jobbin "${_spu_jobbin_dir}/${_PSI_NAME}.bin")
        # A flat image has no other place for the size of the zero memory, so
        # it holds .bss too.  Without the flag objcopy leaves .bss out, and the
        # job uses local store that its sizeBinary does not claim.
        add_custom_command(
            OUTPUT "${_spu_jobbin}"
            COMMAND "${PS3_SPU_OBJCOPY}" -O binary
                    --set-section-flags .bss=alloc,load,contents
                    "${_spu_elf}" "${_spu_jobbin}"
            DEPENDS "${_spu_elf}"
            COMMENT "ps3-spu: objcopy ${_PSI_NAME}.bin (flat job image)"
            VERBATIM)
        ps3_bin2s(${target} "${_spu_jobbin}")
    elseif(_PSI_PPU_OBJECT)
        set(_spu_obj_dir "${_spu_dir}/ppuobj")
        file(MAKE_DIRECTORY "${_spu_obj_dir}")
        set(_spu_ppu_o "${_spu_obj_dir}/${_PSI_NAME}.ppu.o")
        add_custom_command(
            OUTPUT "${_spu_ppu_o}"
            COMMAND "${PS3_TOOL_spu_elf_to_ppu_obj}"
                    wrap --format elf
                    --spu-elf "${_spu_elf}"
                    --output "${_spu_ppu_o}"
                    --symbol-base "${_PSI_NAME}"
            DEPENDS "${_spu_elf}"
            COMMENT "ps3-spu: spu-elf-to-ppu-obj ${_PSI_NAME}.elf"
            VERBATIM)
        set_source_files_properties("${_spu_ppu_o}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
        target_sources(${target} PRIVATE "${_spu_ppu_o}")
        # $<TARGET_OBJECTS> of an OBJECT library leaves external objects
        # out: a program that links the library gets the image this way
        get_target_property(_type ${target} TYPE)
        if(_type STREQUAL "OBJECT_LIBRARY")
            target_link_libraries(${target} INTERFACE "${_spu_ppu_o}")
        endif()
        set(_id "${_PSI_NAME}_bin")
        set(_sym "_binary_${_PSI_NAME}_elf")
        file(WRITE "${_spu_obj_dir}/${_id}.h.in"
"/* Generated by ps3_add_spu_image (PPU_OBJECT) - do not edit. */\n"
"#ifndef PS3_SPU_IMAGE_${_id}_H\n"
"#define PS3_SPU_IMAGE_${_id}_H\n"
"#ifdef __cplusplus\n"
"extern \"C\" {\n"
"#endif\n"
"extern const unsigned char ${_sym}_start[];\n"
"extern const unsigned char ${_sym}_end[];\n"
"#ifdef __cplusplus\n"
"}\n"
"#endif\n"
"#define ${_id} ${_sym}_start\n"
"#define ${_id}_end ${_sym}_end\n"
"#define ${_id}_size ((unsigned int)(${_sym}_end - ${_sym}_start))\n"
"#endif\n")
        configure_file("${_spu_obj_dir}/${_id}.h.in" "${_spu_obj_dir}/${_id}.h" COPYONLY)
        target_include_directories(${target} PRIVATE "${_spu_obj_dir}")
    else()
        # Embed the SPU ELF into the PPU target via bin2s.  Symbol
        # prefix derives from the basename: "<NAME>.bin" → "<NAME>_bin".
        ps3_bin2s(${target} "${_spu_elf}")
    endif()
endfunction()
cmake_policy(POP)

# -----------------------------------------------------------------------------
# Cg shader compilation: .vcg / .fcg → .vpo / .fpo → bin2s-embedded
# -----------------------------------------------------------------------------
# ps3_add_cg_shader(<target> <file>)
#
# Compiles a Cg shader through the cgcomp host tool (PSL1GHT-installed
# at $PS3DEV/bin/cgcomp) and embeds the resulting compiled-shader
# blob (.vpo for vertex / .fpo for fragment) into the PPU target via
# bin2s.  PPU code references the shader via the bin2s symbol set:
#
#   `vpshader.vcg` → bin2s output `vpshader_vpo[]` etc., header
#                    `vpshader_vpo.h`
#   `fpshader.fcg` → bin2s output `fpshader_fpo[]` etc., header
#                    `fpshader_fpo.h`
#
# Profile is auto-detected from the file extension: .vcg → -v
# (vertex), .fcg → -f (fragment).  This is the LEGACY path, kept for
# projects written against PSL1GHT's cgcomp: rsx-cg-compiler is the
# recommended compiler (ps3_add_cg_shader_rsxcgc), and a future release
# will need an explicit build flag to install cgcomp at all.
if(NOT _PS3_CG_PROBED)
    set(_PS3_CG_PROBED TRUE)
    set(_ps3_self_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_self_exe ".exe")
    endif()
    find_program(PS3_TOOL_cgcomp
        NAMES "cgcomp${_ps3_self_exe}" "cgcomp"
        PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
        NO_DEFAULT_PATH)
    # cgcomp is optional — only Cg-shader-using samples need it.
endif()

function(ps3_add_cg_shader target file)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_add_cg_shader: target '${target}' does not exist")
    endif()
    if(NOT PS3_TOOL_cgcomp)
        message(FATAL_ERROR "ps3_add_cg_shader: cgcomp not found at ${PS3DEV}/bin or ${PS3DK}/bin")
    endif()

    if(IS_ABSOLUTE "${file}")
        set(_input "${file}")
    else()
        set(_input "${CMAKE_CURRENT_SOURCE_DIR}/${file}")
    endif()
    if(NOT EXISTS "${_input}")
        message(FATAL_ERROR "ps3_add_cg_shader: input file does not exist: ${_input}")
    endif()

    # Detect profile from extension.
    get_filename_component(_ext "${_input}" EXT)
    get_filename_component(_stem "${_input}" NAME_WE)
    if(_ext STREQUAL ".vcg")
        set(_profile_arg "-v")
        set(_out_ext "vpo")
    elseif(_ext STREQUAL ".fcg")
        set(_profile_arg "-f")
        set(_out_ext "fpo")
    else()
        message(FATAL_ERROR "ps3_add_cg_shader: ${file} has unrecognised extension ${_ext} (expected .vcg or .fcg)")
    endif()

    set(_outdir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    file(MAKE_DIRECTORY "${_outdir}")
    set(_compiled "${_outdir}/${_stem}.${_out_ext}")

    add_custom_command(
        OUTPUT  "${_compiled}"
        COMMAND "${PS3_TOOL_cgcomp}" "${_profile_arg}" "${_input}" "${_compiled}"
        DEPENDS "${_input}"
        COMMENT "ps3-cg: ${_stem}.${_ext} → ${_stem}.${_out_ext}"
        VERBATIM)

    # Embed the compiled shader blob into the target.  bin2s names
    # the symbols off the file basename — `<stem>.<out_ext>` becomes
    # `<stem>_<out_ext>` per the dot-to-underscore convention.
    ps3_bin2s(${target} "${_compiled}")
endfunction()


# ps3_add_cg_shader_rsxcgc(<target> <file>)
#
# Same as ps3_add_cg_shader but compiles through rsx-cg-compiler instead
# of cgcomp.  Use this when the consumer code calls into the cellGcmCg*
# program-handle API (cellGcmCgInitProgram, cellGcmCgGetUCode,
# cellGcmCgGetNamedParameter, cellGcmSetVertexProgram, ...).
#
# Why a separate function instead of a flag on the cgcomp variant:
# rsx-cg-compiler emits CgBinaryProgram blobs (the established compiler-compatible —
# magic 0x00001b5b for VP, 0x00001b5c for FP).  cgcomp emits a
# different layout starting with "VP\0\0".  The cellGcmCg* helpers in
# libgcm_cmd.a walk the CgBinaryProgram layout directly; passing them
# a cgcomp blob crashes with a VM access violation in cellGcmCgGetUCode
# (the helper reads `prog->ucode` at +28, which lands on a cgcomp
# header byte that's not a valid offset).
#
# rsxLoadVertexProgram / rsxLoadFragmentProgramLocation (PSL1GHT) only
# understand the cgcomp layout, so samples that use the rsxLoad* path
# must keep using ps3_add_cg_shader.
if(NOT _PS3_RSXCGC_PROBED)
    set(_PS3_RSXCGC_PROBED TRUE)
    set(_ps3_rsxcgc_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_rsxcgc_exe ".exe")
    endif()
    find_program(PS3_TOOL_rsxcgc
        NAMES "rsx-cg-compiler${_ps3_rsxcgc_exe}" "rsx-cg-compiler"
        PATHS
            "${PS3DEV}/bin"
            "${PS3DK}/bin"
            "${CMAKE_CURRENT_LIST_DIR}/../tools/rsx-cg-compiler/build"
        NO_DEFAULT_PATH)
endif()

# ps3_add_cg_shader_rsxcgc(<target> <file> [NAME <stem>] [FLAGS <option>...])
#
# FLAGS: compiler options for this shader alone, after PS3_RSXCGC_FLAGS.
# NAME: stem of the output and its symbols instead of the file's, so that one
# source can be in a program more than once, built with different options.
cmake_policy(PUSH)
if(POLICY CMP0116)
    cmake_policy(SET CMP0116 NEW) # Interpret depfiles in the shader's build directory.
endif()
function(ps3_add_cg_shader_rsxcgc target file)
    cmake_parse_arguments(PARSE_ARGV 2 _PSR "" "NAME" "FLAGS")
    if(_PSR_UNPARSED_ARGUMENTS)
        message(WARNING "ps3_add_cg_shader_rsxcgc: ${file}: ignored arguments: ${_PSR_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_add_cg_shader_rsxcgc: target '${target}' does not exist")
    endif()
    if(NOT PS3_TOOL_rsxcgc)
        message(FATAL_ERROR "ps3_add_cg_shader_rsxcgc: rsx-cg-compiler not found "
                            "(checked ${PS3DEV}/bin, ${PS3DK}/bin, tools/rsx-cg-compiler/build)")
    endif()

    if(IS_ABSOLUTE "${file}")
        set(_input "${file}")
    else()
        set(_input "${CMAKE_CURRENT_SOURCE_DIR}/${file}")
    endif()
    if(NOT EXISTS "${_input}")
        message(FATAL_ERROR "ps3_add_cg_shader_rsxcgc: input file does not exist: ${_input}")
    endif()

    get_filename_component(_ext "${_input}" EXT)
    get_filename_component(_stem "${_input}" NAME_WE)
    if(_ext STREQUAL ".vcg")
        set(_profile_arg "sce_vp_rsx")
        set(_out_ext "vpo")
    elseif(_ext STREQUAL ".fcg")
        set(_profile_arg "sce_fp_rsx")
        set(_out_ext "fpo")
    else()
        message(FATAL_ERROR "ps3_add_cg_shader_rsxcgc: ${file} has unrecognised extension "
                            "${_ext} (expected .vcg or .fcg)")
    endif()
    if(_PSR_NAME)
        set(_stem "${_PSR_NAME}")
    endif()

    set(_outdir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    file(MAKE_DIRECTORY "${_outdir}")
    set(_compiled "${_outdir}/${_stem}.${_out_ext}")

    # PS3_RSXCGC_FLAGS: optional extra compiler flags as a CMake list
    # (e.g. -DPS3_RSXCGC_FLAGS=--general-lowering for lowering-path
    # acceptance runs).  Empty by default and expands to nothing.
    if(NOT DEFINED PS3_RSXCGC_FLAGS)
        set(PS3_RSXCGC_FLAGS "")
    endif()

    # The installed compiler may predate --depfile. Probe each executable
    # once per configure so an SDK upgrade takes effect on reconfiguration.
    string(SHA256 _key "${PS3_TOOL_rsxcgc}")
    get_property(_probed GLOBAL PROPERTY "_ps3_cg_depfile_${_key}" SET)
    if(NOT _probed)
        execute_process(COMMAND "${PS3_TOOL_rsxcgc}" --help
                        OUTPUT_VARIABLE _help ERROR_VARIABLE _help
                        RESULT_VARIABLE _rc TIMEOUT 10)
        set(_supported FALSE)
        if(_rc STREQUAL "0" AND _help MATCHES "[ \t]--depfile[ \t]")
            set(_supported TRUE)
        endif()
        set_property(GLOBAL PROPERTY "_ps3_cg_depfile_${_key}" "${_supported}")
    endif()
    get_property(_supported GLOBAL PROPERTY "_ps3_cg_depfile_${_key}")
    set(_dep_flags "")
    set(_dep_rule "")
    if(_supported)
        _ps3_warn_nmake_short_path()
        set(_dep_flags --depfile "${_compiled}.d")
        set(_dep_rule DEPFILE "${_compiled}.d")
    else()
        # Only a hint for users of old SDKs. Resolution belongs to the compiler.
        get_property(_warned GLOBAL PROPERTY _ps3_cg_include_warning)
        if(NOT _warned)
            file(STRINGS "${_input}" _includes LIMIT_COUNT 1
                 REGEX "^[ \t]*#[ \t]*include([ \t<\"]|$)")
            if(_includes)
                message(WARNING "The shader compiler ${PS3_TOOL_rsxcgc} lacks --depfile.\n"
                                "Changed includes will not trigger a rebuild of ${file}.\n"
                                "Install a newer SDK and configure again.")
                set_property(GLOBAL PROPERTY _ps3_cg_include_warning TRUE)
            endif()
        endif()
    endif()

    add_custom_command(
        OUTPUT  "${_compiled}"
        COMMAND "${PS3_TOOL_rsxcgc}" ${PS3_RSXCGC_FLAGS} ${_PSR_FLAGS} "-p" "${_profile_arg}"
                                      ${_dep_flags} "--emit-container" "${_compiled}" "${_input}"
        DEPENDS "${_input}"
        ${_dep_rule}
        COMMENT "ps3-rsxcgc: ${_stem}${_ext} → ${_stem}.${_out_ext}"
        VERBATIM)

    ps3_bin2s(${target} "${_compiled}")
endfunction()
cmake_policy(POP)


# ps3_add_pkg(<target> CONTENTID str
#                       [TITLE str] [APPID str]
#                       [ICON path] [SFOXML path] [PKGFILES dir])
#
# Builds an installable PS3 .pkg (the artifact a PS3 sees on a memory
# stick / USB / a .pkg drag onto RPCS3) for `target`, which must
# already have ps3_add_self() applied.
#
# Pipeline (matches the PSL1GHT ppu_rules .pkg recipe):
#
#   1. make_self_npdrm <stripped.elf> <pkg/USRDIR/EBOOT.BIN> <CONTENTID>
#   2. sfo --title "..." --appid "..." -f <SFOXML> <pkg/PARAM.SFO>
#   3. cp <ICON> <pkg/ICON0.PNG>
#   4. cp -r <PKGFILES>/* <pkg/>     (if PKGFILES dir exists)
#   5. pkg --contentid <CONTENTID> <pkg/> <target>.pkg
#   6. package_finalize <target>.gnpdrm.pkg
#
# CONTENTID is required (36 chars: "XX0000-AAAAAAAAA_00-USERNAMEXXXXXX0").
# RPCS3 namespaces its shader cache + per-game data by the title-id
# portion (chars 8..16 of the contentid), which is the reason this
# helper exists — installing as a .pkg lets RPCS3 cache shaders against
# a stable id rather than the .self path.
#
# TITLE defaults to the target name; APPID defaults to the title-id
# extracted from the contentid; ICON defaults to sdk/assets/ICON0.PNG;
# SFOXML defaults to cmake/templates/sfo.xml; PKGFILES defaults to
# the sample's pkg_files/ subdir if it exists.
if(NOT _PS3_PKG_PROBED)
    set(_PS3_PKG_PROBED TRUE)
    set(_ps3_self_exe "")
    if(CMAKE_HOST_WIN32)
        set(_ps3_self_exe ".exe")
    endif()
    foreach(tool make_self_npdrm pkg sfo package_finalize)
        find_program(PS3_TOOL_${tool}
            NAMES "${tool}${_ps3_self_exe}" "${tool}"
            PATHS "${PS3DEV}/bin" "${PS3DK}/bin"
            NO_DEFAULT_PATH)
    endforeach()
endif()

function(ps3_add_pkg target)
    cmake_parse_arguments(_PSP "" "TITLE;APPID;CONTENTID;ICON;SFOXML;PKGFILES" "" ${ARGN})

    if(NOT TARGET ${target})
        message(FATAL_ERROR "ps3_add_pkg: target '${target}' does not exist")
    endif()
    foreach(tool make_self_npdrm pkg sfo package_finalize)
        if(NOT PS3_TOOL_${tool})
            message(FATAL_ERROR
                "ps3_add_pkg: required host tool '${tool}${_ps3_self_exe}' not found.\n"
                "  Searched: ${PS3DEV}/bin and ${PS3DK}/bin.\n"
                "  sfo/pkg are native tools as of this SDK; an install that only has\n"
                "  sfo.py/pkg.py predates them. Re-extract the release zip,\n"
                "  or re-run scripts/build-host-tools-windows.sh and\n"
                "  scripts/install-host-tools.sh.\n"
                "  If you upgraded the SDK in place, also delete this build directory:\n"
                "  find_program() results are cached, so a tree configured against the\n"
                "  old install keeps its -NOTFOUND.")
        endif()
    endforeach()

    if(NOT _PSP_CONTENTID)
        message(FATAL_ERROR "ps3_add_pkg(${target}): CONTENTID is required (36-char "
                            "XX0000-AAAAAAAAA_00-USERNAMEXXXXXX0 string)")
    endif()
    string(LENGTH "${_PSP_CONTENTID}" _cid_len)
    if(NOT _cid_len EQUAL 36)
        message(WARNING "ps3_add_pkg(${target}): CONTENTID is ${_cid_len} chars, "
                        "expected 36.  Real PS3 hardware will reject the .pkg.")
    endif()

    if(NOT _PSP_TITLE)
        set(_PSP_TITLE "${target}")
    endif()
    # The 9-char title-id lives at chars 8..16 of the contentid.  It is the
    # field the console and RPCS3 actually key an install on, and PARAM.SFO's
    # TITLE_ID must agree with the .pkg's content id or the package installs
    # under one identity and announces another.
    string(SUBSTRING "${_PSP_CONTENTID}" 7 9 _ps3_cid_titleid)
    if(NOT _PSP_APPID)
        set(_PSP_APPID "${_ps3_cid_titleid}")
    elseif(NOT _PSP_APPID STREQUAL _ps3_cid_titleid)
        # Caught by hand across ~70 sample recipes this would be a coin flip;
        # a transposed digit here produces a .pkg that builds and installs and
        # then behaves strangely, so refuse rather than pick a winner.
        message(FATAL_ERROR
            "ps3_add_pkg(${target}): APPID '${_PSP_APPID}' does not match the "
            "title-id embedded in CONTENTID '${_PSP_CONTENTID}' "
            "(chars 8..16 are '${_ps3_cid_titleid}').\n"
            "  PARAM.SFO's TITLE_ID comes from APPID and the package identity "
            "comes from CONTENTID; they must be the same 9 characters.\n"
            "  Fix whichever is wrong, or drop APPID entirely and it is "
            "derived from CONTENTID.")
    endif()

    # Default icon: the toolchain's branded sdk/assets/ICON0.PNG.
    if(NOT _PSP_ICON)
        set(_PSP_ICON "${_PS3_TOOLCHAIN_ROOT}/sdk/assets/ICON0.PNG")
    endif()
    if(NOT EXISTS "${_PSP_ICON}")
        message(FATAL_ERROR "ps3_add_pkg(${target}): ICON not found: ${_PSP_ICON}")
    endif()

    # Default SFO XML — PSL1GHT-style template; TITLE/APPID overridable
    # from the command line via sfo's --title / --appid / -f flags.  bin/sfo
    # is the Rust SFO editor as of v0.12.1; its one-shot generator invocation
    # was verified byte-identical to the retired C tool's on this template.
    if(NOT _PSP_SFOXML)
        set(_PSP_SFOXML "${_PS3_SELF_CMAKE_DIR}/templates/sfo.xml")
    endif()
    if(NOT EXISTS "${_PSP_SFOXML}")
        message(FATAL_ERROR "ps3_add_pkg(${target}): SFOXML not found: ${_PSP_SFOXML}")
    endif()

    # The .self post-build chain lands a stripped .elf at
    # <out-dir>/<target>.elf (default <build-dir>/<target>.elf) — that's what
    # make_self_npdrm signs.  Packages (.pkg and .gnpdrm.pkg) follow the
    # same output directory.
    get_property(_self_out_dir TARGET ${target} PROPERTY PS3_SELF_OUTPUT_DIRECTORY)
    if(NOT _self_out_dir)
        if(PS3_SELF_OUTPUT_DIRECTORY)
            set(_self_out_dir "${PS3_SELF_OUTPUT_DIRECTORY}")
        else()
            set(_self_out_dir "${CMAKE_CURRENT_BINARY_DIR}")
        endif()
    endif()
    get_filename_component(_self_out_dir "${_self_out_dir}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")

    set(_stripped  "${_self_out_dir}/${target}.elf")
    set(_pkg_dir   "${CMAKE_CURRENT_BINARY_DIR}/pkg")
    set(_pkg_out   "${_self_out_dir}/${target}.pkg")
    set(_pkg_npdrm "${_self_out_dir}/${target}.gnpdrm.pkg")

    # Optional pkg_files/ overlay (e.g. hello-ppu-png uses this).
    if(NOT _PSP_PKGFILES)
        if(EXISTS "${CMAKE_CURRENT_BINARY_DIR}/pkg_files")
            set(_PSP_PKGFILES "${CMAKE_CURRENT_BINARY_DIR}/pkg_files")
        else()
            set(_PSP_PKGFILES "${CMAKE_CURRENT_SOURCE_DIR}/pkg_files")
        endif()
    endif()
    if(EXISTS "${_PSP_PKGFILES}")
        set(_pkg_overlay_cmd
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_PSP_PKGFILES}" "${_pkg_dir}")
    else()
        set(_pkg_overlay_cmd "")
    endif()

    add_custom_command(
        OUTPUT "${_pkg_out}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_pkg_dir}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_pkg_dir}/USRDIR"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_self_out_dir}"
        COMMAND "${PS3_TOOL_make_self_npdrm}" "${_stripped}"
                "${_pkg_dir}/USRDIR/EBOOT.BIN" "${_PSP_CONTENTID}"
        COMMAND "${PS3_TOOL_sfo}"
                --title "${_PSP_TITLE}" --appid "${_PSP_APPID}"
                -f "${_PSP_SFOXML}" "${_pkg_dir}/PARAM.SFO"
        COMMAND "${CMAKE_COMMAND}" -E copy "${_PSP_ICON}" "${_pkg_dir}/ICON0.PNG"
        ${_pkg_overlay_cmd}
        COMMAND "${PS3_TOOL_pkg}"
                --contentid "${_PSP_CONTENTID}" "${_pkg_dir}/" "${_pkg_out}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${_pkg_out}" "${_pkg_npdrm}"
        COMMAND "${PS3_TOOL_package_finalize}" "${_pkg_npdrm}"
        DEPENDS "${_stripped}" "${_PSP_ICON}" "${_PSP_SFOXML}"
        BYPRODUCTS "${_pkg_dir}" "${_pkg_npdrm}"
        COMMENT "ps3-pkg: ${target}.pkg (CONTENTID=${_PSP_CONTENTID})"
        VERBATIM)

    add_custom_target(${target}_pkg ALL DEPENDS "${_pkg_out}")
    add_dependencies(${target}_pkg ${target})
endfunction()

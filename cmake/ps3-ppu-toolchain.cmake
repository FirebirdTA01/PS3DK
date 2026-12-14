# PS3 Custom Toolchain — CMake toolchain file for the PPU
# (powerpc64-ps3-elf).
#
# Use with:
#   cmake -S <sample-dir> -B build \
#         -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
#   cmake --build build
#
# Reads $PS3DEV / $PS3DK from the environment (set by sourcing
# scripts/env.sh on Linux or running setup.cmd on Windows).  The PPU
# GCC driver also reads $PS3DK at link time via getenv() in its
# LIB_LV2_SPEC, so -L resolves automatically against $PS3DK/ppu/lib.
#
# Helper module cmake/ps3-self.cmake provides ps3_add_self(target),
# which wires the strip / sprxlinker / make_self / fself post-build
# chain.  Sample CMakeLists pull it in via `include(ps3-self)`.

set(CMAKE_SYSTEM_NAME      Generic)
set(CMAKE_SYSTEM_PROCESSOR powerpc64)
set(CMAKE_CROSSCOMPILING   TRUE)

# -----------------------------------------------------------------------------
# Locate $PS3DEV + $PS3DK
# -----------------------------------------------------------------------------
if(NOT DEFINED ENV{PS3DEV} AND NOT DEFINED PS3DEV)
    message(FATAL_ERROR
        "PS3DEV is not set in the environment.\n"
        "  Linux:   source scripts/env.sh\n"
        "  Windows: cd %PS3DK% && setup.cmd")
endif()
set(PS3DEV "$ENV{PS3DEV}" CACHE PATH "PS3 toolchain install root")

if(DEFINED ENV{PS3DK})
    set(PS3DK "$ENV{PS3DK}" CACHE PATH "PS3 SDK runtime root (umbrella)")
else()
    set(PS3DK "${PS3DEV}/ps3dk" CACHE PATH "PS3 SDK runtime root (umbrella)")
endif()

set(PS3_PPU_TARGET "powerpc64-ps3-elf")

# -----------------------------------------------------------------------------
# Toolchain executables
# -----------------------------------------------------------------------------
# Add .exe suffix on Windows hosts where the prebuilt release lives.
set(_ps3_exe "")
if(CMAKE_HOST_WIN32)
    set(_ps3_exe ".exe")
endif()

set(CMAKE_C_COMPILER   "${PS3DEV}/ppu/bin/${PS3_PPU_TARGET}-gcc${_ps3_exe}"     CACHE FILEPATH "")
set(CMAKE_CXX_COMPILER "${PS3DEV}/ppu/bin/${PS3_PPU_TARGET}-g++${_ps3_exe}"     CACHE FILEPATH "")
set(CMAKE_ASM_COMPILER "${PS3DEV}/ppu/bin/${PS3_PPU_TARGET}-gcc${_ps3_exe}"     CACHE FILEPATH "")
set(CMAKE_AR           "${PS3DEV}/ppu/bin/${PS3_PPU_TARGET}-ar${_ps3_exe}"      CACHE FILEPATH "")
set(CMAKE_RANLIB       "${PS3DEV}/ppu/bin/${PS3_PPU_TARGET}-ranlib${_ps3_exe}"  CACHE FILEPATH "")
set(CMAKE_STRIP        "${PS3DEV}/ppu/bin/${PS3_PPU_TARGET}-strip${_ps3_exe}"   CACHE FILEPATH "")
set(CMAKE_OBJCOPY      "${PS3DEV}/ppu/bin/${PS3_PPU_TARGET}-objcopy${_ps3_exe}" CACHE FILEPATH "")
set(CMAKE_OBJDUMP      "${PS3DEV}/ppu/bin/${PS3_PPU_TARGET}-objdump${_ps3_exe}" CACHE FILEPATH "")

# Try-compile mode, chosen from what the prefix actually contains.
#
# STATIC_LIBRARY stops CMake linking a default executable, which cannot work
# while the SDK is still being built: the LV2 startfiles do not exist yet.
# That is the only case it is needed for, and it is not free -- a try-compile
# that never links makes every check_function_exists() / check_symbol_exists()
# succeed, because the system resolves at compile time and nothing ever
# looks for the definition. Against an installed SDK that silently answers YES
# to everything: libzip's configure found clonefile, arc4random and the MSVC
# _fseeki64 family on a PS3 target and then failed on <sys/attr.h>. 24 of its
# 33 probes were false positives.
#
# So: if the startfiles are present we are building against a finished SDK,
# executables link, and EXECUTABLE mode makes the probes tell the truth. If
# they are absent we are mid-bootstrap and STATIC_LIBRARY is still correct.
if(EXISTS "${PS3DK}/ppu/lib/lv2-crt0.o")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
else()
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
endif()

# -----------------------------------------------------------------------------
# Search-path policy
# -----------------------------------------------------------------------------
# Header / library lookups should hit $PS3DEV/ppu and $PS3DK/ppu only —
# the host's own /usr/include is irrelevant for a cross-target.  We
# explicitly INCLUDE programs from default paths because the build
# host's tools (cmake, ninja, python) need to be found.
set(CMAKE_FIND_ROOT_PATH "${PS3DEV}/ppu" "${PS3DK}/ppu")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# -----------------------------------------------------------------------------
# Default flags — match samples/.../Makefile + PSL1GHT's MACHDEP
# -----------------------------------------------------------------------------
# -mcpu=cell selects the Cell PPE; -mhard-float / -fmodulo-sched are
# the same flags ppu_rules emits via $(MACHDEP).  -ffunction-sections /
# -fdata-sections put each function and object in its own section, and
# the linker's --gc-sections (added below) drops the ones nothing reaches.
#
# --gc-sections is on by default since the compact-.opd fix in binutils
# patch 0004: functions reached only through a compact .opd descriptor
# (callbacks handed to the kernel by address, such as
# cellGcmSetFlipHandler) are kept.  Every sample in the SDK builds and
# boots the same with and without it, and its SELF is 43% smaller in
# total (median sample 0.56x).  PRX modules (ps3_add_prx) link with it
# too: modules linked with it load, start, run and unload on the console
# as before.
#
# -DPS3_NO_GC_SECTIONS=ON links without --gc-sections.  Use it to rule
# the flag out while chasing a crash in which data or a function looks
# missing at run time, or for code that reaches a symbol only through an
# address the linker cannot see (a hand-written table of absolute
# addresses, a symbol looked up by name at run time).  The cost is a
# larger image: unreferenced functions and data from every object and
# archive member the link pulls in stay in it.
option(PS3_NO_GC_SECTIONS "Link PPU executables and PRX modules without --gc-sections" OFF)
set(_ps3_ppu_machdep "-mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections")
set(CMAKE_C_FLAGS_INIT   "${_ps3_ppu_machdep}")
set(CMAKE_CXX_FLAGS_INIT "${_ps3_ppu_machdep}")
set(CMAKE_ASM_FLAGS_INIT "-mcpu=cell")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_ps3_ppu_machdep}")
# A directory link option, not CMAKE_EXE_LINKER_FLAGS_INIT: the init value
# reaches the cache only on the first configure, so flipping the option in an
# existing build directory would not take effect.  CMake reads this file
# more than once in a configure, hence the IN_LIST guard.
get_directory_property(_ps3_link_options LINK_OPTIONS)
if(NOT PS3_NO_GC_SECTIONS AND NOT "-Wl,--gc-sections" IN_LIST _ps3_link_options)
    add_link_options(-Wl,--gc-sections)
endif()

# Per-config defaults.  Release-with-warnings matches the
# samples/.../Makefile's CFLAGS = -O2 -Wall.
set(CMAKE_C_FLAGS_RELEASE_INIT   "-O2 -Wall")
set(CMAKE_CXX_FLAGS_RELEASE_INIT "-O2 -Wall")
set(CMAKE_C_FLAGS_DEBUG_INIT     "-O0 -g -Wall")
set(CMAKE_CXX_FLAGS_DEBUG_INIT   "-O0 -g -Wall")

# -----------------------------------------------------------------------------
# SDK include paths
# -----------------------------------------------------------------------------
# $PS3DK/ppu/include holds our the platform ABI-style headers (cell/*.h, sys/*.h)
# and the simdmath subtree.  The PPU GCC driver doesn't auto-add this;
# samples need it for `#include <cell/gcm.h>` etc.
include_directories(SYSTEM "${PS3DK}/ppu/include")
if(IS_DIRECTORY "${PS3DK}/ppu/include/simdmath")
    include_directories(SYSTEM "${PS3DK}/ppu/include/simdmath")
endif()

# Default to C++17.  Individual targets override via target_compile_features
# or a per-target CMAKE_CXX_STANDARD.
if(NOT DEFINED CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17 CACHE STRING "C++ standard")
endif()

# -----------------------------------------------------------------------------
# Always link librt explicitly before the GCC driver's auto-injected
# `--start-group -lsysbase -lc -lrt -llv2 --end-group`.
# -----------------------------------------------------------------------------
# Both libc's `init_metalock` (lock_internal.c) and librt's
# `__glob_file_init` (globfile.c) are declared `__attribute__((constructor(105)))`,
# i.e. the same priority.  Within a priority bucket, .ctors order is
# input-link order.  __do_global_ctors_aux iterates .ctors in REVERSE,
# so the entry pulled in *first* runs *last*.  When the link line
# only contains the spec-injected group, libc's lock_internal.c.o is
# pulled before librt's globfile.c.o, which means __glob_file_init
# ends up running before init_metalock.  __glob_file_init calls
# `strdup("/")` → `malloc` → `__libc_auto_lock_allocate(metaLock)`,
# which then `sys_lwmutex_lock`s a still-zero metaLock → returns
# error → `abort()`.  Symptom: the SELF prints only "Abort called."
# from sys_tty_write before exit.
#
# An explicit `-lrt` placed before the user's libs forces librt's
# globfile.c.o into the link first, so its .ctors entry sorts before
# libc's, and reverse iteration runs init_metalock first.  The legacy
# Makefile-driven samples were quietly relying on this — every sample
# Makefile placed `-lrt` ahead of the spec's group via $(LIBS).
link_libraries(rt)

# -----------------------------------------------------------------------------
# Make ps3-self.cmake findable via include() from sample CMakeLists
# -----------------------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")

# Profiler opt-ins (PS3_PROF_WAITS, PS3_PROF_LIVE_AUTOSTART, PS3_PROF_AUTO). Their modules run after project()
# has measured the actual pointer width, through one CMAKE_PROJECT_INCLUDE file (CMake 3.28 takes one only).
include("${CMAKE_CURRENT_LIST_DIR}/ps3-prof-register.cmake")

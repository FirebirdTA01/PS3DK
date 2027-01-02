# Compatibility entry for -DCMAKE_PROJECT_INCLUDE. The PPU toolchain also
# selects this module with -DPS3_LOADER_HOOK=ON.
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/ps3-loader-hook.cmake")

cmake_minimum_required(VERSION 3.20)
project(mstream_resample_run_regression C ASM)
option(PS3TC_REGRESSION_HOST_STUB "Host cannot run SPU code" OFF)
if(PS3TC_REGRESSION_HOST_STUB)
    return()
endif()
include(ps3-self)
add_executable(mstream-resample-run main.c)
target_compile_features(mstream-resample-run PRIVATE c_std_11)
target_compile_options(mstream-resample-run PRIVATE -Wall -Wextra -Werror=implicit-function-declaration)
target_link_libraries(mstream-resample-run PRIVATE lv2)
# The options of libmstream's worker (sdk/libmstream/Makefile SPU_CFLAGS): the bits of the
# interpolation depend on one rounding for each operation.
ps3_add_spu_image(mstream-resample-run
    NAME spu
    SOURCES spu/main.c
    CFLAGS -Os -std=c11 -ffp-contract=off -Wall -Wextra -Werror -I${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/libmstream)
ps3_add_self(mstream-resample-run)

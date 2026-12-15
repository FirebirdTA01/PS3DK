/* Compile-time value pins for the CELL_GCM_* constant families added to
 * <cell/gcm/gcm_enum.h> and <cell/gcm/gcm_methods.h>.
 *
 * Compiled under -Wall -Wextra -Werror in C99, C++98 and C++17 across
 * ILP32, LP64 and SPU by tests/sdk/gcm-constants-test.sh.
 * Fails to compile against v0.38.0 headers where these constants were absent. */

#include <cell/gcm.h>

/* Portable compile-time integer constant check (C99, C++98, C++17, no warnings). */
#define PIN_CONST(name, expected) \
    extern char pin_const_##name[((unsigned int)(name) == (unsigned int)(expected)) ? 1 : -1]

/* ---- gcm_enum.h: Context DMA and 2D object handles ---- */
PIN_CONST(CELL_GCM_CONTEXT_DMA_MEMORY_FRAME_BUFFER,  0xFEED0000u);
PIN_CONST(CELL_GCM_CONTEXT_DMA_MEMORY_HOST_BUFFER,   0xFEED0001u);
PIN_CONST(CELL_GCM_CONTEXT_DMA_NOTIFY_MAIN_0,        0x6660420Fu);
PIN_CONST(CELL_GCM_CONTEXT_DMA_REPORT_LOCATION_MAIN, 0xbad68000u);
PIN_CONST(CELL_GCM_CONTEXT_DMA_TO_MEMORY_GET_REPORT, 0x66626660u);
PIN_CONST(CELL_GCM_CONTEXT_SURFACE2D,                0x313371C3u);
PIN_CONST(CELL_GCM_CONTEXT_SWIZZLE2D,                0x31337A73u);

/* ---- gcm_enum.h: API binding mode selectors ---- */
PIN_CONST(CELL_GCM_C,                                0u);
PIN_CONST(CELL_GCM_CPP_IMPLICIT,                     1u);
PIN_CONST(CELL_GCM_CPP_EXPLICIT_METHOD,              2u);
PIN_CONST(CELL_GCM_CPP_EXPLICIT_NAMESPACE,           3u);
PIN_CONST(CELL_GCM_CPP_EXPLICIT_PRIVATE,             4u);

/* ---- gcm_enum.h: Display, IO, and initialization sizing ---- */
PIN_CONST(CELL_GCM_DISPLAY_MAXID,                    8u);
PIN_CONST(CELL_GCM_INIT_STATE_OFFSET,                0x1000u);
PIN_CONST(CELL_GCM_IO_PAGE_SIZE,                     0x100000u);

/* ---- gcm_enum.h: Notify area IO addresses and main-memory limits ---- */
PIN_CONST(CELL_GCM_NOTIFY_IO_ADDRESS_BASE,           0x0f100000u);
PIN_CONST(CELL_GCM_NOTIFY_IO_ADDRESS_SIZE,           0x00000200u);
PIN_CONST(CELL_GCM_NOTIFY_MAIN_ALIGN_SIZE,           64u);
PIN_CONST(CELL_GCM_NOTIFY_MAIN_MAX_COUNT,            8u);

/* ---- gcm_enum.h: Report area IO addresses and main-memory limits ---- */
PIN_CONST(CELL_GCM_REPORT_IO_ADDRESS_BASE,           0x0e000000u);
PIN_CONST(CELL_GCM_REPORT_IO_ADDRESS_SIZE,           0x01000000u);
PIN_CONST(CELL_GCM_REPORT_MAIN_ALIGN_SIZE,           16u);
PIN_CONST(CELL_GCM_REPORT_MAIN_MAX_COUNT,            0x100000u);
PIN_CONST(CELL_GCM_GET_REPORT_PERF_COUNT,            2048u);

/* ---- gcm_enum.h: Hardware, texture, shader, and query limits ---- */
PIN_CONST(CELL_GCM_MAX_DRIVER_QUERIES,               2048u);
PIN_CONST(CELL_GCM_MAX_LOD_COUNT,                    13u);
PIN_CONST(CELL_GCM_MAX_METHOD_COUNT,                 2047u);
PIN_CONST(CELL_GCM_MAX_RT_DIMENSION,                 4096u);
PIN_CONST(CELL_GCM_MAX_SHADER_TEXCOORD_COUNT,        10u);
PIN_CONST(CELL_GCM_MAX_TEXIMAGE_COUNT,               16u);
PIN_CONST(CELL_GCM_MAX_TEX_DIMENSION,                4096u);
PIN_CONST(CELL_GCM_MAX_USER_QUERIES,                 2048u);
PIN_CONST(CELL_GCM_MAX_USER_SEMAPHORES,              256u);
PIN_CONST(CELL_GCM_MAX_VERTEX_TEXTURE,               4u);
PIN_CONST(CELL_GCM_VTXPRG_MAX_CONST,                 468u);
PIN_CONST(CELL_GCM_VTXPRG_MAX_INST,                  512u);

/* ---- gcm_methods.h: Command-buffer method header encoding ---- */
PIN_CONST(CELL_GCM_COUNT_SHIFT,                      18u);
PIN_CONST(CELL_GCM_METHOD_FLAG_CALL,                 0x00000002u);
PIN_CONST(CELL_GCM_METHOD_FLAG_JUMP,                 0x20000000u);
PIN_CONST(CELL_GCM_METHOD_FLAG_NON_INCREMENT,        0x40000000u);
PIN_CONST(CELL_GCM_METHOD_FLAG_RETURN,               0x00020000u);

/* ---- gcm_methods.h: Driver method offsets ---- */
PIN_CONST(CELL_GCM_DRIVER_FLIP,                      0x0000E924u);
PIN_CONST(CELL_GCM_DRIVER_INTERRUPT,                 0x0000EB00u);
PIN_CONST(CELL_GCM_DRIVER_QUEUE,                     0x0000E944u);

/* ---- gcm_methods.h: NV0039 memory-to-memory DMA method offsets ---- */
PIN_CONST(CELL_GCM_NV0039_SET_OBJECT,                0x00002000u);
PIN_CONST(CELL_GCM_NV0039_OFFSET_IN,                 0x0000230Cu);
PIN_CONST(CELL_GCM_NV0039_BUFFER_NOTIFY,             0x00002328u);

/* ---- gcm_methods.h: NV3062 2D surface context method offsets ---- */
PIN_CONST(CELL_GCM_NV3062_SET_OBJECT,                0x00006000u);
PIN_CONST(CELL_GCM_NV3062_SET_COLOR_FORMAT,          0x00006300u);
PIN_CONST(CELL_GCM_NV3062_SET_OFFSET_DESTIN,         0x0000630Cu);

/* ---- gcm_methods.h: NV3089 scaled image blit method offsets ---- */
PIN_CONST(CELL_GCM_NV3089_SET_OBJECT,                0x0000C000u);
PIN_CONST(CELL_GCM_NV3089_SET_OPERATION,             0x0000C304u);
PIN_CONST(CELL_GCM_NV3089_IMAGE_IN,                  0x0000C40Cu);

/* ---- gcm_methods.h: NV308A inline image-from-CPU method offsets ---- */
PIN_CONST(CELL_GCM_NV308A_SET_OBJECT,                0x0000A000u);
PIN_CONST(CELL_GCM_NV308A_POINT,                     0x0000A304u);
PIN_CONST(CELL_GCM_NV308A_COLOR,                     0x0000A400u);

/* ---- gcm_methods.h: NV309E swizzled 2D surface method offsets ---- */
PIN_CONST(CELL_GCM_NV309E_SET_OBJECT,                0x00008000u);
PIN_CONST(CELL_GCM_NV309E_SET_FORMAT,                0x00008300u);
PIN_CONST(CELL_GCM_NV309E_SET_OFFSET,                0x00008304u);

/* ---- gcm_methods.h: NV406E FIFO channel and semaphore method offsets ---- */
PIN_CONST(CELL_GCM_NV406E_SET_REFERENCE,             0x00000050u);
PIN_CONST(CELL_GCM_NV406E_SEMAPHORE_OFFSET,          0x00000064u);
PIN_CONST(CELL_GCM_NV406E_SEMAPHORE_RELEASE,         0x0000006cu);

/* ---- gcm_methods.h: NV4097 3D engine method offsets ---- */
PIN_CONST(CELL_GCM_NV4097_SET_OBJECT,                0x00000000u);
PIN_CONST(CELL_GCM_NV4097_NO_OPERATION,              0x00000100u);
PIN_CONST(CELL_GCM_NV4097_WAIT_FOR_IDLE,             0x00000110u);
PIN_CONST(CELL_GCM_NV4097_SET_SURFACE_FORMAT,        0x00000208u);
PIN_CONST(CELL_GCM_NV4097_SET_BLEND_ENABLE,          0x00000310u);
PIN_CONST(CELL_GCM_NV4097_SET_VIEWPORT_HORIZONTAL,   0x00000a00u);
PIN_CONST(CELL_GCM_NV4097_DRAW_ARRAYS,               0x00001814u);
PIN_CONST(CELL_GCM_NV4097_SET_TEXTURE_OFFSET,        0x00001a00u);
PIN_CONST(CELL_GCM_NV4097_CLEAR_SURFACE,             0x00001d94u);
PIN_CONST(CELL_GCM_NV4097_SET_TRANSFORM_CONSTANT,    0x00001f00u);
PIN_CONST(CELL_GCM_NV4097_SET_TRANSFORM_BRANCH_BITS, 0x00001ff8u);

int gcm_constants_test_tu(void)
{
    return (int)(CELL_GCM_NV4097_CLEAR_SURFACE & 1u);
}

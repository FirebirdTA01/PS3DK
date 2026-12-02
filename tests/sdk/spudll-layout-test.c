/*
 * spudll-layout-test.c - the records <cell/spudll.h> exchanges with the
 * SPU-module library must have the system layout in both PPU data models:
 * the configuration's symbol values are 32-bit, and the handle is a
 * 16-byte-aligned 256-byte block.
 *
 * Compiled (not run) by spudll-layout-test.sh; every assert is a
 * compile-time check.
 */
#include <stddef.h>
#include <cell/spudll.h>
#include <cell/spudll/error.h>
#include <cell/spudll/spudll_types.h>

#if defined(__cplusplus)
#define LAYOUT_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define LAYOUT_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define SIZE(T, n)   LAYOUT_ASSERT(sizeof(T) == (n), #T " size")
#define ALIGN(T, n)  LAYOUT_ASSERT(__alignof__(T) == (n), #T " alignment")
#define AT(T, f, n)  LAYOUT_ASSERT(offsetof(T, f) == (n), #T "." #f " offset")
#define W(T, f, n)   LAYOUT_ASSERT(sizeof(((T *)0)->f) == (n), #T "." #f " width")

SIZE(CellSpudllHandleConfig, 64);
ALIGN(CellSpudllHandleConfig, 4);
AT(CellSpudllHandleConfig, mode, 0);
AT(CellSpudllHandleConfig, dmaTag, 4);
AT(CellSpudllHandleConfig, numMaxReferred, 8);
AT(CellSpudllHandleConfig, numMaxDepend, 12);
AT(CellSpudllHandleConfig, unresolvedSymbolValueForFunc, 16);
AT(CellSpudllHandleConfig, unresolvedSymbolValueForObject, 20);
AT(CellSpudllHandleConfig, unresolvedSymbolValueForOther, 24);
AT(CellSpudllHandleConfig, __reserved__, 28);
W(CellSpudllHandleConfig, unresolvedSymbolValueForFunc, 4);
W(CellSpudllHandleConfig, unresolvedSymbolValueForObject, 4);
W(CellSpudllHandleConfig, unresolvedSymbolValueForOther, 4);

SIZE(CellSpudllHandle, 256);
ALIGN(CellSpudllHandle, 16);
LAYOUT_ASSERT(sizeof(CellSpudllHandle) == CELL_SPUDLL_HANDLE_SIZE, "handle size constant");
LAYOUT_ASSERT(CELL_SPUDLL_ERROR_FATAL == CELL_ERROR_CAST(0x80410613), "last error code");

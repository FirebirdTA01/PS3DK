/*
 * usbpspcm-layout-test.c - the records <cell/usbpspcm.h> exchanges with the
 * PSP-communication library must have the system layout in both PPU data
 * models: the library reads the init parameter by byte offset, and its
 * pointers are 32-bit PRX pointers.
 *
 * Compiled (not run) by usbpspcm-layout-test.sh; every assert is a
 * compile-time check.
 */
#include <stddef.h>
#include <cell/usbpspcm.h>

#if defined(__cplusplus)
#define LAYOUT_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define LAYOUT_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define SIZE(T, n)   LAYOUT_ASSERT(sizeof(T) == (n), #T " size")
#define AT(T, f, n)  LAYOUT_ASSERT(offsetof(T, f) == (n), #T "." #f " offset")
#define W(T, f, n)   LAYOUT_ASSERT(sizeof(((T *)0)->f) == (n), #T "." #f " width")

SIZE(CellUsbPspcmInitParam, 32);
AT(CellUsbPspcmInitParam, size, 0);
AT(CellUsbPspcmInitParam, numDev, 4);
AT(CellUsbPspcmInitParam, numCh, 8);
AT(CellUsbPspcmInitParam, pool, 12);
AT(CellUsbPspcmInitParam, poolSize, 16);
AT(CellUsbPspcmInitParam, priority, 20);
AT(CellUsbPspcmInitParam, stackSize, 24);
AT(CellUsbPspcmInitParam, defaultTitle, 28);
W(CellUsbPspcmInitParam, size, 4);
W(CellUsbPspcmInitParam, pool, 4);
W(CellUsbPspcmInitParam, poolSize, 4);
W(CellUsbPspcmInitParam, stackSize, 4);
W(CellUsbPspcmInitParam, defaultTitle, 4);

SIZE(CellUsbPspcmConnectStat, 72);
AT(CellUsbPspcmConnectStat, addr, 0);
AT(CellUsbPspcmConnectStat, stat, 4);
AT(CellUsbPspcmConnectStat, title, 8);

LAYOUT_ASSERT(CELL_USBPSPCM_ERROR_NOT_INITIALIZED == CELL_ERROR_CAST(0x80110401), "first error code");
LAYOUT_ASSERT(CELL_USBPSPCM_ERROR_NO_DATA == CELL_ERROR_CAST(0x8011040C), "last error code");

/* The callback type takes the connect record. */
static int on_connect(const CellUsbPspcmConnectStat *s) { return (int)s->stat; }
int register_cb(void) { return cellUsbPspcmRegister(on_connect); }

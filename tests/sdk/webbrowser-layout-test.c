/*
 * webbrowser-layout-test.c - the records <cell/sysutil_webbrowser.h> hands to the
 * browser PRX must have the system layout in both PPU data models: the PRX
 * reads them by byte offset, and every pointer and callback inside a record
 * is a 32-bit PRX pointer.

 * Compiled (not run) by webbrowser-layout-test.sh; every assert is a
 * compile-time check.
 */
#include <stddef.h>
#include <cell/sysutil_webbrowser.h>

#if defined(__cplusplus)
#define LAYOUT_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define LAYOUT_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define SIZE(T, n)   LAYOUT_ASSERT(sizeof(T) == (n), #T " size")
#define AT(T, f, n)  LAYOUT_ASSERT(offsetof(T, f) == (n), #T "." #f " offset")
#define PTR32(T, f)  LAYOUT_ASSERT(sizeof(((T *)0)->f) == 4, #T "." #f " width")

SIZE(CellWebBrowserMimeSet, 8);
AT(CellWebBrowserMimeSet, type, 0);
PTR32(CellWebBrowserMimeSet, type);
AT(CellWebBrowserMimeSet, directory, 4);
PTR32(CellWebBrowserMimeSet, directory);

SIZE(CellWebBrowserPos, 8);
AT(CellWebBrowserPos, x, 0);
AT(CellWebBrowserPos, y, 4);

SIZE(CellWebBrowserSize, 8);
AT(CellWebBrowserSize, width, 0);
AT(CellWebBrowserSize, height, 4);

SIZE(CellWebBrowserRect, 16);
AT(CellWebBrowserRect, pos, 0);
AT(CellWebBrowserRect, size, 8);

SIZE(CellWebBrowserConfig, 36);
AT(CellWebBrowserConfig, version, 0);
AT(CellWebBrowserConfig, heap_size, 4);
AT(CellWebBrowserConfig, mimesets, 8);
PTR32(CellWebBrowserConfig, mimesets);
AT(CellWebBrowserConfig, mimeset_num, 12);
AT(CellWebBrowserConfig, functions, 16);
AT(CellWebBrowserConfig, tab_count, 20);
AT(CellWebBrowserConfig, exit_cb, 24);
PTR32(CellWebBrowserConfig, exit_cb);
AT(CellWebBrowserConfig, download_cb, 28);
PTR32(CellWebBrowserConfig, download_cb);
AT(CellWebBrowserConfig, navigated_cb, 32);
PTR32(CellWebBrowserConfig, navigated_cb);

SIZE(CellWebBrowserConfig2, 68);
AT(CellWebBrowserConfig2, version, 0);
AT(CellWebBrowserConfig2, heap_size, 4);
AT(CellWebBrowserConfig2, functions, 8);
AT(CellWebBrowserConfig2, tab_count, 12);
AT(CellWebBrowserConfig2, size_mode, 16);
AT(CellWebBrowserConfig2, view_restriction, 20);
AT(CellWebBrowserConfig2, unknown_mimetype_cb, 24);
PTR32(CellWebBrowserConfig2, unknown_mimetype_cb);
AT(CellWebBrowserConfig2, error_cb, 28);
PTR32(CellWebBrowserConfig2, error_cb);
AT(CellWebBrowserConfig2, status_error_cb, 32);
PTR32(CellWebBrowserConfig2, status_error_cb);
AT(CellWebBrowserConfig2, notify_cb, 36);
PTR32(CellWebBrowserConfig2, notify_cb);
AT(CellWebBrowserConfig2, request_cb, 40);
PTR32(CellWebBrowserConfig2, request_cb);
AT(CellWebBrowserConfig2, rect, 44);
AT(CellWebBrowserConfig2, resolution_factor, 60);
AT(CellWebBrowserConfig2, magic_number_, 64);

SIZE(CellWebComponentConfig, 36);
AT(CellWebComponentConfig, version, 0);
AT(CellWebComponentConfig, mimesets, 4);
PTR32(CellWebComponentConfig, mimesets);
AT(CellWebComponentConfig, mimeset_num, 8);
AT(CellWebComponentConfig, functions, 12);
AT(CellWebComponentConfig, width, 16);
AT(CellWebComponentConfig, height, 20);
AT(CellWebComponentConfig, exit_cb, 24);
PTR32(CellWebComponentConfig, exit_cb);
AT(CellWebComponentConfig, download_cb, 28);
PTR32(CellWebComponentConfig, download_cb);
AT(CellWebComponentConfig, navigated_cb, 32);
PTR32(CellWebComponentConfig, navigated_cb);

LAYOUT_ASSERT(CELL_WEBBROWSER_ERROR_NOMEM == 0x8002b901u, "NOMEM code");
LAYOUT_ASSERT(CELL_WEBBROWSER_ERROR_EXCLUSIVE == 0x8002b903u, "EXCLUSIVE code");
LAYOUT_ASSERT(CELL_WEBBROWSER_MK_VER(2, 1) == 0x20001, "version word");

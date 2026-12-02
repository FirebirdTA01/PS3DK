/*
 * PS3 Custom Toolchain - cell/sysutil_webbrowser.h
 *
 * cellWebBrowser: the system web browser, opened over the game either as a
 * full browser or as an embedded view, plus the system-utility callback
 * that reports its lifecycle.  Backed by libsysutil_stub.a.
 *
 * Two configuration generations exist side by side:
 *   CellWebBrowserConfig  + cellWebBrowserCreate*()      (version 1)
 *   CellWebBrowserConfig2 + cellWebBrowserCreate2() etc. (version 2;
 *       needs cellWebBrowserInitialize() first and cellWebBrowserShutdown()
 *       at the end, and reports through the system callback)
 *
 * Every record here is read by the browser PRX by byte offset, so pointers
 * and callbacks inside records are 32-bit PRX pointers in both PPU data
 * models (tests/sdk/webbrowser-layout-test.sh).
 */

#ifndef PS3TC_CELL_SYSUTIL_WEBBROWSER_H
#define PS3TC_CELL_SYSUTIL_WEBBROWSER_H

#include <stdint.h>
#include <sys/memory.h>
#include <sysutil/sysutil_common.h>
#include <ppu-types.h>   /* ATTRIBUTE_PRXPTR */

#ifdef __cplusplus
extern "C" {
#endif

/* Error codes (CELL_SYSUTIL_ERROR_BASE_WEBBROWSER family). */
#define CELL_WEBBROWSER_ERROR_NOMEM     (CELL_SYSUTIL_ERROR_BASE_WEBBROWSER + 1)
#define CELL_WEBBROWSER_ERROR_INVALID   (CELL_SYSUTIL_ERROR_BASE_WEBBROWSER + 2)
#define CELL_WEBBROWSER_ERROR_EXCLUSIVE (CELL_SYSUTIL_ERROR_BASE_WEBBROWSER + 3)

/* Events passed to the CellWebBrowserSystemCallback. */
#define CELL_SYSUTIL_WEBBROWSER_INITIALIZING_FINISHED 1
#define CELL_SYSUTIL_WEBBROWSER_SHUTDOWN_FINISHED     4
#define CELL_SYSUTIL_WEBBROWSER_LOADING_FINISHED      5
#define CELL_SYSUTIL_WEBBROWSER_UNLOADING_FINISHED    7
#define CELL_SYSUTIL_WEBBROWSER_RELEASED              9
#define CELL_SYSUTIL_WEBBROWSER_GRABBED               11

/* Bytes in a URL or string argument, terminator included. */
#define CELL_WEBBROWSER_STRING_SIZE (512)

/* Configuration version word: major in the high half, minor in the low. */
#define CELL_WEBBROWSER_MK_VER(major, minor) \
    (((0xffff & (major)) << 16) | (0xffff & (minor)))

/* Browser features a version-2 configuration enables
 * (cellWebBrowserConfigSetFunction2). */
enum {
    CELL_WEBBROWSER_FUNCTION2_NOTHING    = 0,
    CELL_WEBBROWSER_FUNCTION2_BOOKMARK   = 1,
    CELL_WEBBROWSER_FUNCTION2_HISTORY    = 2,
    CELL_WEBBROWSER_FUNCTION2_TABS       = 4,
    CELL_WEBBROWSER_FUNCTION2_SETTING    = 8,
    CELL_WEBBROWSER_FUNCTION2_DOWNLOADER = 16,
    CELL_WEBBROWSER_FUNCTION2_MOUSE      = 32,
    CELL_WEBBROWSER_FUNCTION2_URL_INPUT  = 64,
    CELL_WEBBROWSER_FUNCTION2_HOME       = 128,
    CELL_WEBBROWSER_FUNCTION2_SEARCH     = 256,
    CELL_WEBBROWSER_FUNCTION2_LOCAL      = 512,
    CELL_WEBBROWSER_FUNCTION2_PLUGINS    = 4096,
    CELL_WEBBROWSER_FUNCTION2_ALL        = (int)0xffffffff
};

/* View conditions (cellWebBrowserConfigSetViewCondition2), combinable. */
enum {
    CELL_WEBBROWSER_VIEWCOND2_NO_FULL_SCREEN  = 1,
    CELL_WEBBROWSER_VIEWCOND2_TRANSPARENT     = 2,
    CELL_WEBBROWSER_VIEWCOND2_OVERFLOW_AUTO   = 4,
    CELL_WEBBROWSER_VIEWCOND2_RENDER_ONLY     = 8,
    CELL_WEBBROWSER_VIEWCOND2_RENDER_BUSYICON = 16
};

/* Browser features a version-1 configuration enables
 * (cellWebBrowserConfigSetFunction). */
enum {
    CELL_WEBBROWSER_FUNCTION_NOTHING    = 0,
    CELL_WEBBROWSER_FUNCTION_BOOKMARK   = 1,
    CELL_WEBBROWSER_FUNCTION_HISTORY    = 2,
    CELL_WEBBROWSER_FUNCTION_TABS       = 4,
    CELL_WEBBROWSER_FUNCTION_SETTING    = 8,
    CELL_WEBBROWSER_FUNCTION_DOWNLOADER = 16,
    CELL_WEBBROWSER_FUNCTION_MOUSE      = 32,
    CELL_WEBBROWSER_FUNCTION_URL_INPUT  = 64,
    CELL_WEBBROWSER_FUNCTION_HOME       = 128,
    CELL_WEBBROWSER_FUNCTION_PLUGINS    = 4096,
    CELL_WEBBROWSER_FUNCTION_ALL        = 65535
};

/* Placement of a full-screen browser in its view (the "HORIZONAL" spelling
 * is the platform's). */
enum {
    CELL_WEBBROWSER_HORIZONAL_CENTER = 0,
    CELL_WEBBROWSER_HORIZONAL_LEFT   = 0x10000,
    CELL_WEBBROWSER_HORIZONAL_RIGHT  = 0x20000,
    CELL_WEBBROWSER_VERTICAL_CENTER  = 0,
    CELL_WEBBROWSER_VERTICAL_TOP     = 0x1000000,
    CELL_WEBBROWSER_VERTICAL_BOTTOM  = 0x2000000
};

/* cb_type values passed to a CellWebBrowserCallback. */
enum {
    CELL_WEBBROWSER_CALLBACK_REQUEST_COMPLETED     = 1,
    CELL_WEBBROWSER_CALLBACK_DOWNLOADING_REQUESTED = 2,
    CELL_WEBBROWSER_CALLBACK_EXIT_BROWSER          = 4
};

typedef int CellWebBrowserId;
typedef void *CellWebBrowserClientSession;

/* Request, download and exit notifications for one browser session. */
typedef void (*CellWebBrowserCallback)(int cb_type,
                                       CellWebBrowserClientSession session,
                                       void *usrdata);
typedef void (*CellWebComponentCallback)(CellWebBrowserId id, int cb_type,
                                         CellWebBrowserClientSession session,
                                         void *usrdata);
/* Lifecycle events (CELL_SYSUTIL_WEBBROWSER_*); registered with
 * cellWebBrowserInitialize(). */
typedef void (*CellWebBrowserSystemCallback)(int cb_type, void *systemdata);
typedef void (*CellWebBrowserMIMETypeCallback)(const char *mimetype,
                                               const char *url, void *usrdata);
typedef void (*CellWebBrowserErrorCallback)(int err_type, void *usrdata);
typedef void (*CellWebBrowserStatusCallback)(int err_type, void *usrdata);
typedef void (*CellWebBrowserNotify)(const char *message, void *usrdata);
typedef void (*CellWebBrowserUsrdata)(void *usrdata);

/* Declares a static system or session callback with the right signature. */
#define DECL_WEBBROWSER_SYSTEM_CALLBACK(func, cb_type_arg, systemdata_arg) \
    static void func(int cb_type_arg, void *systemdata_arg)
#define DECL_WEBBROWSER_UI_CALLBACK(func, cb_type_arg, session_arg, usrdata_arg) \
    static void func(int cb_type_arg, CellWebBrowserClientSession session_arg, \
                     void *usrdata_arg)

/* A MIME type the browser hands to the game, and where it stores such
 * downloads. */
typedef struct {
    const char *const type ATTRIBUTE_PRXPTR;
    const char *const directory ATTRIBUTE_PRXPTR;
} CellWebBrowserMimeSet;

typedef struct {
    int32_t x;
    int32_t y;
} CellWebBrowserPos;

typedef struct {
    int32_t width;
    int32_t height;
} CellWebBrowserSize;

typedef struct {
    CellWebBrowserPos pos;
    CellWebBrowserSize size;
} CellWebBrowserRect;

/* Version-1 configuration (cellWebBrowserConfig fills the defaults). */
typedef struct {
    int32_t version;
    int32_t heap_size;
    const CellWebBrowserMimeSet *mimesets ATTRIBUTE_PRXPTR;
    int32_t mimeset_num;
    int32_t functions;
    int32_t tab_count;
    CellWebBrowserCallback exit_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserCallback download_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserCallback navigated_cb ATTRIBUTE_PRXPTR;
} CellWebBrowserConfig;

/* Version-2 configuration (cellWebBrowserConfig2 fills the defaults; the
 * last word is the library's own marker, left as initialised). */
typedef struct {
    int32_t version;
    int32_t heap_size;
    int32_t functions;
    int32_t tab_count;
    int32_t size_mode;
    int32_t view_restriction;
    CellWebBrowserMIMETypeCallback unknown_mimetype_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserErrorCallback error_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserStatusCallback status_error_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserNotify notify_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserCallback request_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserRect rect;
    float resolution_factor;
    int32_t magic_number_;
} CellWebBrowserConfig2;

/* Embedded web component configuration. */
typedef struct {
    int32_t version;
    CellWebBrowserMimeSet *mimesets ATTRIBUTE_PRXPTR;
    int32_t mimeset_num;
    int32_t functions;
    int32_t width;
    int32_t height;
    CellWebBrowserCallback exit_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserCallback download_cb ATTRIBUTE_PRXPTR;
    CellWebBrowserCallback navigated_cb ATTRIBUTE_PRXPTR;
} CellWebComponentConfig;

/* Version 2. */
int cellWebBrowserInitialize(CellWebBrowserSystemCallback system_cb,
                             sys_memory_container_t container);
int cellWebBrowserShutdown(void);
int cellWebBrowserEstimate2(const CellWebBrowserConfig2 *const config,
                            int *memsize);
int cellWebBrowserSetSystemCallbackUsrdata(void *usrdata);
int cellWebBrowserConfig2(CellWebBrowserConfig2 *const config,
                          unsigned int version);
int cellWebBrowserConfigSetFullVersion2(CellWebBrowserConfig2 *const config);
int cellWebBrowserConfigSetUnknownMIMETypeHook2(CellWebBrowserConfig2 *const config,
                                                CellWebBrowserMIMETypeCallback cb,
                                                void *usrdata);
int cellWebBrowserConfigSetErrorHook2(CellWebBrowserConfig2 *const config,
                                      CellWebBrowserErrorCallback cb, void *usrdata);
int cellWebBrowserConfigSetStatusHook2(CellWebBrowserConfig2 *const config,
                                       CellWebBrowserStatusCallback cb, void *usrdata);
int cellWebBrowserConfigSetNotifyHook2(CellWebBrowserConfig2 *const config,
                                       CellWebBrowserNotify cb, void *usrdata);
int cellWebBrowserConfigSetRequestHook2(CellWebBrowserConfig2 *const config,
                                        CellWebBrowserCallback cb, void *usrdata);
int cellWebBrowserConfigSetFunction2(CellWebBrowserConfig2 *const config, int funcset);
int cellWebBrowserConfigSetViewCondition2(CellWebBrowserConfig2 *const config, int cond);
int cellWebBrowserConfigSetViewRect2(CellWebBrowserConfig2 *const config,
                                     const CellWebBrowserRect rect, float resolution_factor);
int cellWebBrowserConfigSetHeapSize2(CellWebBrowserConfig2 *const config, int size);
int cellWebBrowserConfigGetHeapSize2(const CellWebBrowserConfig2 *const config, int *size);
int cellWebBrowserConfigSetTabCount2(CellWebBrowserConfig2 *const config, int tab_count);
int cellWebBrowserConfigSetFullScreen2(CellWebBrowserConfig2 *const config, int full);
int cellWebBrowserSetLocalContentsAdditionalTitleID(const char *title_id);
int cellWebBrowserCreate2(const CellWebBrowserConfig2 *const config, const char *url);
int cellWebBrowserNavigate2(const char *url);
int cellWebBrowserDestroy2(void);
int cellWebBrowserUpdatePointerDisplayPos2(const CellWebBrowserPos pos);
int cellWebBrowserWakeupWithGameExit(const char *url, void *usrdata);
int cellWebBrowserGetUsrdataOnGameExit(CellWebBrowserUsrdata usrdata);

/* Version 1. */
void cellWebBrowserConfig(CellWebBrowserConfig *const config);
void cellWebBrowserConfigSetVersion(CellWebBrowserConfig *const config,
                                    unsigned int version);
void cellWebBrowserConfigWithVer(CellWebBrowserConfig *const config,
                                 unsigned int version);
int cellWebBrowserEstimate(const CellWebBrowserConfig *const config);
int cellWebBrowserConfigSetFunction(CellWebBrowserConfig *const config, int funcset);
int cellWebBrowserConfigSetHeapSize(CellWebBrowserConfig *const config, int size);
int cellWebBrowserConfigGetHeapSize(const CellWebBrowserConfig *const config);
int cellWebBrowserConfigSetDisableTabs(CellWebBrowserConfig *const config, int disable);
int cellWebBrowserCreate(const char *url);
int cellWebBrowserCreateWithConfig(const char *url,
                                   const CellWebBrowserConfig *const config);
int cellWebBrowserCreateWithConfigFull(const char *url,
                                       const CellWebBrowserConfig *const config);
void cellWebBrowserDestroy(void);
int cellWebBrowserActivate(void);
int cellWebBrowserDeactivate(float alpha);

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_SYSUTIL_WEBBROWSER_H */

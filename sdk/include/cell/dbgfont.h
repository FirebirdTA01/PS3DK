/*
 * PS3 Custom Toolchain -- <cell/dbgfont.h>
 *
 * Declarations for the cellDbgFont* on-screen text overlay API.
 * Implementation lives in libdbgfont.a (sdk/libdbgfont/).  Samples
 * that use this API must link `-ldbgfont` in addition to the usual
 * `-lgcm_cmd -lrsx ...` set.
 *
 * API behavior:
 *
 *   InitGcm(cfg)        Init once per process.  `cfg` describes the
 *                       caller-provided buffer that holds the fragment
 *                       program, font atlas and fallback vertices in that
 *                       order.  Size the buffer as
 *                           CELL_DBGFONT_FRAGMENT_SIZE
 *                         + CELL_DBGFONT_TEXTURE_SIZE
 *                         + 1024 * CELL_DBGFONT_VERTEX_SIZE      (typical)
 *                       and align to 128 bytes. Init allocates a main
 *                       memory batch and returns 0x80010004 if it fails.
 *                       For localBufSize S, the character limit is the
 *                       larger of (S - 66048) / 144 and (S - 98432) / 64,
 *                       rounded down with negative values treated as zero.
 *   Puts / Printf       Stage one string at normalized [0..1] screen
 *                       coords `(x,y)` (y=0 is top) with glyph
 *                       `scale` and ARGB `color`.  No FIFO traffic.
 *                       At capacity the call returns 0x80510106 and keeps
 *                       the part of the string that fit.
 *   DrawGcm             Emit the batched quads + the render state
 *                       (alpha-blend on, depth-test off) and empty the
 *                       batch. The default FIFO carries immediate vertices
 *                       (about 96 bytes per character plus state and colour
 *                       changes). This leaves the current position, colour
 *                       and texture coordinates set to the last vertex.
 *                       With a custom callback or a recording, a draw too
 *                       large for the remaining space uses vertex arrays
 *                       in the caller's buffer. Finish it before drawing
 *                       more text. If even this short form cannot fit,
 *                       DrawGcm returns -1 and keeps the staged text.
 *   ExitGcm             Releases the renderer's handle to the caller
 *                       buffer.  Keep it alive until the RSX has finished.
 *
 * Tier-2 limitation: the API doesn't take a screen resolution so
 * the NDC conversion assumes a 1280x720 baseline (see dbgfont.c);
 * text will visually scale roughly correctly on other resolutions
 * but not pixel-exact.  A follow-up surface-aware variant can take
 * resolution from the active CellGcmSurface.
 */

#ifndef PS3TC_CELL_DBGFONT_H
#define PS3TC_CELL_DBGFONT_H
#include <stdio.h>   /* callers use printf/stdout without including it */
#include <cell/error.h>   /* CELL_OK */
#include <cell/gcm.h>

#include <stdarg.h>
#include <stdint.h>
#include <ppu-types.h>        /* sys_addr_t */

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_DBGFONT_FRAGMENT_SIZE    512
#define CELL_DBGFONT_TEXTURE_SIZE     (256 * 256)
#define CELL_DBGFONT_VERTEX_SIZE      36   /* legacy buffer sizing unit */
#define CELL_DBGFONT_VERTEX_LOCAL     0x00000001u
#define CELL_DBGFONT_TEXTURE_LOCAL    0x00000002u
#define CELL_DBGFONT_VERTEX_MAIN      0x00000004u
#define CELL_DBGFONT_TEXTURE_MAIN     0x00000008u
#define CELL_DBGFONT_SYNC_ON           0x00000010u
#define CELL_DBGFONT_SYNC_OFF           0x00000000u
#define CELL_DBGFONT_VIEWPORT_ON        0x00000020u
#define CELL_DBGFONT_MINFILTER_LINEAR   0x00000040u
#define CELL_DBGFONT_MINFILTER_NEAREST  0x00000000u
#define CELL_DBGFONT_MAGFILTER_LINEAR   0x00000080u
#define CELL_DBGFONT_MAGFILTER_NEAREST  0x00000000u

typedef struct CellDbgFontConfigGcm {
    sys_addr_t localBufAddr;
    uint32_t   localBufSize;
    sys_addr_t mainBufAddr;
    uint32_t   mainBufSize;
    uint32_t   option;
    uint32_t   screenWidth;
    uint32_t   screenHeight;
} CellDbgFontConfigGcm;

int32_t cellDbgFontInitGcm(const CellDbgFontConfigGcm *cfg);
int32_t cellDbgFontExitGcm(void);
int32_t cellDbgFontDrawGcm(void);
int32_t cellDbgFontPuts  (float x, float y, float scale, uint32_t color,
                          const char *s);
int32_t cellDbgFontPrintf(float x, float y, float scale, uint32_t color,
                          const char *fmt, ...)
                          __attribute__((format(printf, 5, 6)));

/* ---- Backward-compat: pre-Gcm API -------------------------------- */

typedef struct CellDbgFontConfig {
    uint32_t bufSize;
    uint32_t screenWidth;
    uint32_t screenHeight;
} CellDbgFontConfig;

int32_t cellDbgFontInit(const CellDbgFontConfig *cfg);
int32_t cellDbgFontExit(void);
int32_t cellDbgFontDraw(void);
int32_t cellDbgFontVprintf(float x, float y, float scale, uint32_t color,
                           const char *fmt, va_list ap);

/* ---- Console API: virtual text console with ring-buffer lines ----- */

typedef int32_t CellDbgFontConsoleId;

/* Default stdout console -- always available after InitGcm. */
#define CELL_DBGFONT_STDOUT_ID ((CellDbgFontConsoleId)0)

/* Reserved sentinel for error returns from cellDbgFontConsoleOpen. */
#define CELL_DBGFONT_CONSOLE_INVALID_ID ((CellDbgFontConsoleId)-1)

typedef struct CellDbgFontConsoleConfig {
    float    posLeft;      /* normalised [0..1] left anchor           */
    float    posTop;        /* normalised [0..1] top anchor (y=0 top) */
    uint32_t cnsWidth;     /* character columns per line              */
    uint32_t cnsHeight;    /* character rows in the ring buffer       */
    float    scale;        /* glyph scale (1.0 == baseline 720p)      */
    uint32_t color;        /* ARGB text colour                        */
} CellDbgFontConsoleConfig;

int  cellDbgFontConsoleOpen(const CellDbgFontConsoleConfig *cfg);
int  cellDbgFontConsoleClose(CellDbgFontConsoleId id);
int  cellDbgFontConsoleVprintf(CellDbgFontConsoleId id,
                               const char *fmt, va_list ap);
/* Writes `string` to the console as it is (no format conversion). */
int  cellDbgFontConsolePuts(CellDbgFontConsoleId id, const char *string);
int  cellDbgFontConsolePrintf(CellDbgFontConsoleId id,
                              const char *fmt, ...)
                              __attribute__((format(printf, 2, 3)));
/* Drawing on or off for a console (it starts enabled); a disabled console
 * still takes output.  0, or -1 for an unknown id. */
int  cellDbgFontConsoleEnable(CellDbgFontConsoleId id);
int  cellDbgFontConsoleDisable(CellDbgFontConsoleId id);
/* Empty a console buffer; the next line is written at its start.  0, or -1
 * for an unknown id. */
int  cellDbgFontConsoleClear(CellDbgFontConsoleId id);

#ifdef __cplusplus
}
#endif

#endif  /* PS3TC_CELL_DBGFONT_H */

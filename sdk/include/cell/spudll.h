/*
 * PS3 Custom Toolchain - cell/spudll.h
 *
 * cellSpudll, PPU side: prepare an SPU dynamically-linked module image.
 * cellSpudllHandleConfigSetDefaultValues fills a configuration with the
 * library defaults; cellSpudllGetImageSize reports how much SPU local
 * storage an image needs under that configuration.  Loading and linking
 * happen on the SPU.  Backed by libspudll_stub.a.
 *
 * The configuration is read by the library by byte offset; its symbol
 * values are 32-bit (SPU local-store addresses), so the layout is the same
 * in both PPU data models (tests/sdk/spudll-layout-test.sh).
 */

#ifndef PS3TC_CELL_SPUDLL_H
#define PS3TC_CELL_SPUDLL_H

#include <stdint.h>
#include <cell/error.h>   /* CELL_ERROR_CAST */
#include <ppu-types.h>    /* ATTRIBUTE_PRXPTR */
#include <cellstatus.h>
#include <cell/spudll/error.h>
#include <cell/spudll/spudll_types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_ERROR_MINOR_FACILITY_SPUDLL  0x06

#define CELL_SPUDLL_ERROR_AGAIN        CELL_ERROR_CAST(0x80410601)
#define CELL_SPUDLL_ERROR_INVAL        CELL_ERROR_CAST(0x80410602)
#define CELL_SPUDLL_ERROR_NOSYS        CELL_ERROR_CAST(0x80410603)
#define CELL_SPUDLL_ERROR_NOMEM        CELL_ERROR_CAST(0x80410604)
#define CELL_SPUDLL_ERROR_SRCH         CELL_ERROR_CAST(0x80410605)
#define CELL_SPUDLL_ERROR_NOENT        CELL_ERROR_CAST(0x80410606)
#define CELL_SPUDLL_ERROR_NOEXEC       CELL_ERROR_CAST(0x80410607)
#define CELL_SPUDLL_ERROR_DEADLK       CELL_ERROR_CAST(0x80410608)
#define CELL_SPUDLL_ERROR_PERM         CELL_ERROR_CAST(0x80410609)
#define CELL_SPUDLL_ERROR_BUSY         CELL_ERROR_CAST(0x8041060A)
#define CELL_SPUDLL_ERROR_ABORT        CELL_ERROR_CAST(0x8041060C)
#define CELL_SPUDLL_ERROR_FAULT        CELL_ERROR_CAST(0x8041060D)
#define CELL_SPUDLL_ERROR_CHILD        CELL_ERROR_CAST(0x8041060E)
#define CELL_SPUDLL_ERROR_STAT         CELL_ERROR_CAST(0x8041060F)
#define CELL_SPUDLL_ERROR_ALIGN        CELL_ERROR_CAST(0x80410610)
#define CELL_SPUDLL_ERROR_NULL_POINTER CELL_ERROR_CAST(0x80410611)
#define CELL_SPUDLL_ERROR_UNDEF        CELL_ERROR_CAST(0x80410612)
#define CELL_SPUDLL_ERROR_FATAL        CELL_ERROR_CAST(0x80410613)

/* CellSpudllHandleConfig.mode: link even with unresolved symbols, which
 * then take the unresolvedSymbolValueFor* values. */
#define CELL_SPUDLL_ALLOW_UNRESOLVED_SYMBOL 1

/* Bytes of the opaque module handle the SPU side fills. */
#define CELL_SPUDLL_HANDLE_SIZE 256

typedef struct CellSpudllHandleConfig {
    uint32_t mode;
    uint32_t dmaTag;
    uint32_t numMaxReferred;
    uint32_t numMaxDepend;
    void *unresolvedSymbolValueForFunc ATTRIBUTE_PRXPTR;
    void *unresolvedSymbolValueForObject ATTRIBUTE_PRXPTR;
    void *unresolvedSymbolValueForOther ATTRIBUTE_PRXPTR;
    uint32_t __reserved__[9];
} CellSpudllHandleConfig;

typedef struct CellSpudllHandle {
    uint64_t body[CELL_SPUDLL_HANDLE_SIZE / sizeof(uint64_t)];
} __attribute__((aligned(16))) CellSpudllHandle;

int cellSpudllGetImageSize(uint32_t *psize, const void *so,
                           const CellSpudllHandleConfig *config);
int cellSpudllHandleConfigSetDefaultValues(CellSpudllHandleConfig *config);

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_SPUDLL_H */

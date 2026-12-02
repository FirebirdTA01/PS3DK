/*
 * PS3 Custom Toolchain - cell/usbpspcm.h
 *
 * cellUsbPspcm: data exchange with a PSP over USB.  Initialise the library
 * with a memory pool, register a connect callback, then bind to a PSP by
 * address and send/receive on it, each operation in a blocking and an
 * asynchronous (Async + Wait/Poll) form.  Backed by libusbpspcm_stub.a.
 *
 * CellUsbPspcmInitParam is read by the library by byte offset; its
 * pointers are 32-bit PRX pointers and its sizes uint32_t, so the layout is
 * the same in both PPU data models (tests/sdk/usbpspcm-layout-test.sh).
 */

#ifndef PS3TC_CELL_USBPSPCM_H
#define PS3TC_CELL_USBPSPCM_H

#include <stddef.h>
#include <stdint.h>
#include <cell/error.h>   /* CELL_ERROR_CAST */
#include <ppu-types.h>    /* ATTRIBUTE_PRXPTR */

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_USBPSPCM_ERROR_NOT_INITIALIZED CELL_ERROR_CAST(0x80110401)
#define CELL_USBPSPCM_ERROR_ALREADY         CELL_ERROR_CAST(0x80110402)
#define CELL_USBPSPCM_ERROR_INVALID         CELL_ERROR_CAST(0x80110403)
#define CELL_USBPSPCM_ERROR_NO_MEMORY       CELL_ERROR_CAST(0x80110404)
#define CELL_USBPSPCM_ERROR_BUSY            CELL_ERROR_CAST(0x80110405)
#define CELL_USBPSPCM_ERROR_INPROGRESS      CELL_ERROR_CAST(0x80110406)
#define CELL_USBPSPCM_ERROR_NO_SPACE        CELL_ERROR_CAST(0x80110407)
#define CELL_USBPSPCM_ERROR_CANCELED        CELL_ERROR_CAST(0x80110408)
#define CELL_USBPSPCM_ERROR_RESETTING       CELL_ERROR_CAST(0x80110409)
#define CELL_USBPSPCM_ERROR_RESET_END       CELL_ERROR_CAST(0x8011040A)
#define CELL_USBPSPCM_ERROR_CLOSED          CELL_ERROR_CAST(0x8011040B)
#define CELL_USBPSPCM_ERROR_NO_DATA         CELL_ERROR_CAST(0x8011040C)

/* Bytes one send or receive moves at most. */
#define CELL_USBPSPCM_DATA_SIZE        0x1000
#define CELL_USBPSPCM_MAX_TITLE_LENGTH 64

/* Transfer modes (the `mode` argument of the send and receive calls; the
 * "SEQUENCIAL" spelling is the platform's). */
#define CELL_USBPSPCM_MODE_NORMAL      0x00U
#define CELL_USBPSPCM_MODE_SEQUENCIAL  0x01U

/* CellUsbPspcmConnectStat.stat */
#define CELL_USBPSPCM_STAT_DISCONNECT  0
#define CELL_USBPSPCM_STAT_CONNECT     1

typedef struct CellUsbPspcmInitParam {
    uint32_t size;          /* sizeof(CellUsbPspcmInitParam) */
    int32_t numDev;
    int32_t numCh;
    void *pool ATTRIBUTE_PRXPTR;
    uint32_t poolSize;      /* cellUsbPspcmCalcPoolSize() bytes */
    int32_t priority;
    uint32_t stackSize;
    const char *defaultTitle ATTRIBUTE_PRXPTR;
} CellUsbPspcmInitParam;

/* A PSP connecting or disconnecting, passed to the connect callback. */
typedef struct CellUsbPspcmConnectStat {
    int32_t addr;
    uint32_t stat;          /* CELL_USBPSPCM_STAT_* */
    char title[CELL_USBPSPCM_MAX_TITLE_LENGTH];
} CellUsbPspcmConnectStat;

typedef int CellUsbPspcmConnectFunc(const CellUsbPspcmConnectStat *stat);

int cellUsbPspcmInit(const CellUsbPspcmInitParam *param);
int cellUsbPspcmEnd(void);
int cellUsbPspcmCalcPoolSize(const CellUsbPspcmInitParam *param);
int cellUsbPspcmRegister(CellUsbPspcmConnectFunc *func);
int cellUsbPspcmUnregister(CellUsbPspcmConnectFunc *func);
int cellUsbPspcmGetAddr(void);

int cellUsbPspcmBind(int addr);
int cellUsbPspcmBindAsync(int addr);
int cellUsbPspcmWaitBindAsync(int addr);
int cellUsbPspcmPollBindAsync(int addr);
int cellUsbPspcmCancelBind(int addr);
int cellUsbPspcmClose(int addr);

int cellUsbPspcmSend(int addr, uint8_t *data, size_t size, uint32_t mode);
int cellUsbPspcmSendAsync(int addr, uint8_t *data, size_t size, uint32_t mode);
int cellUsbPspcmWaitSendAsync(int addr);
int cellUsbPspcmPollSendAsync(int addr);
int cellUsbPspcmRecv(int addr, uint8_t *data, size_t size, uint32_t mode);
int cellUsbPspcmRecvAsync(int addr, uint8_t *data, size_t size, uint32_t mode);
int cellUsbPspcmWaitRecvAsync(int addr);
int cellUsbPspcmPollRecvAsync(int addr);

int cellUsbPspcmReset(int addr);
int cellUsbPspcmResetAsync(int addr);
int cellUsbPspcmWaitResetAsync(int addr);
int cellUsbPspcmPollResetAsync(int addr);

int cellUsbPspcmWaitData(int addr);
int cellUsbPspcmPollData(int addr);
int cellUsbPspcmCancelWaitData(int addr);

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_USBPSPCM_H */

/* hello-ppu-atrac3multi — cellAtracMulti validation test. */
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <sys/process.h>
#include <cell/error.h>
#include <cell/sysmodule.h>
#include <cell/codec/libatrac3multi.h>
SYS_PROCESS_PARAM(1001, 0x10000);
int main(void) {
    int32_t rc;
    printf("[hello-ppu-atrac3multi] starting\n");
    rc = cellSysmoduleLoadModule(CELL_SYSMODULE_LIBATRAC3MULTI);
    printf("[hello-ppu-atrac3multi] LoadModule = %08x\n", (unsigned)rc);
    if (rc != CELL_OK && rc != CELL_SYSMODULE_LOADED) { printf("[hello-ppu-atrac3multi] FAIL: load LIBATRAC3MULTI = %08x\n", (unsigned)rc); return 1; }
    CellAtracMultiHandle h{};
    uint32_t workSize = 0;
    int failures = 0;
    /* No sound data is given on purpose: a PS3 refuses both calls. */
    int32_t tracks[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    rc = cellAtracMultiSetDataAndGetMemSize(&h, NULL, 0, 0, 2, tracks, &workSize);
    printf("[hello-ppu-atrac3multi] SetDataAndGetMemSize = %08x, work=%u\n", (unsigned)rc, workSize);
    if (rc != (int32_t)CELL_ATRACMULTI_ERROR_API_PARAMETER) { printf("[hello-ppu-atrac3multi] FAIL: expected %08x for empty data\n", (unsigned)CELL_ATRACMULTI_ERROR_API_PARAMETER); failures++; }
    uint8_t *mem = (uint8_t*)malloc(workSize ? workSize : 65536);
    rc = cellAtracMultiCreateDecoder(&h, mem, 1000, 200);
    printf("[hello-ppu-atrac3multi] CreateDecoder = %08x\n", (unsigned)rc);
    if (rc != (int32_t)CELL_ATRACMULTI_ERROR_UNSET_DATA) { printf("[hello-ppu-atrac3multi] FAIL: expected %08x without data\n", (unsigned)CELL_ATRACMULTI_ERROR_UNSET_DATA); failures++; }
    if (rc == CELL_OK) { rc = cellAtracMultiDeleteDecoder(&h); printf("[hello-ppu-atrac3multi] DeleteDecoder = %08x\n", (unsigned)rc); }
    free(mem);
    if (failures) return 1;
    printf("[hello-ppu-atrac3multi] empty data refused as expected, all tests passed\n");
    return 0;
}

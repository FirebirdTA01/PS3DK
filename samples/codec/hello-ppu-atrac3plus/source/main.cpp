/* hello-ppu-atrac3plus — cellAtrac validation test. Minimal init/query/create/delete round-trip. */
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <sys/process.h>
#include <cell/error.h>
#include <cell/sysmodule.h>
#include <cell/codec/libatrac3plus.h>
SYS_PROCESS_PARAM(1001, 0x10000);
int main(void) {
    int32_t rc;
    printf("[hello-ppu-atrac3plus] starting\n");
    rc = cellSysmoduleLoadModule(CELL_SYSMODULE_ATRAC3PLUS);
    printf("[hello-ppu-atrac3plus] LoadModule = %08x\n", (unsigned)rc);
    if (rc != CELL_OK && rc != CELL_SYSMODULE_LOADED) { printf("[hello-ppu-atrac3plus] FAIL: load ATRAC3PLUS = %08x\n", (unsigned)rc); return 1; }
    CellAtracHandle h{};
    uint32_t workSize = 0;
    int failures = 0;
    /* No sound data is given on purpose: a PS3 refuses both calls. */
    rc = cellAtracSetDataAndGetMemSize(&h, NULL, 0, 0, &workSize);
    printf("[hello-ppu-atrac3plus] SetDataAndGetMemSize = %08x, work=%u\n", (unsigned)rc, workSize);
    if (rc != (int32_t)CELL_ATRAC_ERROR_READSIZE_IS_TOO_SMALL) { printf("[hello-ppu-atrac3plus] FAIL: expected %08x for empty data\n", (unsigned)CELL_ATRAC_ERROR_READSIZE_IS_TOO_SMALL); failures++; }
    uint8_t *mem = (uint8_t*)malloc(workSize ? workSize : 65536);
    rc = cellAtracCreateDecoder(&h, mem, 1000, 200);
    printf("[hello-ppu-atrac3plus] CreateDecoder = %08x\n", (unsigned)rc);
    if (rc != (int32_t)CELL_ATRAC_ERROR_UNSET_DATA) { printf("[hello-ppu-atrac3plus] FAIL: expected %08x without data\n", (unsigned)CELL_ATRAC_ERROR_UNSET_DATA); failures++; }
    if (rc == CELL_OK) { rc = cellAtracDeleteDecoder(&h); printf("[hello-ppu-atrac3plus] DeleteDecoder = %08x\n", (unsigned)rc); }
    free(mem);
    if (failures) return 1;
    printf("[hello-ppu-atrac3plus] empty data refused as expected, all tests passed\n");
    return 0;
}

/* shared.h -- PPU/SPU shared parameter and report structs for
 * hello-spu-sheap-internals.  Both sides are big-endian and 128-byte aligned.
 */
#ifndef HELLO_SPU_SHEAP_INTERNALS_SHARED_H
#define HELLO_SPU_SHEAP_INTERNALS_SHARED_H

#include <stdint.h>

#define SHEAP_INT_MAGIC        0x5348494eu /* "SHIN" */
#define SHEAP_INT_HEAP_SIZE    10240u
#define SHEAP_INT_FILL_SIZE    4096u
#define SHEAP_INT_CANARY       0x5au

#define SHEAP_INT_MFC_OFF      1u
#define SHEAP_INT_MFC_LEN      2500u
#define SHEAP_INT_MFC_VAL      0xa5u

#define SHEAP_INT_SHEAP_OFF    2607u
#define SHEAP_INT_SHEAP_LEN    313u
#define SHEAP_INT_SHEAP_VAL    0x3cu

typedef struct SheapInternalsParams {
    uint64_t ea_plain_heap;
    uint64_t ea_keyed_heap;
    uint64_t ea_fill_buf;
    uint64_t ea_report;
    uint64_t plain_size;
    uint64_t keyed_size;
    uint64_t fill_size;
    uint64_t reserved[9];
} __attribute__((aligned(128))) SheapInternalsParams;

typedef struct SheapInternalsReport {
    uint32_t magic;
    uint32_t checks;
    uint32_t failures;
    uint32_t pad0;
    uint64_t fail_mask;
    uint64_t plain_block_ea;
    uint64_t keyed_block_ea;
    uint64_t tree_size;
    uint64_t tree_off1;
    uint64_t tree_off2;
    uint64_t tree_free_after;
    uint64_t tree_max_fresh;
    uint64_t reserved[6];
} __attribute__((aligned(128))) SheapInternalsReport;

#endif /* HELLO_SPU_SHEAP_INTERNALS_SHARED_H */

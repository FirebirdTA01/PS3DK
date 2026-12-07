/* Host model: cellGcmTransferData (checked, unsafe native, link-time Unsafe)
 * writes exactly cellGcmSetTransferData's words for the same transfer without
 * the 3-word DMA-context (mode) packet, for linear, pitched, linearised and
 * multi-chunk shapes; one shape is pinned word for word.  Built by
 * gcm-transfer-data-chunks-test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ppu-types.h>
#include <cell/gcm.h>
#include "../../sdk/libgcm_cmd/src/gcm_state_link.c"

#define SENT 0xccccccccu
#define RING 512u
static uint32_t ring[RING], want[RING];
static int failures;
static unsigned run(int which, const uint32_t *s, uint8_t mode)
{
    for (unsigned i = 0; i < RING; i++) ring[i] = SENT;
    CellGcmContextData c;
    c.begin = c.current = ring; c.end = ring + RING; c.callback = NULL;
    switch (which) {
    case 0: cellGcmSetTransferData(&c, mode, s[0], s[1], s[2], s[3], s[4], s[5]); break;
    case 1: cellGcmTransferData(&c, s[0], s[1], s[2], s[3], s[4], s[5]); break;
    case 2: ps3tc_gcm_state_transfer_data_chunks_unsafe(&c, s[0], (int32_t)s[1], s[2], (int32_t)s[3], s[4], s[5]); break;
    case 3: cellGcmTransferDataUnsafe(&c, s[0], s[1], s[2], s[3], s[4], s[5]); break;
    }
    return (unsigned)(c.current - ring);
}
int main(void)
{
    static const uint32_t shapes[][6] = {   /* dst, dpitch, src, spitch, len, count */
        { 0x1000, 0, 0x2000, 0, 16, 1 }, { 0x1000, 256, 0x2000, 512, 64, 4 },
        { 0x10000, 4096, 0x80000, 4096, 4096, 3000 }, { 0x1000, 0, 0x2000, 0, 0x500000, 1 },
        { 0x1000, 40000, 0x2000, 40000, 32, 3 } };
    static const char *const route[4] = { "", "checked", "unsafe native", "link-time Unsafe" };
    for (unsigned k = 0; k < sizeof shapes / sizeof shapes[0]; k++) {
        const unsigned full = run(0, shapes[k], 1);
        memcpy(want, ring + 3, (RING - 3) * sizeof(uint32_t));
        for (int r = 1; r <= 3; r++) {
            const unsigned n = run(r, shapes[k], 1);
            const int good = full > 3 && n == full - 3 && !memcmp(ring, want, n * sizeof(uint32_t)) && ring[n] == SENT;
            printf("%s TransferData shape %u %s = SetTransferData without the mode packet (%u words)\n", good ? "ok  " : "FAIL", k,
                   route[r], n);
            failures += !good;
        }
    }
    {   /* shape 0 word for word */
        static const uint32_t pin[11] = { 0x0020230cu, 0x00002000u, 0x00001000u, 0, 0, 0x10u, 1u, 0x101u, 0, 0x00042310u, 0 };
        const unsigned n = run(1, shapes[0], 0);
        const int good = n == 11 && !memcmp(ring, pin, sizeof pin);
        printf("%s TransferData shape 0 words pinned\n", good ? "ok  " : "FAIL");
        failures += !good;
    }
    if (failures) { printf("gcm-transfer-data: FAIL (%d)\n", failures); return 1; }
    printf("gcm-transfer-data: PASS\n");
    return 0;
}

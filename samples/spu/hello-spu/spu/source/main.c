// hello-spu — SPU side.
//
// Runs in the 256 KB Local Store. Receives (ea_of_done_flag, ..., ..., ...)
// via the SPU argument area, sets the flag to a known value via DMA, and exits.
//
// This file builds with spu-elf-gcc (GCC 9.5.0 for now; a future forward-port
// to GCC 16 is planned).

#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

// SPU entry point.  Parameters map directly to the four 64-bit EA
// slots in sysSpuThreadArgument: arg1 = .arg0, arg2 = .arg1, etc.
// (platform ABI / PSL1GHT convention — first slot lands in r3.)
int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
    (void)arg2; (void)arg3; (void)arg4;

    // PPU passed ptr2ea(&spu_done) in sysSpuThreadArgument.arg0.
    uint64_t done_ea = arg1;

    // Prepare a 16-byte aligned buffer holding the value to write.
    __attribute__((aligned(16))) uint32_t buf[4] = { 0xc0ffee, 0, 0, 0 };

    // DMA-put 16 bytes to the done_ea. Tag 0, no list.
    mfc_put(buf, done_ea, 16, 0, 0, 0);
    mfc_write_tag_mask(1 << 0);
    mfc_read_tag_status_all();

    // End the SPU thread; the PPU reads the value with
    // sysSpuThreadGetExitStatus.  A return from main does the same.
    sys_spu_thread_exit(0);
}

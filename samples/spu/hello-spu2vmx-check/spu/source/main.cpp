/*
 * hello-spu2vmx-check - SPU side.
 *
 * DMAs CheckInputs from arg1 (EA), executes run_all_checks() with real SPU
 * <spu_intrinsics.h>, DMAs CheckOutputs back to arg2 (EA), and exits cleanly
 * through LV2.
 */
#include <cstdint>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "spu2vmx_check.h"

static CheckInputs  g_in;
static CheckOutputs g_out;

extern "C" int main(uint64_t in_ea, uint64_t out_ea, uint64_t arg3, uint64_t arg4)
{
    (void)arg3;
    (void)arg4;

    mfc_get(&g_in, in_ea, sizeof(g_in), 0, 0, 0);
    mfc_write_tag_mask(1u << 0);
    mfc_read_tag_status_all();

    run_all_checks(g_in, g_out);

    mfc_put(&g_out, out_ea, sizeof(g_out), 0, 0, 0);
    mfc_write_tag_mask(1u << 0);
    mfc_read_tag_status_all();

    sys_spu_thread_exit(0);
    return 0;
}

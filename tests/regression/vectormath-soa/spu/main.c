/* vectormath-soa, SPU side: runs the C and C++ vector math checks and sends
 * both result records to the PPU address in argument 1, then exits the
 * thread with status 0. */
#include <stdint.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include "../checks.h"

#define TAG 3

static struct vm_result res[2] __attribute__((aligned(128)));

int main(uint64_t result_ea, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	(void)arg2; (void)arg3; (void)arg4;
	vm_c_checks(&res[0]);
	vm_cxx_checks(&res[1]);
	mfc_put(res, result_ea, sizeof res, TAG, 0, 0);
	mfc_write_tag_mask(1u << TAG);
	mfc_read_tag_status_all();
	/* An LV2 SPU thread ends through sys_spu_thread_exit; returning from
	   main ends in a stop code LV2 does not accept. */
	sys_spu_thread_exit(0);
	return 0;
}

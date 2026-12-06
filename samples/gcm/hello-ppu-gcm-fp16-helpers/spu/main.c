/* SPU side of hello-ppu-gcm-fp16-helpers: the same FP16 checks through
 * <cell/gcm_spu.h>, the result DMAed back to the PPU. */
#include <stdint.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include <cell/gcm_spu.h>
#include "../source/fp16_checks.h"

static Fp16Result result __attribute__((aligned(128)));

int main(uint64_t result_ea, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	(void)arg2; (void)arg3; (void)arg4;
	fp16_run(&result);
	mfc_put(&result, result_ea, sizeof result, 1, 0, 0);
	mfc_write_tag_mask(1u << 1);
	mfc_read_tag_status_all();
	sys_spu_thread_exit(0);
	return 0;
}

/* hello-ppu-gcm-fp16-helpers - cellGcmGetFloatToHalf, cellGcmGetHalfToFloat and
 * cellGcmSwap16Float32 checked on the PPU (<cell/gcm.h>) and on an SPU
 * (<cell/gcm_spu.h>):
 *   - documented example conversions (truncation, unsigned zero below 2^-14,
 *     clamp beyond +-65504);
 *   - every finite half through half -> float -> half (-0 and subnormals come
 *     back as 0x0000 by design);
 *   - Swap16Float32 on 4096 patterns;
 *   - the PPU and SPU half -> float results agree (a digest over all of them).
 * Prints GCM_FP16_OK, or GCM_FP16_FAIL with the reason. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include <sys/spu.h>
#include <cell/gcm.h>
#include "fp16_checks.h"
#include "fp16_spu_bin.h"

SYS_PROCESS_PARAM(1001, 0x100000);
#define EA(p) ((uint64_t)(uintptr_t)(p))

static Fp16Result spu_result __attribute__((aligned(128)));

static void report(const char *who, const Fp16Result *r)
{
	printf("FP16_%s examples_bad=%u roundtrip=%u/%u bad=%u swap_bad=%u first_bad=0x%08x digest=0x%08x\n", who,
	       r->examples_bad, r->roundtrip_checked - r->roundtrip_bad, r->roundtrip_checked, r->roundtrip_bad, r->swap_bad,
	       r->first_bad, r->digest);
}

static int run_spu(void)
{
	sysSpuImage image;
	sys_spu_group_t group;
	sys_spu_thread_t thread;
	int rc;
	if ((rc = sysSpuInitialize(6, 0))) return rc;
	if ((rc = sysSpuImageImport(&image, fp16_spu_bin, 0))) return rc;
	sysSpuThreadGroupAttribute ga = { .nsize = 5, .name = (const char *)EA("fp16"), .type = 0 };
	sysSpuThreadAttribute ta = { .name = (const char *)EA("fp16spu"), .nsize = 8, .option = SPU_THREAD_ATTR_NONE };
	sysSpuThreadArgument arg = { .arg0 = EA(&spu_result) };
	memset(&spu_result, 0xff, sizeof spu_result);
	if ((rc = sysSpuThreadGroupCreate(&group, 1, 100, &ga))) { sysSpuImageClose(&image); return rc; }
	if ((rc = sysSpuThreadInitialize(&thread, group, 0, &image, &ta, &arg)) || (rc = sysSpuThreadGroupStart(group))) {
		sysSpuThreadGroupDestroy(group); sysSpuImageClose(&image); return rc;
	}
	uint32_t cause = 0, status = 0;
	rc = sysSpuThreadGroupJoin(group, &cause, &status);   /* the thread exits on its own after its DMA */
	printf("FP16_SPU join rc=0x%08x cause=%u status=%u\n", (unsigned)rc, cause, status);
	if (!rc && cause != SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT) rc = -1;
	const int d = sysSpuThreadGroupDestroy(group), c = sysSpuImageClose(&image);
	return rc ? rc : d ? d : c;
}

int main(void)
{
	Fp16Result ppu;
	fp16_run(&ppu);
	report("PPU", &ppu);
	const int rc = run_spu();
	if (rc) { printf("GCM_FP16_FAIL SPU thread rc=0x%08x\n", (unsigned)rc); return 1; }
	report("SPU", &spu_result);
	const Fp16Result *bad = ppu.examples_bad || ppu.roundtrip_bad || ppu.swap_bad ? &ppu
	                      : spu_result.examples_bad || spu_result.roundtrip_bad || spu_result.swap_bad ? &spu_result : NULL;
	if (bad) { printf("GCM_FP16_FAIL %s checks (first bad value 0x%08x)\n", bad == &ppu ? "PPU" : "SPU", bad->first_bad); return 1; }
	if (ppu.roundtrip_checked != 63488 || spu_result.roundtrip_checked != 63488) { puts("GCM_FP16_FAIL incomplete round trip"); return 1; }
	if (ppu.digest != spu_result.digest) { puts("GCM_FP16_FAIL PPU and SPU half->float results differ"); return 1; }
	puts("GCM_FP16_OK");
	return 0;
}

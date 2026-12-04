/* vectormath-soa, PPU side: runs the C and C++ vector math checks on the
 * PPU, then the same checks in an SPU program, which sends its two result
 * records back by DMA.  Prints VMSOA_OK with the check counts, VMSOA_FAIL
 * with the first failed line per side, or VMSOA_INVALID when the SPU setup,
 * join or status goes wrong. */
#include <stdint.h>
#include <stdio.h>
#include <sys/spu.h>
#include VM_SPU_HEADER
#include "checks.h"

/* [0] C, [1] C++, as the SPU writes them. */
static struct vm_result spu_res[2] __attribute__((aligned(128)));

static int report(const char *side, const char *api, const struct vm_result *r)
{
	printf("vectormath-soa: %s %s checks=%u failures=%u", side, api, (unsigned)r->checks, (unsigned)r->failures);
	if (r->failures)
		printf(" first_line=%u", (unsigned)r->first_failed_line);
	printf("\n");
	return r->failures != 0 || r->checks == 0;
}

int main(void)
{
	struct vm_result ppu_res[2] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
	sysSpuImage image;
	sys_spu_group_t group;
	sys_spu_thread_t thread;
	u32 cause = 0, status = 0;
	s32 spu_status = -1;
	sysSpuThreadGroupAttribute ga = { .nsize = sizeof("vmsoa"), .name = "vmsoa", .type = 0 };
	sysSpuThreadAttribute ta = { .name = "vmsoa", .nsize = sizeof("vmsoa"), .option = SPU_THREAD_ATTR_NONE };
	sysSpuThreadArgument args = { (uint64_t)(uintptr_t)spu_res, 0, 0, 0 };
	int bad = 0;

	vm_c_checks(&ppu_res[0]);
	vm_cxx_checks(&ppu_res[1]);

	__builtin_memset(spu_res, 0, sizeof spu_res);
	__sync_synchronize();
	(void)sysSpuInitialize(6, 0);   /* may already be initialised */
	if (sysSpuImageImport(&image, VM_SPU_IMAGE, 0) != 0
	        || sysSpuThreadGroupCreate(&group, 1, 100, &ga) != 0
	        || sysSpuThreadInitialize(&thread, group, 0, &image, &ta, &args) != 0
	        || sysSpuThreadGroupStart(group) != 0
	        || sysSpuThreadGroupJoin(group, &cause, &status) != 0
	        || sysSpuThreadGetExitStatus(thread, &spu_status) != 0) {
		printf("VMSOA_INVALID setup or join\n");
		return 2;
	}
	__sync_synchronize();
	(void)sysSpuThreadGroupDestroy(group);
	(void)sysSpuImageClose(&image);
	if (cause != SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT || spu_status != 0) {
		printf("VMSOA_INVALID cause=%u status=%u spu=%d\n", (unsigned)cause, (unsigned)status, (int)spu_status);
		return 2;
	}

	bad |= report("ppu", "c", &ppu_res[0]);
	bad |= report("ppu", "c++", &ppu_res[1]);
	bad |= report("spu", "c", &spu_res[0]);
	bad |= report("spu", "c++", &spu_res[1]);
	/* Same source on both sides: the SPU must run every check the PPU ran. */
	if (spu_res[0].checks != ppu_res[0].checks || spu_res[1].checks != ppu_res[1].checks) {
		printf("VMSOA_FAIL check counts differ between PPU and SPU\n");
		return 1;
	}
	if (bad) {
		printf("VMSOA_FAIL\n");
		return 1;
	}
	printf("VMSOA_OK c=%u c++=%u per side\n", (unsigned)ppu_res[0].checks, (unsigned)ppu_res[1].checks);
	return 0;
}

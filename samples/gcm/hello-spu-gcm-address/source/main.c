/* hello-spu-gcm-address - the SPU GCM address helpers of <cell/gcm_spu.h>
 * checked against the PPU's own answers.
 *
 * The PPU initialises GCM (no display), makes sure the main-memory report
 * area (16 MB at IO 0x0E000000) and the notify megabyte (IO 0x0F100000) are
 * mapped (an unmapped one has no defined address), and passes an SPU
 * thread the eaAddress table of cellGcmGetOffsetTable, the label and local
 * report bases, the local memory range and 24 probe addresses.  The SPU
 * computes, with cellGcmSpu*:
 *
 *   - all 256 label addresses            vs cellGcmGetLabelAddress
 *   - the 8 notify data addresses        vs cellGcmGetNotifyDataAddress
 *   - 256 local and 256 main report addresses
 *                                        vs cellGcmGetReportDataAddressLocation
 *   - the RSX offset of each probe       vs cellGcmAddressToOffset
 *     (local memory, the command buffer, mapped and unmapped main memory)
 *
 * then reads one label with a cellGcmSpuGetDmaGetVecUint4Ls DMA and writes
 * another with cellGcmSpuGetDmaPutVecUint4Ls.
 *
 * Prints SPU_GCM_ADDR_OK or SPU_GCM_ADDR_FAIL. */
#include <inttypes.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/process.h>
#include <sys/spu.h>
#include <cell/gcm.h>
#include "../../common/gcm_host_buffer.h"
#include "addr_job.h"
#include "spu_finish.h"    /* hello-ppu-gcm-fp16-helpers' tested group finish */
#include "spu_bin.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define MB 0x100000u
#define CB_SIZE 0x10000u
#define IO_REPORT_MAIN 0x0E000000u
#define IO_NOTIFY 0x0F100000u
#define REPORT_MAIN_BYTES (16u * MB)   /* 1M reports of 16 bytes: every main index is mapped */
#define U32(p) ((uint32_t)(uintptr_t)(p))

static AddrJob job;
static struct { sysSpuImage image; sys_spu_group_t group; sys_spu_thread_t thread; } spu;
static int op_join(void *p, uint32_t *c, uint32_t *s) { (void)p; return sysSpuThreadGroupJoin(spu.group, c, s); }
static int op_exit_status(void *p, int32_t *s) { (void)p; return sysSpuThreadGetExitStatus(spu.thread, s); }
static int op_terminate(void *p) { (void)p; return sysSpuThreadGroupTerminate(spu.group, -1); }
static int op_destroy(void *p) { (void)p; return sysSpuThreadGroupDestroy(spu.group); }
static int op_image_close(void *p) { (void)p; return sysSpuImageClose(&spu.image); }
_Static_assert(SPU_FINISH_ALL_THREADS_EXIT == SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT, "join cause");
static AddrOut out;
static unsigned bad;

static void check(const char *what, unsigned i, uint32_t spu, uint32_t ppu)
{
	if (spu == ppu) return;
	if (bad < 12) printf("SPU_GCM_ADDR_MISMATCH %s[%u] spu 0x%08x ppu 0x%08x\n", what, i, spu, ppu);
	bad++;
}

/* Map size bytes at io unless the table already maps its first megabyte. */
static int ensure_mapped(const CellGcmOffsetTable *t, uint32_t io, uint32_t size, void **owned)
{
	if (t->eaAddress[io >> 20] != 0xFFFF) return 0;
	void *p = memalign(MB, size);
	if (!p) return -1;
	memset(p, 0, size);
	const int rc = cellGcmMapEaIoAddress(p, io, size);
	if (rc) { free(p); return rc; }
	*owned = p;
	return 0;
}

int main(void)
{
	/* The GCM host buffer comes from LV2 (1 MiB pages), not the sbrk heap:
	 * see gcm_host_buffer.h for why.  Never freed: the RSX maps it for IO
	 * and may fetch from it until the process exits.  The extra mapping and
	 * the unmapped probe are ordinary memory the sample itself maps or
	 * reads, so they stay memalign. */
	sys_addr_t host_addr = 0;
	void *extra = memalign(MB, MB), *report_area = NULL, *notify_area = NULL;
	uint32_t *unmapped = memalign(128, 4096);
	if (!extra || !unmapped) { puts("SPU_GCM_ADDR_FAIL allocate"); return 1; }
	if (gcm_host_buffer_alloc(MB, &host_addr) != 0) {
		printf("SPU_GCM_ADDR_FAIL gcm_host_buffer_alloc(%u MiB)\n", MB / (1024u * 1024u));
		return 1;
	}
	int rc = cellGcmInit(CB_SIZE, MB, (void *)(uintptr_t)host_addr);
	if (rc) { printf("SPU_GCM_ADDR_FAIL cellGcmInit rc=0x%08x\n", (unsigned)rc); return 1; }
	uint32_t extra_offset = 0;
	if ((rc = cellGcmMapMainMemory(extra, MB, &extra_offset))) { printf("SPU_GCM_ADDR_FAIL map rc=0x%08x\n", (unsigned)rc); return 1; }

	CellGcmOffsetTable table;
	cellGcmGetOffsetTable(&table);
	printf("SPU_GCM_ADDR_TABLE before: io[0xE0]=0x%04x io[0xF1]=0x%04x\n", table.eaAddress[IO_REPORT_MAIN >> 20], table.eaAddress[IO_NOTIFY >> 20]);
	if ((rc = ensure_mapped(&table, IO_REPORT_MAIN, REPORT_MAIN_BYTES, &report_area)) || (rc = ensure_mapped(&table, IO_NOTIFY, MB, &notify_area))) {
		printf("SPU_GCM_ADDR_FAIL map report/notify rc=0x%08x\n", (unsigned)rc);
		return 1;
	}
	printf("SPU_GCM_ADDR_TABLE after: io[0xE0]=0x%04x io[0xF1]=0x%04x (mapped here: report=%d notify=%d)\n",
	       table.eaAddress[IO_REPORT_MAIN >> 20], table.eaAddress[IO_NOTIFY >> 20], report_area != NULL, notify_area != NULL);

	CellGcmConfig config;
	cellGcmGetConfiguration(&config);
	const uint32_t local = U32(config.localAddress), lsize = config.localSize, h = U32((void *)(uintptr_t)host_addr), x = U32(extra);
	const uint32_t probes[PROBES] = {
		local, local + 4, local + MB + 16, local + lsize / 2, local + lsize - 4, local + lsize,
		h, h + 4, h + CB_SIZE, h + MB - 4, h + MB / 2 + 0x123,
		x, x + 0x80, x + MB - 4,
		U32(unmapped), U32(unmapped) + 0x40, U32(&job), 0,
		U32(cellGcmGetLabelAddress(0)), U32(cellGcmGetLabelAddress(255)),
		U32(cellGcmGetNotifyDataAddress(0)), U32(cellGcmGetNotifyDataAddress(7)),
		U32(cellGcmGetReportDataAddressLocation(0, CELL_GCM_LOCATION_MAIN)),
		U32(cellGcmGetReportDataAddressLocation(REPORT_MAIN_INDEX(REPORTS - 1), CELL_GCM_LOCATION_MAIN)),
	};
	memcpy(job.probe, probes, sizeof probes);
	job.ea_table = (uint64_t)(uintptr_t)table.eaAddress;
	job.out = (uint64_t)(uintptr_t)&out;
	job.label_base = U32(cellGcmGetLabelAddress(0));
	job.report_base = U32(cellGcmGetReportDataAddressLocation(0, CELL_GCM_LOCATION_LOCAL));
	job.local_address = local;
	job.local_size = lsize;
	*(volatile uint32_t *)cellGcmGetLabelAddress(LABEL_GET) = GET_VALUE;
	*(volatile uint32_t *)cellGcmGetLabelAddress(LABEL_PUT) = 0;
	__asm__ volatile("sync" ::: "memory");

	sysSpuThreadArgument arg = { (uint64_t)(uintptr_t)&job, 0, 0, 0 };
	sysSpuThreadGroupAttribute ga = { .nsize = sizeof("gcmaddr"), .name = "gcmaddr", .type = 0 };
	sysSpuThreadAttribute ta = { .name = "gcmaddr", .nsize = sizeof("gcmaddr"), .option = SPU_THREAD_ATTR_NONE };
	if ((rc = sysSpuInitialize(6, 0)) || (rc = sysSpuImageImport(&spu.image, spu_bin, 0))) {
		printf("SPU_GCM_ADDR_FAIL SPU setup rc=0x%08x\n", (unsigned)rc);
		return 1;
	}
	if ((rc = sysSpuThreadGroupCreate(&spu.group, 1, 100, &ga))) {
		const int c = sysSpuImageClose(&spu.image);
		printf("SPU_GCM_ADDR_FAIL SPU group rc=0x%08x image_close rc=0x%08x\n", (unsigned)rc, (unsigned)c);
		return 1;
	}
	if ((rc = sysSpuThreadInitialize(&spu.thread, spu.group, 0, &spu.image, &ta, &arg)) || (rc = sysSpuThreadGroupStart(spu.group))) {
		const int d = sysSpuThreadGroupDestroy(spu.group), c = sysSpuImageClose(&spu.image);
		printf("SPU_GCM_ADDR_FAIL SPU start rc=0x%08x destroy rc=0x%08x image_close rc=0x%08x\n", (unsigned)rc, (unsigned)d, (unsigned)c);
		return 1;
	}
	/* Join and exit status, then release only once the group is known
	 * stopped; a failed destroy or image close fails the run. */
	const SpuFinishOps ops = { NULL, op_join, op_exit_status, op_terminate, op_destroy, op_image_close };
	const SpuFinish fin = spu_finish(&ops);
	printf("SPU_GCM_ADDR_FINISH rc=0x%08x cause=%u exit=%d released=%d\n", (unsigned)fin.rc, fin.cause, fin.exit_status, fin.released);
	if (fin.rc) { puts("SPU_GCM_ADDR_FAIL SPU group finish"); return 1; }
	__asm__ volatile("sync" ::: "memory");

	for (unsigned i = 0; i < LABELS; i++) check("label", i, out.label[i], U32(cellGcmGetLabelAddress((uint8_t)i)));
	for (unsigned i = 0; i < NOTIFIES; i++) check("notify", i, out.notify[i], U32(cellGcmGetNotifyDataAddress(i)));
	for (unsigned k = 0; k < REPORTS; k++) {
		check("report_local", REPORT_LOCAL_INDEX(k), out.report_local[k],
		      U32(cellGcmGetReportDataAddressLocation(REPORT_LOCAL_INDEX(k), CELL_GCM_LOCATION_LOCAL)));
		check("report_main", REPORT_MAIN_INDEX(k), out.report_main[k],
		      U32(cellGcmGetReportDataAddressLocation(REPORT_MAIN_INDEX(k), CELL_GCM_LOCATION_MAIN)));
	}
	unsigned converted = 0, refused = 0;
	for (unsigned i = 0; i < PROBES; i++) {
		uint32_t offset = 0xDEADBEEFu;
		const int32_t prc = cellGcmAddressToOffset((const void *)(uintptr_t)probes[i], &offset);
		check("offset_rc", i, (uint32_t)out.rc[i], (uint32_t)prc);
		if (prc == CELL_OK) { check("offset", i, out.offset[i], offset); converted++; }
		else refused++;
	}
	const uint32_t put_label = *(volatile uint32_t *)cellGcmGetLabelAddress(LABEL_PUT);
	check("dma_get_value", 0, out.get_value, GET_VALUE);
	check("dma_put_value", 0, put_label, PUT_VALUE);
	check("get_vec_ea", 1, out.get_vec[1], U32(cellGcmGetLabelAddress(LABEL_GET)));
	check("get_vec_size", 2, out.get_vec[2], 4);
	check("get_vec_low4", 0, out.get_vec[0] & 15u, U32(cellGcmGetLabelAddress(LABEL_GET)) & 15u);
	check("put_vec_ea", 1, out.put_vec[1], U32(cellGcmGetLabelAddress(LABEL_PUT)));
	check("put_vec_size", 2, out.put_vec[2], 4);
	check("put_vec_value", 3, out.put_vec[3], PUT_VALUE);

	printf("SPU_GCM_ADDR_RESULT labels=%u notifies=%u reports=%u+%u probes=%u (converted %u, refused %u) mismatches=%u\n", LABELS, NOTIFIES,
	       REPORTS, REPORTS, PROBES, converted, refused, bad);
	printf("SPU_GCM_ADDR_SAMPLE notify0=0x%08x report_main0=0x%08x label0=0x%08x report_local0=0x%08x\n", out.notify[0], out.report_main[0],
	       out.label[0], out.report_local[0]);
	if (bad || refused == 0 || converted == 0) { puts("SPU_GCM_ADDR_FAIL"); return 1; }
	puts("SPU_GCM_ADDR_OK");
	return 0;
}

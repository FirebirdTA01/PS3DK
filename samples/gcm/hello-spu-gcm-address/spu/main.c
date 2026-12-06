/* SPU side of hello-spu-gcm-address: every cellGcmSpu* address helper of
 * <cell/gcm_spu.h> over the job's inputs, results put back for the PPU to
 * compare with its own cellGcm* answers; then one 4-byte DMA get and one
 * put through the cellGcmSpuGetDma*VecUint4Ls parameters. */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include <cell/gcm_spu.h>
#include "../source/addr_job.h"

enum { TAG = 1, TABLE_BYTES = CELL_GCM_SPU_EA_TABLE_ENTRIES * 2 };

static AddrJob job;
static AddrOut out;
static uint8_t table_buf[TABLE_BYTES + 16] __attribute__((aligned(128)));
static vec_uint4 get_q, put_q;

static void wait_tag(void) { mfc_write_tag_mask(1u << TAG); mfc_read_tag_status_all(); }

int main(uint64_t job_ea, uint64_t a2, uint64_t a3, uint64_t a4)
{
	(void)a2; (void)a3; (void)a4;
	mfc_get(&job, job_ea, sizeof job, TAG, 0, 0);
	wait_tag();
	/* The table may start anywhere 2-byte aligned: fetch from 16 below. */
	const uint64_t from = job.ea_table & ~UINT64_C(15);
	mfc_get(table_buf, from, sizeof table_buf, TAG, 0, 0);
	wait_tag();
	const uint16_t *table = (const uint16_t *)(table_buf + (job.ea_table - from));

	for (uint32_t i = 0; i < LABELS; i++) out.label[i] = cellGcmSpuGetLabelAddress(i, job.label_base);
	for (uint32_t i = 0; i < NOTIFIES; i++) out.notify[i] = cellGcmSpuGetNotifyDataAddress(i, table);
	for (uint32_t k = 0; k < REPORTS; k++) {
		out.report_local[k] = cellGcmSpuGetReportDataAddressLocation(REPORT_LOCAL_INDEX(k), CELL_GCM_LOCATION_LOCAL, table, job.report_base);
		out.report_main[k] = cellGcmSpuGetReportDataAddressLocation(REPORT_MAIN_INDEX(k), CELL_GCM_LOCATION_MAIN, table, job.report_base);
	}
	for (uint32_t i = 0; i < PROBES; i++)
		out.rc[i] = cellGcmSpuAddressToOffset(table, job.local_address, job.local_size, job.probe[i], &out.offset[i]);

	const uintptr_t get_ea = cellGcmSpuGetLabelAddress(LABEL_GET, job.label_base);
	const vec_uint4 g = cellGcmSpuGetDmaGetVecUint4Ls((uintptr_t)&get_q, get_ea);
	mfc_get((volatile void *)(uintptr_t)spu_extract(g, 0), spu_extract(g, 1), spu_extract(g, 2), TAG, 0, 0);
	wait_tag();
	out.get_value = *(volatile uint32_t *)(uintptr_t)spu_extract(g, 0);

	const uintptr_t put_ea = cellGcmSpuGetLabelAddress(LABEL_PUT, job.label_base);
	const vec_uint4 p = cellGcmSpuGetDmaPutVecUint4Ls((uintptr_t)&put_q, put_ea, PUT_VALUE);
	mfc_put((volatile void *)(uintptr_t)spu_extract(p, 0), spu_extract(p, 1), spu_extract(p, 2), TAG, 0, 0);
	wait_tag();
	for (int i = 0; i < 4; i++) { out.get_vec[i] = spu_extract(g, i); out.put_vec[i] = spu_extract(p, i); }

	mfc_put(&out, job.out, sizeof out, TAG, 0, 0);
	wait_tag();
	sys_spu_thread_exit(0);
	return 0;
}

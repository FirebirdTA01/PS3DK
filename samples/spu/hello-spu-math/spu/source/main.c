/*
 * hello-spu-math - SPU side.
 *
 * Only <math.h> is included: on the SPU it declares the SIMD math
 * functions beside the scalar library.  Four angles go through sincosf4,
 * tanf4 and atan2f4 (of the sine and cosine, which gives the angle back),
 * four values through sqrtf4, and lane 1 through the scalar sinf; the
 * results go to the PPU by DMA (arg 1 is their address) and the thread
 * exits.
 */
#include <stdint.h>
#include <math.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

typedef struct {
	vector float angle;
	vector float sin4;
	vector float cos4;
	vector float tan4;
	vector float atan2_4;
	vector float root_in;
	vector float sqrt4;
	float        sinf_lane1;
	float        pad[3];
} results_t;   /* 128 bytes: a multiple of 16, as DMA needs */

static results_t r __attribute__((aligned(128)));

int main(uint64_t ea, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	(void)arg2;
	(void)arg3;
	(void)arg4;

	r.angle = (vector float){ 0.0f, 0.5235988f, 1.0f, 2.5f };   /* 0, pi/6, 1, 2.5 rad */
	sincosf4(r.angle, &r.sin4, &r.cos4);
	r.tan4 = tanf4(r.angle);
	r.atan2_4 = atan2f4(r.sin4, r.cos4);
	r.root_in = (vector float){ 0.0f, 1.0f, 2.0f, 1.0e6f };
	r.sqrt4 = sqrtf4(r.root_in);
	r.sinf_lane1 = sinf(spu_extract(r.angle, 1));

	mfc_put(&r, ea, sizeof(r), 0, 0, 0);
	mfc_write_tag_mask(1u << 0);
	mfc_read_tag_status_all();
	/* An SPU thread ends through LV2; returning from main would take the
	 * standalone exit path, which the thread group does not handle. */
	sys_spu_thread_exit(0);
	return 0;
}

/* SPU side of hello-spu-camera-convert: per frame (a sequence number in the
 * inbound mailbox; 0 = exit), convert this thread's band of rows from packed
 * Y0 U Y1 V to byte RGBA and to planar Y, U, V, eight rows per DMA round with
 * double-buffering, then post the sequence number and the decrementer ticks
 * spent to this thread's status line.
 *
 * RGBA uses the PPU's integer BT.601 arithmetic exactly (eye_yuv.c):
 *   luma = 298 * (Y - 16)
 *   R = clamp(luma + 409 V' + 128), G = clamp(luma - 100 U' - 208 V' + 128),
 *   B = clamp(luma + 516 U' + 128), A = 255, U' = U - 128, V' = V - 128,
 *   clamp(s) = 0 if s <= 0, 255 if s >= 255 * 256, else s / 256,
 * four pixels per 32-bit-lane vector. */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include "../../source/spu_yuv_job.h"

enum { W = SPU_YUV_WIDTH, ROWS = SPU_YUV_CHUNK_ROWS, IN_ROW = W * 2, OUT_ROW = W * 4 };
enum { IN_BYTES = ROWS * IN_ROW, RGBA_BYTES = ROWS * OUT_ROW, Y_BYTES = ROWS * W, UV_BYTES = ROWS * W / 2 };
enum { TAG_JOB = 2, TAG_STATUS = 3, DMA_MAX = 16384 };

static SpuYuvJob job __attribute__((aligned(128)));
static SpuYuvStatus status __attribute__((aligned(128)));
static uint8_t in[2][IN_BYTES] __attribute__((aligned(128)));
static uint8_t rgba[2][RGBA_BYTES] __attribute__((aligned(128)));
static uint8_t ybuf[2][Y_BYTES] __attribute__((aligned(128)));
static uint8_t ubuf[2][UV_BYTES] __attribute__((aligned(128)));
static uint8_t vbuf[2][UV_BYTES] __attribute__((aligned(128)));

static void wait_tag(unsigned tag)
{
	mfc_write_tag_mask(1u << tag);
	mfc_read_tag_status_all();
}

static void dma(void *ls, uint64_t ea, uint32_t bytes, unsigned tag, int put)
{
	uint8_t *p = ls;
	while (bytes) {
		const uint32_t n = bytes > DMA_MAX ? DMA_MAX : bytes;
		if (put) mfc_put(p, ea, n, tag, 0, 0);
		else mfc_get(p, ea, n, tag, 0, 0);
		p += n; ea += n; bytes -= n;
	}
}

/* clamp(s) as above, for four lanes. */
static inline vec_uint4 channel(vec_int4 s)
{
	const vec_int4 zero = spu_splats(0), top = spu_splats(255 * 256);
	s = spu_sel(s, zero, spu_cmpgt(spu_splats(1), s));         /* s <= 0 */
	s = spu_sel(s, top, spu_cmpgt(s, spu_splats(255 * 256 - 1)));
	return spu_rlmask((vec_uint4)s, -8);                       /* s / 256, s >= 0 */
}

/* Four pixels: Y, U', V' in the low halfword of each lane. */
static inline vec_uint4 pixels(vec_int4 y, vec_int4 u, vec_int4 v)
{
	const vec_int4 luma = spu_mulo((vec_short8)spu_sub(y, spu_splats(16)), (vec_short8)spu_splats(298));
	const vec_int4 r = spu_add(spu_add(luma, spu_mulo((vec_short8)v, (vec_short8)spu_splats(409))), spu_splats(128));
	const vec_int4 g = spu_add(spu_sub(spu_sub(luma, spu_mulo((vec_short8)u, (vec_short8)spu_splats(100))),
	                                   spu_mulo((vec_short8)v, (vec_short8)spu_splats(208))), spu_splats(128));
	const vec_int4 b = spu_add(spu_add(luma, spu_mulo((vec_short8)u, (vec_short8)spu_splats(516))), spu_splats(128));
	return spu_or(spu_or(spu_sl(channel(r), 24), spu_sl(channel(g), 16)),
	              spu_or(spu_sl(channel(b), 8), spu_splats(0xFFu)));
}

#define Z 0x80   /* shuffle control: a zero byte */
static void convert_rows(const uint8_t *src, uint8_t *dst, uint8_t *py, uint8_t *pu, uint8_t *pv)
{
	/* In one quadword: Y0 U0 Y1 V0 Y2 U1 Y3 V1 Y4 U2 Y5 V2 Y6 U3 Y7 V3 (8 pixels). */
	const vec_uchar16 y_lo = { Z,Z,Z,0, Z,Z,Z,2, Z,Z,Z,4, Z,Z,Z,6 };
	const vec_uchar16 y_hi = { Z,Z,Z,8, Z,Z,Z,10, Z,Z,Z,12, Z,Z,Z,14 };
	const vec_uchar16 u_lo = { Z,Z,Z,1, Z,Z,Z,1, Z,Z,Z,5, Z,Z,Z,5 };
	const vec_uchar16 u_hi = { Z,Z,Z,9, Z,Z,Z,9, Z,Z,Z,13, Z,Z,Z,13 };
	const vec_uchar16 v_lo = { Z,Z,Z,3, Z,Z,Z,3, Z,Z,Z,7, Z,Z,Z,7 };
	const vec_uchar16 v_hi = { Z,Z,Z,11, Z,Z,Z,11, Z,Z,Z,15, Z,Z,Z,15 };
	/* Planar: the Y bytes of two quadwords; the U (or V) bytes of four. */
	const vec_uchar16 y_pick = { 0,2,4,6,8,10,12,14, 16,18,20,22,24,26,28,30 };
	const vec_uchar16 u_pick2 = { 1,5,9,13, 17,21,25,29, Z,Z,Z,Z, Z,Z,Z,Z };
	const vec_uchar16 v_pick2 = { 3,7,11,15, 19,23,27,31, Z,Z,Z,Z, Z,Z,Z,Z };
	const vec_uchar16 join = { 0,1,2,3,4,5,6,7, 16,17,18,19,20,21,22,23 };
	const vec_int4 bias = spu_splats(128);

	const vec_uchar16 *s = (const vec_uchar16 *)src;
	vec_uint4 *d = (vec_uint4 *)dst;
	vec_uchar16 *oy = (vec_uchar16 *)py, *ou = (vec_uchar16 *)pu, *ov = (vec_uchar16 *)pv;
	for (int i = 0; i < IN_BYTES / 64; i++) {                 /* 4 quadwords = 32 pixels */
		const vec_uchar16 q0 = s[0], q1 = s[1], q2 = s[2], q3 = s[3];
		const vec_uchar16 q[4] = { q0, q1, q2, q3 };
		for (int k = 0; k < 4; k++) {
			const vec_int4 ul = spu_sub((vec_int4)spu_shuffle(q[k], q[k], u_lo), bias);
			const vec_int4 vl = spu_sub((vec_int4)spu_shuffle(q[k], q[k], v_lo), bias);
			const vec_int4 uh = spu_sub((vec_int4)spu_shuffle(q[k], q[k], u_hi), bias);
			const vec_int4 vh = spu_sub((vec_int4)spu_shuffle(q[k], q[k], v_hi), bias);
			d[0] = pixels((vec_int4)spu_shuffle(q[k], q[k], y_lo), ul, vl);
			d[1] = pixels((vec_int4)spu_shuffle(q[k], q[k], y_hi), uh, vh);
			d += 2;
		}
		oy[0] = spu_shuffle(q0, q1, y_pick);
		oy[1] = spu_shuffle(q2, q3, y_pick);
		ou[0] = spu_shuffle(spu_shuffle(q0, q1, u_pick2), spu_shuffle(q2, q3, u_pick2), join);
		ov[0] = spu_shuffle(spu_shuffle(q0, q1, v_pick2), spu_shuffle(q2, q3, v_pick2), join);
		s += 4; oy += 2; ou += 1; ov += 1;
	}
}

static void convert_band(void)
{
	const uint32_t chunks = job.rows / ROWS;
	dma(in[0], job.yuv + (uint64_t)job.first_row * IN_ROW, IN_BYTES, 0, 0);
	for (uint32_t c = 0; c < chunks; c++) {
		const unsigned b = c & 1;
		if (c + 1 < chunks)           /* tag b^1 also covers the puts of chunk c-1: in[b^1] is free */
			dma(in[b ^ 1], job.yuv + (uint64_t)(job.first_row + (c + 1) * ROWS) * IN_ROW, IN_BYTES, b ^ 1, 0);
		wait_tag(b);                   /* chunk c is in, and chunk c-2's outputs are out */
		convert_rows(in[b], rgba[b], ybuf[b], ubuf[b], vbuf[b]);
		const uint64_t row = job.first_row + (uint64_t)c * ROWS;
		dma(rgba[b], job.rgba + row * OUT_ROW, RGBA_BYTES, b, 1);
		dma(ybuf[b], job.y + row * W, Y_BYTES, b, 1);
		dma(ubuf[b], job.u + row * (W / 2), UV_BYTES, b, 1);
		dma(vbuf[b], job.v + row * (W / 2), UV_BYTES, b, 1);
	}
	wait_tag(0);
	wait_tag(1);
}

static void post(uint32_t seq, uint32_t ticks)
{
	status.seq = seq;
	status.ticks = ticks;
	mfc_putf(&status, job.status, sizeof status, TAG_STATUS, 0, 0);   /* after the frame's data */
	wait_tag(TAG_STATUS);
}

int main(uint64_t job_ea, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	(void)arg2; (void)arg3; (void)arg4;
	mfc_get(&job, job_ea, sizeof job, TAG_JOB, 0, 0);
	wait_tag(TAG_JOB);
	for (;;) {
		const uint32_t seq = spu_read_in_mbox();
		if (seq == SPU_YUV_EXIT) break;
		spu_write_decrementer(0xFFFFFFFFu);
		convert_band();
		post(seq, 0xFFFFFFFFu - spu_read_decrementer());
	}
	post(SPU_YUV_EXITING, 0);
	sys_spu_thread_exit(0);
	return 0;
}

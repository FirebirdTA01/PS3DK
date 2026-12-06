/* SPU side of hello-spu-camera-raw: per frame (a sequence number in the
 * inbound mailbox; 0 = exit), demosaic this thread's band of a Bayer RAW8
 * frame into byte RGBA, eight rows per round, then post the sequence number
 * and the decrementer ticks spent.
 *
 * The arithmetic is bayer.c's exactly: bilinear, integer, with mirrored
 * borders (index -1 reads 1, index n reads n - 2, which keeps the Bayer
 * phase).  Each round DMAs the ten source rows it needs (the eight plus one
 * above and one below, mirrored at the frame's top and bottom). */
#include <stdint.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include "../../source/raw_job.h"

enum { W = RAW_W, H = RAW_H, ROWS = RAW_CHUNK_ROWS, OUT_ROW = W * 4, TAG = 0, TAG_JOB = 2, TAG_STATUS = 3, DMA_MAX = 16384 };

static RawJob job __attribute__((aligned(128)));
static RawStatus status __attribute__((aligned(128)));
static uint8_t src[ROWS + 2][W] __attribute__((aligned(128)));
static uint8_t out[ROWS * OUT_ROW] __attribute__((aligned(128)));

static void wait_tag(unsigned tag) { mfc_write_tag_mask(1u << tag); mfc_read_tag_status_all(); }

static int mirror(int i, int n) { return i < 0 ? -i : i >= n ? 2 * n - 2 - i : i; }

/* Colour (0 R, 1 G, 2 B) of the site at (x, y) for the pattern. */
static int site(unsigned p, int x, int y)
{
	static const int cell[4][4] = { { 0, 1, 1, 2 }, { 1, 0, 2, 1 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 } };
	return cell[p & 3][(y & 1) * 2 + (x & 1)];
}

/* Pixel at frame column x (mirrored) of local row r (0 = the row above the chunk). */
static unsigned at(int r, int x) { return src[r][mirror(x, W)]; }

static void demosaic_chunk(int y0)
{
	for (int k = 0; k < ROWS + 2; k++)
		mfc_get(src[k], job.raw + (uint64_t)mirror(y0 - 1 + k, H) * W, W, TAG, 0, 0);
	wait_tag(TAG);
	for (int dy = 0; dy < ROWS; dy++) {
		const int y = y0 + dy, r = dy + 1;
		uint8_t *d = out + (unsigned)dy * OUT_ROW;
		for (int x = 0; x < W; x++, d += 4) {
			const int c = site(job.pattern, x, y);
			const unsigned self = at(r, x);
			const unsigned cross = at(r, x - 1) + at(r, x + 1) + at(r - 1, x) + at(r + 1, x);
			const unsigned diag = at(r - 1, x - 1) + at(r - 1, x + 1) + at(r + 1, x - 1) + at(r + 1, x + 1);
			const unsigned horiz = at(r, x - 1) + at(r, x + 1), vert = at(r - 1, x) + at(r + 1, x);
			unsigned v[3];
			if (c == 1) {
				const int row_has_red = site(job.pattern, x ^ 1, y) == 0;
				v[1] = self;
				v[0] = (row_has_red ? horiz : vert) / 2;
				v[2] = (row_has_red ? vert : horiz) / 2;
			} else {
				v[c] = self;
				v[1] = (cross + 2) / 4;
				v[2 - c] = (diag + 2) / 4;
			}
			d[0] = (uint8_t)v[0]; d[1] = (uint8_t)v[1]; d[2] = (uint8_t)v[2]; d[3] = 255;
		}
	}
	uint64_t ea = job.rgba + (uint64_t)y0 * OUT_ROW;
	uint8_t *p = out;
	for (uint32_t left = ROWS * OUT_ROW; left; ) {
		const uint32_t n = left > DMA_MAX ? DMA_MAX : left;
		mfc_put(p, ea, n, TAG, 0, 0);
		p += n; ea += n; left -= n;
	}
	wait_tag(TAG);
}

static void post(uint32_t seq, uint32_t ticks)
{
	status.seq = seq;
	status.ticks = ticks;
	mfc_putf(&status, job.status, sizeof status, TAG_STATUS, 0, 0);
	wait_tag(TAG_STATUS);
}

int main(uint64_t job_ea, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	(void)arg2; (void)arg3; (void)arg4;
	mfc_get(&job, job_ea, sizeof job, TAG_JOB, 0, 0);
	wait_tag(TAG_JOB);
	for (;;) {
		const uint32_t seq = spu_read_in_mbox();
		if (seq == RAW_EXIT) break;
		job.pattern = seq & 3u;          /* the word is (sequence << 2) | Bayer order */
		spu_write_decrementer(0xFFFFFFFFu);
		for (uint32_t y = 0; y < job.rows; y += ROWS) demosaic_chunk((int)(job.first_row + y));
		post(seq, 0xFFFFFFFFu - spu_read_decrementer());
	}
	post(RAW_EXITING, 0);
	sys_spu_thread_exit(0);
	return 0;
}

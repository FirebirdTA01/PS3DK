#ifndef SPU_FINISH_H
#define SPU_FINISH_H
/* Finishing the one-thread SPU group of hello-ppu-gcm-fp16-helpers, apart
 * from lv2: the sample maps SpuFinishOps to the real calls, and a host test
 * (tests/sdk/gcm-fp16-sample-spu-test.sh) to mocks with injected faults.
 *
 * The thread exits on its own after its DMA.  Success needs the join to
 * report all threads exited AND the thread's own exit status to read back 0.
 * The group and image are released only once the group is known to be
 * stopped: after a successful join, or after a successful terminate and a
 * successful second join; otherwise they are left for process teardown.  The
 * first failure is kept. */
#include <stdint.h>

enum { SPU_FINISH_ALL_THREADS_EXIT = 0x0002 };   /* SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT */

typedef struct SpuFinishOps {
	void *ctx;
	int (*join)(void *, uint32_t *cause, uint32_t *status);
	int (*exit_status)(void *, int32_t *status);
	int (*terminate)(void *);
	int (*destroy)(void *);
	int (*image_close)(void *);
} SpuFinishOps;

typedef struct SpuFinish {
	int rc;          /* first failure, 0 when the thread finished cleanly */
	int released;    /* release was attempted (group known stopped); a failed destroy or close shows in rc */
	uint32_t cause;
	int32_t exit_status;
} SpuFinish;

static inline SpuFinish spu_finish(const SpuFinishOps *o)
{
	SpuFinish f = { 0, 0, 0, -1 };
	uint32_t status = 0;
	int rc = o->join(o->ctx, &f.cause, &status), stopped = 0;
	if (rc) {
		f.rc = rc;                                      /* not proven stopped: stop it before any release */
		if (o->terminate(o->ctx) == 0 && o->join(o->ctx, &f.cause, &status) == 0) stopped = 1;
	} else {
		stopped = 1;
		if (f.cause != SPU_FINISH_ALL_THREADS_EXIT) f.rc = -1;
		const int q = o->exit_status(o->ctx, &f.exit_status);
		if (!f.rc && q) f.rc = q;
		if (!f.rc && f.exit_status != 0) f.rc = -2;
	}
	if (!stopped) return f;                             /* retained for process teardown */
	const int d = o->destroy(o->ctx), c = o->image_close(o->ctx);
	if (!f.rc) f.rc = d ? d : c;
	f.released = 1;
	return f;
}

#endif

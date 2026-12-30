/* The SPU workers of libmstream (sdk/libmstream/spu/ms_worker.c, built with another name for main) on the host.
 *
 * A transfer moves nothing until its tag is waited for.  Then everything that is under way happens in the least
 * convenient order the MFC may choose: the newest first, a fenced one after all before it.  Until then the target of
 * a get holds rubbish.  So a missing wait, a get that overtakes a put, and a result written after the completion
 * all show. */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include "worker.h"

int ms_plain_worker(uint64_t job_ea, uint64_t b, uint64_t c, uint64_t d);
int ms_effects_worker(uint64_t job_ea, uint64_t b, uint64_t c, uint64_t d);

static struct { int put, fenced; uint8_t *ls, *ea; uint32_t bytes; } queue[512];
static int queued, woken, completed;
static const char *wrong;
static uint64_t done_ea;
static jmp_buf asleep;

static void add(int put, int fenced, volatile void *ls, uint64_t ea, uint32_t n)
{
	const int whole = n && n <= 16384 && !(n & 15) && !(ea & 15) && !((uintptr_t)ls & 15);
	const int small = (n == 1 || n == 2 || n == 4 || n == 8) && !(ea & (n - 1u)) && ((uintptr_t)ls & 15) == (ea & 15);
	if (!whole && !small) { wrong = "a transfer that the MFC refuses"; return; }
	if (queued == 512) abort();
	if (!put) memset((void *)(uintptr_t)ls, 0xEE, n);
	queue[queued].put = put; queue[queued].fenced = fenced; queue[queued].ls = (uint8_t *)(uintptr_t)ls;
	queue[queued].ea = (uint8_t *)(uintptr_t)ea; queue[queued++].bytes = n;
}
void mfc_get(volatile void *ls, uint64_t ea, uint32_t n, uint32_t tag, uint32_t t, uint32_t r) { (void)tag; (void)t; (void)r; add(0, 0, ls, ea, n); }
void mfc_put(volatile void *ls, uint64_t ea, uint32_t n, uint32_t tag, uint32_t t, uint32_t r) { (void)tag; (void)t; (void)r; add(1, 0, ls, ea, n); }
void mfc_putf(volatile void *ls, uint64_t ea, uint32_t n, uint32_t tag, uint32_t t, uint32_t r) { (void)tag; (void)t; (void)r; add(1, 1, ls, ea, n); }

static void happen(int i)
{
	if (queue[i].put && completed) wrong = "a put after the completion";
	if (queue[i].put) memcpy(queue[i].ea, queue[i].ls, queue[i].bytes); else memcpy(queue[i].ls, queue[i].ea, queue[i].bytes);
	if (queue[i].put && (uint64_t)(uintptr_t)queue[i].ea == done_ea) completed = 1;
}
void mfc_write_tag_mask(uint32_t mask) { (void)mask; }
uint32_t mfc_read_tag_status_all(void)
{
	for (int from = 0; from < queued; ) {
		int to = from; while (to < queued && !queue[to].fenced) to++;
		/* one behind a fence may still overtake it: that is what the check for a late put is for */
		for (int i = to - 1; i >= from; i--) happen(i);
		if (to < queued) happen(to);
		from = to + 1;
	}
	queued = 0;
	return 0;
}
uint32_t spu_read_in_mbox(void)
{
	if (woken) longjmp(asleep, 1);
	woken = 1;
	return 0;
}
void sys_spu_thread_exit(int status) { (void)status; wrong = "the worker ended"; longjmp(asleep, 1); }

const char *worker_run(const ms_job *job, int fx)
{
	queued = woken = completed = 0; wrong = 0; done_ea = job->done_ea;
	if (!setjmp(asleep)) (void)(fx ? ms_effects_worker : ms_plain_worker)((uint64_t)(uintptr_t)job, 0, 0, 0);
	if (!wrong && queued) wrong = "a transfer that nobody waited for";
	if (!wrong && !completed) wrong = "no completion";
	return wrong;
}

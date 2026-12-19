/* A callback of libmstream that is raised while another one is being delivered, and the other way
 * round, at each memory fence in turn: the order is fixed here, no second thread is needed. */
#include <stdio.h>
#include <stdlib.h>

static void at_fence(void);
/* a macro does not expand inside itself: the second one is the compiler's */
#define __atomic_thread_fence(order) (at_fence(), __atomic_thread_fence(order))
#include "ms_core.c"

static ms_system sys;
static char buffers[4];
static int wait_for, raise, heard_n, heard_size[8], fences;

static void heard(int stream, void *user, int type, void *buffer, int size)
{
	(void)stream; (void)user;
	if (buffer != &buffers[size] || type != size + 1) size = -1;   /* parts of two events */
	if (heard_n < 8) heard_size[heard_n] = size;
	heard_n++;
}
static void push(int n) { ms_event_push(&sys, 0, n + 1, &buffers[n], n); }
static void at_fence(void)
{
	fences++;
	if (wait_for && --wait_for == 0) { if (raise) push(2); else ms_events_deliver(&sys); }
}

int main(void)
{
	const ms_config mc = { 1, 0, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	int bad = 0, cases = 0;
	if (!mem) return 2;
	for (raise = 0; raise < 2; raise++)
		for (int at = 1; at <= 3; at++) {
			if (ms_system_init(&sys, mem, &mc) || ms_stream_open(&sys) != 0) return 2;
			sys.streams[0].callback = heard;
			wait_for = 0; heard_n = 0;
			push(1); fences = 0;
			wait_for = at;
			if (raise) ms_events_deliver(&sys); else push(2);
			const int inside = fences;
			wait_for = 0;
			ms_events_deliver(&sys); ms_events_deliver(&sys);
			/* the newest arrives once, last; the older one at most once, before it */
			const int ok = inside > at && heard_n >= 1 && heard_n <= 2 && heard_size[heard_n - 1] == 2 && (heard_n == 1 || heard_size[0] == 1);
			/* both halves of an event are only seen together: nothing is delivered in between */
			const int right = ok && heard_n == 1;
			printf("%s: %s at fence %d: %d delivered, last %d\n", right ? "ok" : "FAIL", raise ? "raised" : "delivered", at, heard_n, heard_n ? heard_size[heard_n - 1] : -1);
			bad += !right; cases++;
		}
	free(mem);
	printf("libmstream-events-order: %d cases, %d failures\n", cases, bad);
	return bad != 0;
}

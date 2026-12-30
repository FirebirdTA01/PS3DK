/* Callbacks of libmstream raised by one thread and delivered by another: never torn, never twice,
 * never out of order, and the last one always arrives.  Also built with the thread sanitizer. */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include "ms_core.h"
#include "ms_lock.h"

#define EVENTS 20000

static ms_system sys;
static pthread_barrier_t start;
static char buffers[2][16];
static int users[2];
static int done, last = -1, seen, bad;

static void heard(int stream, void *user, int type, void *buffer, int size)
{
	if (stream != 0 || user != &users[0] || type != 1 + size % 4 || buffer != buffers[size & 1] || size <= last) bad++;
	last = size;
	seen++;
}

static void *mixer(void *arg)
{
	(void)arg;
	pthread_barrier_wait(&start);
	for (int i = 0; i < EVENTS; i++) {
		ms_lock();   /* as the planner does */
		ms_event_push(&sys, 0, 1 + i % 4, buffers[i & 1], i);
		ms_unlock();
		if (i % 4 == 0) sched_yield();
	}
	__atomic_store_n(&done, 1, __ATOMIC_RELEASE);
	return 0;
}

int main(void)
{
	const ms_config mc = { 2, 0, 0, 0 };
	pthread_t t;
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	if (ms_lock_make() != 0 || !mem || ms_system_init(&sys, mem, &mc) || ms_stream_open(&sys) != 0) return 2;
	sys.streams[0].callback = heard; sys.streams[0].user = &users[0];
	pthread_barrier_init(&start, 0, 2);
	if (pthread_create(&t, 0, mixer, 0)) return 2;
	pthread_barrier_wait(&start);
	for (int n = 0; !__atomic_load_n(&done, __ATOMIC_ACQUIRE); n++) {
		ms_events_deliver(&sys);
		if (n % 8 == 0) sched_yield();
	}
	pthread_join(t, 0);
	ms_events_deliver(&sys);
	if (ms_events_deliver(&sys) != 0) bad++;
	printf("libmstream-events: %d of %d seen, last %d, %d wrong\n", seen, EVENTS, last, bad);
	free(mem);
	return bad || last != EVENTS - 1;
}

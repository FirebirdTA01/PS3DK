/*
 * gcm-debug-concurrency-host.c - the threads of the checker concurrency
 * test (policy A: callbacks installed before the threads start, never
 * replaced while they run).  Built WITHOUT the SDK headers so the host's
 * pthreads are used; the GCM work is in gcm-debug-concurrency-gcm.c.
 *
 * Two threads each check their own context (hook span and
 * cellGcmDebugFinish), one valid and one invalid packet per round, while a
 * third toggles checking on and off.  gcm-debug-concurrency-test.sh also
 * runs it under ThreadSanitizer: any data race fails.  Every diagnostic
 * must name the invalid packet, and the per-thread recursion guard must
 * block only the re-entering thread.
 */
#include <pthread.h>
#include <stdio.h>

#define ROUNDS 20000

void cc_install(void);
void cc_toggle(unsigned on);
void cc_rounds(int rounds);
int cc_summary(int rounds_total);

static int stop;

static void *worker(void *arg) { (void)arg; cc_rounds(ROUNDS); return 0; }

static void *toggler(void *arg)
{
    (void)arg;
    unsigned i = 0;
    while (!__atomic_load_n(&stop, __ATOMIC_RELAXED))
        cc_toggle(++i & 1u);
    cc_toggle(1);
    return 0;
}

int main(void)
{
    cc_install();
    pthread_t a, b, t;
    pthread_create(&t, 0, toggler, 0);
    pthread_create(&a, 0, worker, 0);
    pthread_create(&b, 0, worker, 0);
    pthread_join(a, 0);
    pthread_join(b, 0);
    __atomic_store_n(&stop, 1, __ATOMIC_RELAXED);
    pthread_join(t, 0);
    return cc_summary(2 * ROUNDS) ? 0 : 1;
}

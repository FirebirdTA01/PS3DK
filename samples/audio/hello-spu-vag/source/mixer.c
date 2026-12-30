/* mixer.c - runs the SPU program from the PPU.  See mixer.h. */
#include "mixer.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <sys/event.h>
#include <sys/event_queue.h>
#include <sys/spu_image.h>
#include <sys/spu_initialize.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>
#include <sys/sys_time.h>

#include "mix_worker_bin.h"
#include "worker.h"

#define PRIORITY      100
#define LOOK_AGAIN_US 5000u         /* the longest sleep before the answer is read again */
#define NO_ANSWER_US  500000u       /* the SPU is taken for dead: an error, not a delay */

/* Static: when the SPU has to be killed, a transfer may still arrive here. */
typedef struct mixer_memory {
    mix_order  order[WORKER_SLOTS];
    mix_out    out[WORKER_SLOTS];
    mix_answer answer[WORKER_SLOTS];
} mixer_memory;

#ifndef MIXER_MEMORY
static mixer_memory memory;
#define MIXER_MEMORY (&memory)
#endif

static struct {
    sys_event_queue_t      queue;
    sys_spu_image_t        image;
    sys_spu_thread_group_t group;
    sys_spu_thread_t       thread;
    int have_queue, have_image, have_group, running, failed;
    uint32_t sent, taken;           /* the last order sent, the last one taken back */
} spu;

static int note(const char *what, int rc)
{
    if (rc)
        printf("  SPU: %s 0x%08x\n", what, (unsigned)rc);
    return rc;
}

static int start(void)
{
    int rc = sys_spu_initialize(1, 0);
    if (rc != 0 && rc != (int)EBUSY)       /* busy: the program did it before */
        return note("initialize", rc);
    memset(MIXER_MEMORY, 0, sizeof(mixer_memory));

    sys_event_queue_attr_t queue_attr;
    sys_event_queue_attribute_initialize(queue_attr);
    if ((rc = note("event queue", sys_event_queue_create(&spu.queue, &queue_attr, 0, 16))))
        return rc;
    spu.have_queue = 1;
    if ((rc = note("image", sys_spu_image_import(&spu.image, mix_worker_bin, SYS_SPU_IMAGE_DIRECT))))
        return rc;
    spu.have_image = 1;

    sys_spu_thread_group_attribute_t group_attr;
    memset(&group_attr, 0, sizeof(group_attr));
    group_attr.name = "vag mixer";
    group_attr.nsize = sizeof("vag mixer");
    if ((rc = note("thread group", sys_spu_thread_group_create(&spu.group, 1, PRIORITY, &group_attr))))
        return rc;
    spu.have_group = 1;

    sys_spu_thread_attribute_t attr;
    memset(&attr, 0, sizeof(attr));
    attr.name = "vag mixer";
    attr.nsize = sizeof("vag mixer");
    attr.option = SPU_THREAD_ATTR_NONE;
    sys_spu_thread_argument_t arg = { MIX_EA(MIXER_MEMORY->order), 0, 0, 0 };
    if ((rc = note("thread", sys_spu_thread_initialize(&spu.thread, spu.group, 0, &spu.image, &attr, &arg)))
        || (rc = note("event port", sys_spu_thread_connect_event(spu.thread, spu.queue, SYS_SPU_THREAD_EVENT_USER,
                                                                 WORKER_EVENT_PORT)))
        || (rc = note("start", sys_spu_thread_group_start(spu.group))))
        return rc;
    spu.running = 1;
    return 0;
}

int mixer_start(void)
{
    memset(&spu, 0, sizeof(spu));
    const int rc = start();
    if (rc)
        mixer_stop();
    return rc;
}

mix_order *mixer_order(uint32_t number)
{
    return &MIXER_MEMORY->order[number % WORKER_SLOTS];
}

int mixer_send(uint32_t number)
{
    mix_order *o = mixer_order(number);
    o->number = number;
    o->out = MIX_EA(&MIXER_MEMORY->out[number % WORKER_SLOTS]);
    o->answer = MIX_EA(&MIXER_MEMORY->answer[number % WORKER_SLOTS]);
    __sync_synchronize();           /* the order is in memory before its number is sent */
    const int rc = note("order", sys_spu_thread_write_spu_mb(spu.thread, number));
    if (rc)
        spu.failed = 1;
    else
        spu.sent = number;
    return rc;
}

const mix_out *mixer_take(uint32_t number, mix_answer *answer, int *waited)
{
    const uint32_t slot = number % WORKER_SLOTS;
    const volatile uint32_t *done = &MIXER_MEMORY->answer[slot].number;
    const uint64_t from = (uint64_t)sys_time_get_system_time();
    *waited = *done != number;
    /* Only the answer counts.  An event may belong to the other order, and it
     * may be lost: it only ends the sleep early. */
    while (*done != number) {
        sys_event_t event;
        const int rc = sys_event_queue_receive(spu.queue, &event, LOOK_AGAIN_US);
        if (rc != 0 && rc != ETIMEDOUT) {
            note("wait", rc);
            spu.failed = 1;
            return NULL;
        }
        if (*done != number && (uint64_t)sys_time_get_system_time() - from > NO_ANSWER_US) {
            printf("  SPU: no answer to order %u\n", (unsigned)number);
            spu.failed = 1;
            return NULL;
        }
    }
    __sync_synchronize();           /* the sound is read only after the answer */
    *answer = MIXER_MEMORY->answer[slot];
    spu.taken = number;
    return &MIXER_MEMORY->out[slot];
}

int mixer_stop(void)
{
    int first = 0, rc;
    if (spu.running) {
        /* A join has no time limit; mixer_take has one. */
        while (!spu.failed && spu.taken != spu.sent) {
            mix_answer answer;
            int waited;
            mixer_take(spu.taken + 1u, &answer, &waited);
        }
        if (!spu.failed && note("end", sys_spu_thread_write_spu_mb(spu.thread, WORKER_END)) != 0)
            spu.failed = 1;
        if (spu.failed) {
            first = -1;
            if (note("terminate", sys_spu_thread_group_terminate(spu.group, 1)))
                return first;              /* it was not ended: keep everything */
        }
        int cause = 0, status = 0;
        if ((rc = note("join", sys_spu_thread_group_join(spu.group, &cause, &status))))
            return rc;              /* it may still run: keep everything */
        if (!spu.failed && (cause != SYS_SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT || status != 0)) {
            printf("  SPU: ended with cause %d, status %d\n", cause, status);
            first = -1;
        }
        spu.running = 0;
    }
    if (spu.have_group && (rc = note("destroy group", sys_spu_thread_group_destroy(spu.group))) && !first)
        first = rc;
    if (spu.have_image && (rc = note("close image", sys_spu_image_close(&spu.image))) && !first)
        first = rc;
    if (spu.have_queue && (rc = note("destroy queue", sys_event_queue_destroy(spu.queue, 0))) && !first)
        first = rc;
    spu.have_group = spu.have_image = spu.have_queue = 0;
    return first;
}

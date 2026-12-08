/* snd3_audio_out.h - play libsnd3 output through a cellAudio port (PPU).
 *
 * Shared by the hello-snd3 samples so that what they render is heard, not
 * only checked.  The playback logic is in snd3_audio_out_core.h (tested on
 * the host with fake devices by tests/sdk/snd3-audio-out-host.c); this file
 * binds it to cellAudio and an LV2 event queue.
 *
 *   snd3_audio_out_t out;
 *   if (snd3_audio_out_open(&out) == 0)
 *       snd3_audio_out_play(&out, ticks, render, ctx);   // render() fills L/R
 *   snd3_audio_out_close(&out);   // plays out the tail, releases what is held,
 *                                 // returns the first failure of the session
 *
 * render(l, r, ctx) fills 256 floats per channel and returns 0, or non-zero
 * to stop playback with that value.
 */
#ifndef SND3_AUDIO_OUT_H
#define SND3_AUDIO_OUT_H

#include <errno.h>
#include <stdint.h>

#include <sys/event_queue.h>
#include <sys/sys_time.h>
#include <cell/audio.h>
#include <cell/snd3/snd3_internal.h>

#include "snd3_audio_out_core.h"

#if SND3_AO_FRAMES != PS3DK_SND3_SAMPLES_PER_TICK || SND3_AO_FRAMES != CELL_AUDIO_BLOCK_SAMPLES
#error "libsnd3 tick, cellAudio block and player block sizes differ"
#endif

typedef struct snd3_audio_dev {
    uint32_t          port;
    sys_event_queue_t queue;
    sys_ipc_key_t     key;
} snd3_audio_dev;

typedef struct snd3_audio_out {
    snd3_ao        core;
    snd3_audio_dev dev;
} snd3_audio_out_t;

static int snd3_dev_init(void *d) { (void)d; return cellAudioInit(); }

static int snd3_dev_port_open(void *d)
{
    snd3_audio_dev *v = (snd3_audio_dev *)d;
    CellAudioPortParam param = {
        .nChannel = CELL_AUDIO_PORT_2CH,
        .nBlock   = CELL_AUDIO_BLOCK_16,
        .attr     = CELL_AUDIO_PORTATTR_INITLEVEL,
        .level    = 0.7f,
    };
    return cellAudioPortOpen(&param, &v->port);
}

static int snd3_dev_port_config(void *d, uint32_t *channels, uint32_t *blocks, float **ring,
                                volatile uint64_t **read_index, uint32_t *ring_bytes)
{
    snd3_audio_dev *v = (snd3_audio_dev *)d;
    CellAudioPortConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    const int rc = cellAudioGetPortConfig(v->port, &cfg);
    if (rc)
        return rc;
    *channels   = (uint32_t)cfg.nChannel;
    *blocks     = (uint32_t)cfg.nBlock;
    *ring       = (float *)(uintptr_t)cfg.portAddr;
    *read_index = (volatile uint64_t *)(uintptr_t)cfg.readIndexAddr;
    *ring_bytes = (uint32_t)cfg.portSize;
    return 0;
}

static int snd3_dev_queue_create(void *d)
{
    snd3_audio_dev *v = (snd3_audio_dev *)d;
    return cellAudioCreateNotifyEventQueue(&v->queue, &v->key);
}
static int snd3_dev_queue_attach(void *d)  { return cellAudioSetNotifyEventQueue(((snd3_audio_dev *)d)->key); }
static int snd3_dev_queue_drain(void *d)   { return sysEventQueueDrain(((snd3_audio_dev *)d)->queue); }
static int snd3_dev_port_start(void *d)    { return cellAudioPortStart(((snd3_audio_dev *)d)->port); }

static int snd3_dev_wait(void *d, uint32_t timeout_us)
{
    sys_event_t ev;
    const int rc = sysEventQueueReceive(((snd3_audio_dev *)d)->queue, &ev, timeout_us);
    return rc == ETIMEDOUT ? SND3_AO_WAIT_TIMEOUT : rc;
}

static int snd3_dev_port_stop(void *d)     { return cellAudioPortStop(((snd3_audio_dev *)d)->port); }
static int snd3_dev_queue_detach(void *d)  { return cellAudioRemoveNotifyEventQueue(((snd3_audio_dev *)d)->key); }
static int snd3_dev_queue_destroy(void *d) { return sysEventQueueDestroy(((snd3_audio_dev *)d)->queue, 0); }
static int snd3_dev_port_close(void *d)    { return cellAudioPortClose(((snd3_audio_dev *)d)->port); }
static int snd3_dev_quit(void *d)          { (void)d; return cellAudioQuit(); }
/* lwsync orders the ring stores before the device sees them and the
 * read-index load against the stores that follow it. */
static void snd3_dev_barrier(void)         { __asm__ volatile("lwsync" ::: "memory"); }
static uint64_t snd3_dev_now_us(void *d)   { (void)d; return (uint64_t)sys_time_get_system_time(); }

static const snd3_ao_ops snd3_audio_ops = {
    snd3_dev_init, snd3_dev_port_open, snd3_dev_port_config, snd3_dev_queue_create, snd3_dev_queue_attach,
    snd3_dev_queue_drain, snd3_dev_port_start, snd3_dev_wait, snd3_dev_port_stop, snd3_dev_queue_detach,
    snd3_dev_queue_destroy, snd3_dev_port_close, snd3_dev_quit, snd3_dev_barrier, snd3_dev_now_us,
};

static int snd3_audio_out_open(snd3_audio_out_t *o)
{
    memset(&o->dev, 0, sizeof(o->dev));
    return snd3_ao_open(&o->core, &snd3_audio_ops, &o->dev);
}

static int snd3_audio_out_play(snd3_audio_out_t *o, uint32_t ticks, snd3_ao_render_fn render, void *ctx)
{
    return snd3_ao_play(&o->core, ticks, render, ctx);
}

static int snd3_audio_out_close(snd3_audio_out_t *o)
{
    return snd3_ao_close(&o->core);
}

#endif /* SND3_AUDIO_OUT_H */

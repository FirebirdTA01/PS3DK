/* snd3_audio_out.h - play libsnd3 output through a cellAudio port.
 *
 * Shared by the hello-snd3 samples so that what they render is heard, not
 * only checked.  libsnd3 renders one tick of PS3DK_SND3_SAMPLES_PER_TICK
 * (256) frames at 48 kHz per cellSnd3Synthesis call, which is exactly one
 * cellAudio block, so the player asks for one tick per port event and writes
 * it, interleaved as stereo float, a few blocks ahead of the port's read
 * head.
 *
 *   snd3_audio_out_t out;
 *   if (snd3_audio_out_open(&out) == 0) {
 *       snd3_audio_out_play(&out, ticks, render, ctx);   // render() fills L/R
 *       snd3_audio_out_close(&out);                       // drains with silence
 *   }
 *
 * render(l, r, ctx) fills 256 floats per channel and returns 0, or non-zero
 * to stop playback early with that value.  Every cellAudio failure is
 * reported and returned; close always runs the full teardown and returns
 * the first failure it saw.
 */
#ifndef SND3_AUDIO_OUT_H
#define SND3_AUDIO_OUT_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#include <sys/event_queue.h>
#include <cell/audio.h>
#include <cell/snd3/snd3_internal.h>

#define SND3_AUDIO_OUT_FRAMES PS3DK_SND3_SAMPLES_PER_TICK

#if SND3_AUDIO_OUT_FRAMES != CELL_AUDIO_BLOCK_SAMPLES
#error "libsnd3 tick and cellAudio block sizes differ"
#endif

typedef int (*snd3_audio_out_render_fn)(float *l, float *r, void *ctx);

typedef struct snd3_audio_out {
    int                inited;     /* cellAudioInit succeeded */
    int                port_open;
    int                queue_made;
    int                queue_set;
    int                started;
    uint32_t           port;
    sys_event_queue_t  queue;
    sys_ipc_key_t      key;
    volatile uint64_t *read_index;
    float             *ring;
    uint32_t           n_block;
    uint32_t           block_floats;
    uint32_t           port_size;
} snd3_audio_out_t;

static float snd3_audio_out_l[SND3_AUDIO_OUT_FRAMES];
static float snd3_audio_out_r[SND3_AUDIO_OUT_FRAMES];
static float snd3_audio_out_block[SND3_AUDIO_OUT_FRAMES * 2] __attribute__((aligned(16)));

static void snd3_audio_out_write(snd3_audio_out_t *o, const float *interleaved)
{
    const uint64_t ri = *o->read_index;
    const uint32_t wi = (uint32_t)((ri + o->n_block / 2u) % o->n_block);
    memcpy(&o->ring[wi * o->block_floats], interleaved, (size_t)o->block_floats * sizeof(float));
}

static int snd3_audio_out_open(snd3_audio_out_t *o)
{
    memset(o, 0, sizeof(*o));
    int rc = cellAudioInit();
    if (rc) { printf("  audio: cellAudioInit 0x%08x\n", (unsigned)rc); return rc; }
    o->inited = 1;

    CellAudioPortParam param = {
        .nChannel = CELL_AUDIO_PORT_2CH,
        .nBlock   = CELL_AUDIO_BLOCK_16,
        .attr     = CELL_AUDIO_PORTATTR_INITLEVEL,
        .level    = 0.7f,
    };
    rc = cellAudioPortOpen(&param, &o->port);
    if (rc) { printf("  audio: cellAudioPortOpen 0x%08x\n", (unsigned)rc); return rc; }
    o->port_open = 1;

    CellAudioPortConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rc = cellAudioGetPortConfig(o->port, &cfg);
    if (rc) { printf("  audio: cellAudioGetPortConfig 0x%08x\n", (unsigned)rc); return rc; }
    o->read_index   = (volatile uint64_t *)(uintptr_t)cfg.readIndexAddr;
    o->ring         = (float *)(uintptr_t)cfg.portAddr;
    o->n_block      = (uint32_t)cfg.nBlock;
    o->block_floats = (uint32_t)cfg.nChannel * SND3_AUDIO_OUT_FRAMES;
    o->port_size    = (uint32_t)cfg.portSize;
    if (cfg.nChannel != 2u || o->block_floats * sizeof(float) * o->n_block > o->port_size) {
        printf("  audio: unexpected port layout (%llu channels, %u blocks, %u bytes)\n",
               (unsigned long long)cfg.nChannel, (unsigned)o->n_block, (unsigned)o->port_size);
        return -1;
    }

    rc = cellAudioCreateNotifyEventQueue(&o->queue, &o->key);
    if (rc) { printf("  audio: CreateNotifyEventQueue 0x%08x\n", (unsigned)rc); return rc; }
    o->queue_made = 1;
    rc = cellAudioSetNotifyEventQueue(o->key);
    if (rc) { printf("  audio: SetNotifyEventQueue 0x%08x\n", (unsigned)rc); return rc; }
    o->queue_set = 1;
    sysEventQueueDrain(o->queue);

    memset(o->ring, 0, o->port_size);
    rc = cellAudioPortStart(o->port);
    if (rc) { printf("  audio: cellAudioPortStart 0x%08x\n", (unsigned)rc); return rc; }
    o->started = 1;
    return 0;
}

/* Render and play `ticks` ticks (each 256 frames, 5.33 ms).  Returns 0, a
 * cellAudio/event failure, or the render callback's non-zero result. */
static int snd3_audio_out_play(snd3_audio_out_t *o, uint32_t ticks, snd3_audio_out_render_fn render, void *ctx)
{
    for (uint32_t t = 0; t < ticks; t++) {
        sys_event_t ev;
        int rc = sysEventQueueReceive(o->queue, &ev, 4 * 1000 * 1000);
        if (rc != 0 && rc != ETIMEDOUT) {
            printf("  audio: event wait 0x%08x\n", (unsigned)rc);
            return rc;
        }
        rc = render(snd3_audio_out_l, snd3_audio_out_r, ctx);
        if (rc != 0)
            return rc;
        for (uint32_t i = 0; i < SND3_AUDIO_OUT_FRAMES; i++) {
            snd3_audio_out_block[2u * i + 0u] = snd3_audio_out_l[i];
            snd3_audio_out_block[2u * i + 1u] = snd3_audio_out_r[i];
        }
        snd3_audio_out_write(o, snd3_audio_out_block);
    }
    return 0;
}

/* Fill the ring with silence, stop, and release everything that was set
 * up, whatever failed earlier.  Returns the first teardown failure. */
static int snd3_audio_out_close(snd3_audio_out_t *o)
{
    int first = 0, rc;
    if (o->started) {
        memset(snd3_audio_out_block, 0, sizeof(snd3_audio_out_block));
        for (uint32_t i = 0; i < o->n_block + 4u; i++) {
            sys_event_t ev;
            (void)sysEventQueueReceive(o->queue, &ev, 100 * 1000);
            snd3_audio_out_write(o, snd3_audio_out_block);
        }
        if ((rc = cellAudioPortStop(o->port))) { printf("  audio: PortStop 0x%08x\n", (unsigned)rc); if (!first) first = rc; }
    }
    if (o->queue_set && (rc = cellAudioRemoveNotifyEventQueue(o->key))) {
        printf("  audio: RemoveNotifyEventQueue 0x%08x\n", (unsigned)rc); if (!first) first = rc;
    }
    if (o->queue_made && (rc = sysEventQueueDestroy(o->queue, 0))) {
        printf("  audio: event queue destroy 0x%08x\n", (unsigned)rc); if (!first) first = rc;
    }
    if (o->port_open && (rc = cellAudioPortClose(o->port))) {
        printf("  audio: PortClose 0x%08x\n", (unsigned)rc); if (!first) first = rc;
    }
    if (o->inited && (rc = cellAudioQuit())) {
        printf("  audio: cellAudioQuit 0x%08x\n", (unsigned)rc); if (!first) first = rc;
    }
    memset(o, 0, sizeof(*o));
    return first;
}

#endif /* SND3_AUDIO_OUT_H */

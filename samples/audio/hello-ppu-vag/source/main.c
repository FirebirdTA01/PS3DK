/*
 * hello-ppu-vag - loads VAG files, decodes them on the PPU and plays them.
 *
 * tune-once.vag plays to its end; after a pause, tune-loop.vag plays its loop
 * three times and fades out.  Both come from assets/tune.wav: the build runs
 * `vagconv build` on the two project files beside it.
 *
 * vag.c is the decoder.  check.c compares it with `vagconv decode` before
 * anything is heard.  The audio port is run by ../common/snd3_audio_out.h,
 * which asks render() for 256 samples at a time.
 *
 * Quit on the XMB ends the program at any time.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/cell_fs.h>
#include <cell/sysutil.h>
#include <sys/process.h>

#include "check.h"
#include "snd3_audio_out.h"
#include "vag.h"

SYS_PROCESS_PARAM(1001, 0x10000);

#define RATE         48000u         /* of the audio port; the files have the same */
#define LOOP_PASSES  3u
#define FADE         RATE           /* 1 s */
#define PAUSE        (RATE / 2u)
#define QUIT_FADE    SND3_AO_FRAMES /* 5 ms, so that Quit does not click */
#define TICKS        4u             /* blocks of 256 samples between two looks at the XMB */
#define MAX_FILE     (16u * 1024u * 1024u)

/* ---- the XMB ---------------------------------------------------------- */

static volatile int quit;

static void on_sysutil(uint64_t status, uint64_t param, void *user)
{
    (void)param; (void)user;
    if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
        quit = 1;
}

/* ---- files ------------------------------------------------------------ */

static void *read_file(const char *path, size_t *size)
{
    int fd;
    if (cellFsOpen(path, CELL_FS_O_RDONLY, &fd, NULL, 0) != CELL_FS_SUCCEEDED)
        return NULL;
    CellFsStat st;
    uint8_t *data = NULL;
    uint64_t done = 0;
    if (cellFsFstat(fd, &st) == CELL_FS_SUCCEEDED && st.st_size > 0 && st.st_size <= MAX_FILE)
        data = malloc((size_t)st.st_size);
    while (data && done < st.st_size) {
        uint64_t got = 0;
        if (cellFsRead(fd, data + done, st.st_size - done, &got) != CELL_FS_SUCCEEDED || got == 0) {
            free(data);
            data = NULL;
        }
        done += got;
    }
    cellFsClose(fd);
    *size = (size_t)done;
    return data;
}

/* The files lie beside the program: in the folder of argv[0], or in /app_home
 * when a loader gives no path. */
static void *load(const char *program, const char *name, size_t *size)
{
    char path[256];
    const char *slash = program && program[0] == '/' ? strrchr(program, '/') : NULL;
    void *data = NULL;
    if (slash) {
        snprintf(path, sizeof(path), "%.*s/%s", (int)(slash - program), program, name);
        data = read_file(path, size);
    }
    if (!data) {
        snprintf(path, sizeof(path), "/app_home/%s", name);
        data = read_file(path, size);
    }
    if (data)
        printf("  %s: %u bytes\n", path, (unsigned)*size);
    return data;
}

/* ---- sound ------------------------------------------------------------ */

typedef struct voice {
    vag_sound *sound;                   /* NULL: silence */
    int16_t    pcm[VAG_BLOCK_SAMPLES];
    uint32_t   used;                    /* samples of pcm that are played */
    uint32_t   fade, fade_left;         /* fade 0: full volume */
} voice;

static float next_sample(voice *v)
{
    if (v->used == VAG_BLOCK_SAMPLES) {
        if (!v->sound || !vag_next(v->sound, v->pcm))
            return 0.0f;
        v->used = 0;
    }
    float s = (float)v->pcm[v->used++] / 32768.0f;
    if (v->fade) {
        s *= (float)v->fade_left / (float)v->fade;
        if (v->fade_left)
            v->fade_left--;
    }
    return s;
}

static int render(float *l, float *r, void *ctx)
{
    for (uint32_t i = 0; i < SND3_AO_FRAMES; i++)
        l[i] = r[i] = next_sample(ctx);
    return 0;
}

static void start_fade(voice *v, uint32_t samples)
{
    if (v->fade) {
        /* Already fading: go on from here, only faster. */
        const float at = (float)v->fade_left / (float)v->fade;
        v->fade_left = (uint32_t)(at * (float)samples);
    } else {
        v->fade_left = samples;
    }
    v->fade = samples;
}

/* Plays `samples` samples, or up to Quit.  The port takes whole ticks of 256
 * samples, so up to 255 more than asked are played.  Returns 0 or an error of
 * the port. */
static int play(snd3_audio_out_t *out, voice *v, uint32_t samples)
{
    uint32_t ticks = (samples + SND3_AO_FRAMES - 1u) / SND3_AO_FRAMES;
    int rc = 0;
    while (rc == 0 && ticks > 0 && !quit) {
        const uint32_t n = ticks < TICKS ? ticks : TICKS;
        rc = snd3_audio_out_play(out, n, render, v);
        ticks -= n;
        cellSysutilCheckCallback();
    }
    if (rc == 0 && quit) {
        start_fade(v, QUIT_FADE);
        rc = snd3_audio_out_play(out, 1u, render, v);
        v->sound = NULL;
    }
    return rc;
}

/* ---- the program ------------------------------------------------------ */

typedef struct tune {
    const char *vag_name, *wav_name;
    void       *file;
    vag_sound   sound;
} tune;

/* Loads one sound and compares it.  Returns 0 when it cannot be played or
 * decodes to wrong samples.  Without a reference it is still played. */
static int prepare(tune *t, const char *program, uint32_t *compared, int *without)
{
    size_t size = 0;
    t->file = load(program, t->vag_name, &size);
    if (!t->file) {
        printf("  %s: cannot be read\n", t->vag_name);
        return 0;
    }
    const char *why = vag_open(&t->sound, t->file, size);
    if (!why && t->sound.rate != RATE)
        why = "this sample plays 48000 Hz only";
    if (why) {
        printf("  %s: %s\n", t->vag_name, why);
        return 0;
    }

    void *wav = load(program, t->wav_name, &size);
    if (!wav) {
        printf("  %s: not compared, %s cannot be read\n", t->vag_name, t->wav_name);
        *without = 1;
        return 1;
    }
    uint32_t equal = 0;
    why = check_first_pass(&t->sound, wav, size, &equal);
    free(wav);
    *compared += equal;
    if (why)
        printf("  %s: %s (%u samples are equal)\n", t->vag_name, why, (unsigned)equal);
    else
        printf("  %s: %u samples equal to vagconv decode\n", t->vag_name, (unsigned)equal);
    return why == NULL;
}

int main(int argc, char **argv)
{
    const char *program = argc > 0 ? argv[0] : NULL;
    tune once = { .vag_name = "tune-once.vag", .wav_name = "tune-once.wav" };
    tune loop = { .vag_name = "tune-loop.vag", .wav_name = "tune-loop.wav" };
    uint32_t compared = 0;
    int without = 0;

    printf("hello-ppu-vag: VAG files, decoded on the PPU\n");
    int ok = prepare(&once, program, &compared, &without) && prepare(&loop, program, &compared, &without);
    if (ok && once.sound.looped) {
        printf("  tune-once.vag: has a loop and would not end\n");
        ok = 0;
    }
    if (ok && !loop.sound.looped) {
        printf("  tune-loop.vag: has no loop\n");
        ok = 0;
    }
    if (ok) {
        const int registered = cellSysutilRegisterCallback(0, on_sysutil, NULL) == 0;
        if (!registered)
            printf("  no XMB callback: Quit will not be seen\n");
        snd3_audio_out_t out;
        int rc = snd3_audio_out_open(&out);

        voice v = { .sound = &once.sound, .used = VAG_BLOCK_SAMPLES };
        if (rc == 0) {
            printf("  tune-once.vag: to its end\n");
            rc = play(&out, &v, once.sound.count * VAG_BLOCK_SAMPLES);
        }
        if (rc == 0 && !quit) {
            v = (voice){ .used = VAG_BLOCK_SAMPLES };
            rc = play(&out, &v, PAUSE);
        }
        if (rc == 0 && !quit) {
            const uint32_t one = (loop.sound.count - loop.sound.loop_start) * VAG_BLOCK_SAMPLES;
            printf("  tune-loop.vag: its loop %u times, then a fade\n", LOOP_PASSES);
            v = (voice){ .sound = &loop.sound, .used = VAG_BLOCK_SAMPLES };
            rc = play(&out, &v, loop.sound.loop_start * VAG_BLOCK_SAMPLES + LOOP_PASSES * one);
            if (rc == 0 && !quit) {
                start_fade(&v, FADE);
                rc = play(&out, &v, FADE);
            }
        }
        /* Plays out what is in the port, stops and closes it. */
        if (snd3_audio_out_close(&out) != 0)
            rc = -1;
        if (registered)
            cellSysutilUnregisterCallback(0);
        ok = registered && rc == 0;
    }
    free(once.file);
    free(loop.file);

    if (!ok) {
        printf("VAG_FAIL\n");
        return 1;
    }
    if (quit)
        printf("VAG_QUIT port closed\n");
    else if (without)
        printf("VAG_DONE not compared\n");
    else
        printf("VAG_OK compared=%u\n", (unsigned)compared);
    return 0;
}

/*
 * hello-spu-vag - up to 64 VAG voices, decoded and mixed by one SPU thread.
 *
 * One plucked voice begins; bass, chords and more plucked notes join until 64
 * voices sound; then everything fades out.  scene.c is the music.
 *
 * The PPU only writes orders, one per 256 samples: which voice plays which
 * sound, how fast and how loud (mix.h).  spu/worker.c fetches the VAG blocks
 * and mixes them with mix.c.  mixer.c starts the SPU program and hands the
 * orders over, two ahead.  check.c compares the SPU with `vagconv decode` and
 * with the PPU before anything is heard, and measures its time.
 *
 * Quit on the XMB ends the program at any time.
 */
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/cell_fs.h>
#include <cell/sysutil.h>
#include <sys/process.h>
#include <sys/sys_time.h>

#include "check.h"
#include "mixer.h"
#include "scene.h"
#include "snd3_audio_out.h"
#include "worker.h"

SYS_PROCESS_PARAM(1001, 0x10000);

#define MAX_FILE      (16u * 1024u * 1024u)
#define CHECK_BLOCKS  375u          /* 2 s of the scene */
#define QUIT_FADE     4u            /* blocks, 21 ms */

/* ---- the XMB ---------------------------------------------------------- */

static volatile int quit;

static void on_sysutil(uint64_t status, uint64_t param, void *user)
{
    (void)param; (void)user;
    if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
        quit = 1;
}

static int quit_seen(void)
{
    cellSysutilCheckCallback();
    return quit;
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
    /* The SPU fetches blocks of 16 bytes: the file has to begin on such a boundary. */
    if (cellFsFstat(fd, &st) == CELL_FS_SUCCEEDED && st.st_size > 0 && st.st_size <= MAX_FILE)
        data = memalign(128, (size_t)st.st_size);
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
    return data;
}

static const char *const names[SOUNDS] = { "pad", "pluck", "bass" };
static void     *files[SOUNDS];
static vag_sound sounds[SOUNDS];

static int load_sounds(const char *program)
{
    for (int i = 0; i < SOUNDS; i++) {
        char name[32];
        size_t size = 0;
        snprintf(name, sizeof(name), "%s.vag", names[i]);
        files[i] = load(program, name, &size);
        const char *why = files[i] ? vag_open(&sounds[i], files[i], size) : "cannot be read";
        if (why) {
            printf("  %s: %s\n", name, why);
            return 0;
        }
        printf("  %s: %u blocks, %u Hz%s\n", name, (unsigned)sounds[i].count, (unsigned)sounds[i].rate,
               sounds[i].looped ? ", with a loop" : "");
    }
    const int fast = scene_too_fast(sounds);
    if (fast >= 0) {
        printf("  %s.vag: %u Hz is too high, a voice of the scene would be more than twice as fast as the port\n",
               names[fast], (unsigned)sounds[fast].rate);
        return 0;
    }
    return 1;
}

/* ---- the checks ------------------------------------------------------- */

typedef struct results {
    uint32_t compared, scene;       /* samples equal to vagconv, blocks equal to the PPU */
    int      without;               /* a reference WAV is missing */
} results;

/* A check that Quit has stopped did not fail. */
static int failed(const char *what, const char *why)
{
    if (!why || why == check_stopped)
        return 0;
    printf("  %s: %s\n", what, why);
    return 1;
}

static int check(const char *program, uint32_t *number, results *r)
{
    for (int i = 0; i < SOUNDS && !quit; i++) {
        char name[32];
        size_t size = 0;
        snprintf(name, sizeof(name), "%s.wav", names[i]);
        void *wav = load(program, name, &size);
        if (!wav) {
            printf("  %s: not compared, it cannot be read\n", name);
            r->without = 1;
            continue;
        }
        const char *why = check_sound(number, &sounds[i], wav, size, &r->compared);
        free(wav);
        if (failed(name, why))
            return 0;
    }

    static const uint32_t voices[] = { 1, 16, 64 };
    const uint64_t ticks = sys_time_get_timebase_frequency();
    for (int i = 0; i < 3 && !quit; i++) {
        check_time t;
        const char *why = check_voices(number, sounds, voices[i], &t);
        if (!why && t.voices != voices[i])
            why = "not all voices were mixed";
        if (failed("times", why))
            return 0;
        if (why)
            break;
        printf("  %2u voices: %u us of 5333, %u of them waiting for DMA; most %u, at their start %u\n",
               (unsigned)voices[i], (unsigned)(t.average * 1000000ull / ticks), (unsigned)(t.dma * 1000000ull / ticks),
               (unsigned)(t.most * 1000000ull / ticks), (unsigned)(t.start * 1000000ull / ticks));
    }

    if (!quit) {
        const char *why = check_scene(number, sounds, CHECK_BLOCKS);
        if (failed("scene", why))
            return 0;
        if (!why)
            r->scene = CHECK_BLOCKS;
    }
    return 1;
}

/* ---- sound ------------------------------------------------------------ */

typedef struct player {
    scene    s;
    uint32_t sent, taken;           /* the last order sent, the last one taken back */
    uint32_t late;                  /* blocks that were not ready when the port wanted them */
    uint32_t voices;                /* the most in one block */
} player;

static int send_next(player *p)
{
    scene_next(&p->s, mixer_order(++p->sent));
    return mixer_send(p->sent);
}

/* Takes the oldest block and orders the next but one. */
static int render(float *l, float *r, void *ctx)
{
    player *p = ctx;
    mix_answer answer;
    int waited;
    const mix_out *out = mixer_take(p->taken + 1u, &answer, &waited);
    if (!out)
        return -1;
    p->taken++;
    memcpy(l, out->l, sizeof(out->l));
    memcpy(r, out->r, sizeof(out->r));
    p->late += waited != 0;
    if (answer.voices > p->voices)
        p->voices = answer.voices;
    return send_next(p);
}

static int play(player *p, uint32_t *resyncs)
{
    snd3_audio_out_t out;
    int rc = snd3_audio_out_open(&out);
    if (rc == 0)
        rc = send_next(p);
    if (rc == 0)
        rc = send_next(p);
    for (uint32_t block = 0; rc == 0 && block < SCENE_BLOCKS && !quit; block++) {
        rc = snd3_audio_out_play(&out, 1u, render, p);
        cellSysutilCheckCallback();
    }
    if (rc == 0 && quit) {
        /* The two orders under way were sent before the fade. */
        scene_fade(&p->s, QUIT_FADE);
        rc = snd3_audio_out_play(&out, WORKER_SLOTS + QUIT_FADE, render, p);
    }
    /* The SPU ends first; the port plays out what it has. */
    const int stopped = mixer_stop();
    const int closed = snd3_audio_out_close(&out);
    *resyncs = out.core.resyncs;
    return rc ? rc : stopped ? stopped : closed;
}

/* ---- the program ------------------------------------------------------ */

int main(int argc, char **argv)
{
    static player p;
    const char *program = argc > 0 ? argv[0] : NULL;
    results r = { 0, 0, 0 };
    uint32_t resyncs = 0;

    printf("hello-spu-vag: up to %u VAG voices on one SPU\n", (unsigned)MIX_VOICES);
    const int registered = cellSysutilRegisterCallback(0, on_sysutil, NULL) == 0;
    if (!registered)
        printf("  no XMB callback: Quit will not be seen\n");

    if (registered)
        check_stop = quit_seen;

    int ok = load_sounds(program) && mixer_start() == 0;
    if (ok) {
        ok = check(program, &p.sent, &r);
        p.taken = p.sent;
        scene_start(&p.s, sounds);
        if (ok && !quit_seen()) {
            printf("  playing\n");
            ok = play(&p, &resyncs) == 0;
        } else if (mixer_stop() != 0) {
            ok = 0;
        }
    }
    /* After a failure the SPU may still read the sounds: they stay. */
    if (ok)
        for (int i = 0; i < SOUNDS; i++)
            free(files[i]);
    if (registered)
        cellSysutilUnregisterCallback(0);

    printf("  voices=%u late=%u resync=%u\n", (unsigned)p.voices, (unsigned)p.late, (unsigned)resyncs);
    if (!ok || !registered || (!quit && (resyncs != 0 || p.voices != MIX_VOICES))) {
        printf("SPUVAG_FAIL\n");
        return 1;
    }
    if (quit)
        printf("SPUVAG_QUIT port closed\n");
    else if (r.without)
        printf("SPUVAG_DONE not compared\n");
    else
        printf("SPUVAG_OK compared=%u scene=%u\n", (unsigned)r.compared, (unsigned)r.scene);
    return 0;
}

/* hello-spu-vag-host.c - runs the real sources of samples/audio/hello-spu-vag
 * on the PC: spu/worker.c on the DMA mock, and mixer.c against small stand-ins
 * for the PS3 calls.
 *
 *     ppu NAME.txt OUT.raw          the case of hello-spu-vag-model.py, without the SPU
 *     spu NAME.txt OUT.raw [lost]   through mixer.c and worker.c; lost: no event arrives
 *     check PAD PLUCK BASS (.vag then .wav)    the checks of the sample itself
 *     song PAD PLUCK BASS           the whole scene, and a fade as Quit makes it
 *     dead                          an SPU that stops answering
 *     start                         every call of mixer_start fails once
 *     join                          an SPU that cannot be joined
 *     last                          an SPU that stops before the last order
 *     terminate                     a dead SPU that cannot be terminated
 *     step                          mix_step at its limits
 *     sample PROGRAM QUIT           main.c, with its files beside PROGRAM; Quit is
 *                                   pressed when order QUIT is sent, 0: never
 *
 * Two threads, but only one ever runs: the turn goes over at an empty mailbox,
 * in a wait for an event, and after every transfer that lands.  The PPU thus
 * looks at main memory in every state it can have, the same in each run.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "mixer.h"
#include "ps3_fakes.h"
#include "snd3_audio_out.h"
#include "scene.h"
#include "worker.h"

int worker_main(uint64_t, uint64_t, uint64_t, uint64_t);
int sample_main(int, char **);

#define REQUIRE(ok, ...) do { if (!(ok)) { printf("FAIL: " __VA_ARGS__); printf("\n"); exit(1); } } while (0)

/* ---- the turn --------------------------------------------------------- */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  changed = PTHREAD_COND_INITIALIZER;
static int turn;                    /* 0 PPU, 1 SPU */
static int exited, waiting;         /* the SPU program ended; it waits for an order */

static void give(int to)
{
    pthread_mutex_lock(&lock);
    turn = to;
    pthread_cond_broadcast(&changed);
    while (turn == to)
        pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
}

static void landed(void) { give(0); }

static uint64_t spu_argument;
static void *spu_thread(void *unused)
{
    pthread_mutex_lock(&lock);
    while (turn != 1)
        pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
    worker_main(spu_argument, 0, 0, 0);
    return unused;
}

/* ---- the PS3 ---------------------------------------------------------- */

static uint32_t mailbox[4], in_mailbox;
static sys_event_t events[16];
static uint32_t n_events, events_lost;
static uint64_t now_us = 1000;
static int lose_events, dead, fail_at, calls, fail_join, fail_terminate;
static uint32_t orders, quit_at;     /* orders sent; the one at which Quit is pressed */
static int queues, images, groups, threads, started, joined, terminated;
static pthread_t spu;

/* Call number fail_at fails. */
static int fails(void) { return ++calls == fail_at ? (int)0x80010001 : 0; }

int sys_spu_initialize(uint32_t spus, uint32_t raw) { REQUIRE(spus == 1 && raw == 0, "initialize"); return fails() ? (int)0x80010001 : EBUSY; }
int sys_event_queue_create(sys_event_queue_t *q, sys_event_queue_attr_t *attr, uint64_t key, int size)
{
    REQUIRE(attr->type == 1 && key == 0 && size >= 2 && size <= 16, "queue arguments");
    if (fails()) return (int)0x80010001;
    *q = 7; queues++; return 0;
}
int sys_event_queue_destroy(sys_event_queue_t q, int mode) { REQUIRE(q == 7 && mode == 0 && queues == 1, "queue destroyed"); queues--; return 0; }
int sys_spu_image_import(sys_spu_image_t *image, const void *elf, uint32_t type)
{
    REQUIRE(elf && type == SYS_SPU_IMAGE_DIRECT, "image arguments");
    if (fails()) return (int)0x80010001;
    image->type = 9; images++; return 0;
}
int sys_spu_image_close(sys_spu_image_t *image) { REQUIRE(image->type == 9 && images == 1 && groups == 0, "image closed"); images--; return 0; }
int sys_spu_thread_group_create(sys_spu_thread_group_t *g, uint32_t n, uint32_t prio, sys_spu_thread_group_attribute_t *a)
{
    REQUIRE(n == 1 && prio >= 16 && prio <= 255 && a->nsize == strlen(a->name) + 1, "group arguments");
    if (fails()) return (int)0x80010001;
    *g = 3; groups++; return 0;
}
int sys_spu_thread_initialize(sys_spu_thread_t *t, sys_spu_thread_group_t g, uint32_t n, sys_spu_image_t *image,
                              sys_spu_thread_attribute_t *attr, sys_spu_thread_argument_t *arg)
{
    REQUIRE(g == 3 && n == 0 && image->type == 9 && attr->nsize == strlen(attr->name) + 1, "thread arguments");
    if (fails()) return (int)0x80010001;
    spu_argument = arg->arg1; threads++; *t = 5; return 0;
}
int sys_spu_thread_connect_event(sys_spu_thread_t t, sys_event_queue_t q, uint32_t type, uint8_t port)
{
    REQUIRE(t == 5 && q == 7 && type == SYS_SPU_THREAD_EVENT_USER && port == WORKER_EVENT_PORT, "event port");
    return fails();
}
int sys_spu_thread_group_start(sys_spu_thread_group_t g)
{
    REQUIRE(g == 3 && threads == 1, "start");
    if (fails()) return (int)0x80010001;
    started = 1;
    mfc_mock_on_landed = landed;
    REQUIRE(pthread_create(&spu, NULL, spu_thread, NULL) == 0, "no thread");
    return 0;
}
int sys_spu_thread_write_spu_mb(sys_spu_thread_t t, uint32_t value)
{
    REQUIRE(t == 5 && started && !joined, "mailbox of an SPU that does not run");
    REQUIRE(in_mailbox < 4, "the mailbox overflows");
    mailbox[in_mailbox++] = value;
    orders += value != WORKER_END;
    return 0;
}
int sys_event_queue_receive(sys_event_queue_t q, sys_event_t *event, uint64_t timeout)
{
    REQUIRE(q == 7 && queues == 1 && timeout > 0, "receive");
    if (n_events == 0 && !dead && !exited)
        give(1);
    if (n_events) {
        *event = events[0];
        memmove(events, events + 1, --n_events * sizeof(events[0]));
        return 0;
    }
    now_us += dead || exited || waiting ? timeout : 1;
    return ETIMEDOUT;
}
int sys_spu_thread_group_terminate(sys_spu_thread_group_t g, int value) { (void)value; REQUIRE(g == 3 && started, "terminate"); if (fail_terminate) return (int)0x80010005; terminated = 1; return 0; }
int sys_spu_thread_group_join(sys_spu_thread_group_t g, int *cause, int *status)
{
    REQUIRE(g == 3 && started && !joined, "join");
    REQUIRE(!dead || terminated, "the join waits for ever: the SPU is dead");
    if (fail_join) return (int)0x80010005;
    while (!exited && !terminated) {
        REQUIRE(!(waiting && in_mailbox == 0), "the join waits for ever: the SPU was not told to end");
        give(1);
    }
    joined = 1;
    *cause = terminated ? 4 : SYS_SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT;
    *status = 0;
    return 0;
}
int sys_spu_thread_group_destroy(sys_spu_thread_group_t g) { REQUIRE(g == 3 && groups == 1 && (!started || joined), "group destroyed"); groups--; return 0; }
uint64_t sys_time_get_system_time(void) { return now_us; }
uint64_t sys_time_get_timebase_frequency(void) { return 79800000; }

uint32_t mfc_mock_in_mbox(void)
{
    while (in_mailbox == 0) {
        waiting = 1;
        give(0);
    }
    waiting = 0;
    const uint32_t value = mailbox[0];
    memmove(mailbox, mailbox + 1, --in_mailbox * sizeof(mailbox[0]));
    return value;
}

int sys_spu_thread_throw_event(uint8_t port, uint32_t data0, uint32_t data1)
{
    const mix_answer *answer = (const mix_answer *)(const void *)MIX_POINTER(((const mix_order *)(const void *)
                                   MIX_POINTER(spu_argument + data0 % WORKER_SLOTS * sizeof(mix_order)))->answer);
    (void)data1;
    REQUIRE(port == WORKER_EVENT_PORT, "event port %u", port);
    REQUIRE(answer->number == data0, "the event of order %u came before its answer", data0);
    if (lose_events)
        events_lost++;
    else if (n_events < 16)
        events[n_events++] = (sys_event_t){ .data_2 = data0 };
    return 0;
}

_Noreturn void sys_spu_thread_exit(int status)
{
    REQUIRE(status == 0, "exit status %d", status);
    REQUIRE(mfc_mock_unwaited == 0, "the SPU program ended with transfers under way (tags %08x)", mfc_mock_unwaited);
    pthread_mutex_lock(&lock);
    exited = 1;
    turn = 0;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    pthread_exit(NULL);
}

static void all_released(void)
{
    REQUIRE(queues == 0 && images == 0 && groups == 0, "left behind: %d queues, %d images, %d groups", queues, images, groups);
}

/* ---- files ------------------------------------------------------------ */

static uint8_t *read_whole(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    REQUIRE(f, "cannot read %s", path);
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    uint8_t *data = malloc(*size);
    REQUIRE(data && fread(data, 1, *size, f) == *size, "cannot read %s", path);
    fclose(f);
    return data;
}

static void open_sound(vag_sound *s, const char *path)
{
    static uint32_t used = 0x100000;
    size_t size;
    uint8_t *data = read_whole(path, &size);
    REQUIRE(used + size <= MFC_MOCK_MEMORY, "the sounds do not fit");
    memcpy(mfc_mock_memory + used, data, size);
    const char *why = vag_open(s, mfc_mock_memory + used, size);
    REQUIRE(!why, "%s: %s", path, why);
    used += ((uint32_t)size + 127u) & ~127u;
    free(data);
}

/* ---- the cases of the model ------------------------------------------- */

#define MAX_BLOCKS 64u
static struct { mix_voice_order voice[MIX_VOICES]; int32_t from, to; } plan[MAX_BLOCKS];

static uint32_t read_case(const char *path)
{
    static vag_sound sound[8];
    char line[256], file[128], where[512];
    uint32_t blocks = 0, serial = 0, b, v, n, step;
    int l, r;
    const char *slash = strrchr(path, '/');
    FILE *f = fopen(path, "r");
    REQUIRE(f, "cannot read %s", path);
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "blocks %u", &blocks) == 1) {
            REQUIRE(blocks <= MAX_BLOCKS, "too many blocks");
            for (b = 0; b < blocks; b++)
                plan[b].from = plan[b].to = MIX_FULL;
        } else if (sscanf(line, "sound %u %127s", &n, file) == 2) {
            snprintf(where, sizeof(where), "%.*s%s", slash ? (int)(slash + 1 - path) : 0, path, file);
            REQUIRE(n < 8, "sound %u", n);
            open_sound(&sound[n], where);
        } else if (sscanf(line, "master %u %d %d", &b, &l, &r) == 3) {
            plan[b].from = l;
            plan[b].to = r;
        } else if (sscanf(line, "voice %u %u %u %u %d %d", &b, &v, &n, &step, &l, &r) == 6) {
            const mix_voice_order o = { MIX_EA(sound[n].blocks), sound[n].count, sound[n].loop_start, step,
                                        (int16_t)l, (int16_t)r, sound[n].looped != 0, ++serial };
            for (; b < blocks; b++)
                plan[b].voice[v] = o;
        } else if (sscanf(line, "gain %u %u %d %d", &b, &v, &l, &r) == 4) {
            for (; b < blocks; b++) {
                plan[b].voice[v].left = (int16_t)l;
                plan[b].voice[v].right = (int16_t)r;
            }
        } else if (sscanf(line, "off %u %u", &b, &v) == 2) {
            for (; b < blocks; b++)
                plan[b].voice[v].serial = 0;
        } else {
            REQUIRE(0, "line %s", line);
        }
    }
    fclose(f);
    return blocks;
}

static void fill(mix_order *o, uint32_t block)
{
    memcpy(o->voice, plan[block].voice, sizeof(o->voice));
    o->master_from = plan[block].from;
    o->master_to = plan[block].to;
}

static int run_case(int on_spu, const char *path, const char *to)
{
    static mix_out out;
    static mix_state state;
    static mix_order order;
    mix_answer answer;
    int waited;
    const uint32_t blocks = read_case(path);
    FILE *f = fopen(to, "wb");
    REQUIRE(f, "cannot write %s", to);
    if (on_spu)
        REQUIRE(mixer_start() == 0, "start");
    /* Order n is block n - 1; two are under way, as in the sample. */
    for (uint32_t block = 0; block < blocks; block++) {
        if (on_spu) {
            for (uint32_t n = block ? block + 2 : 1; n <= block + 2 && n <= blocks; n++) {
                fill(mixer_order(n), n - 1);
                REQUIRE(mixer_send(n) == 0, "send");
            }
            const mix_out *got = mixer_take(block + 1, &answer, &waited);
            REQUIRE(got, "no answer to order %u", block + 1);
            out = *got;
        } else {
            fill(&order, block);
            mix_block(&state, &order, &mix_from_memory, &out);
        }
        fwrite(&out, sizeof(out), 1, f);
    }
    fclose(f);
    if (on_spu) {
        REQUIRE(mixer_stop() == 0, "stop");
        REQUIRE(exited && joined && !terminated, "the SPU program did not end by itself");
        REQUIRE(!lose_events || events_lost == blocks, "%u events lost", events_lost);
        all_released();
    }
    printf("OK %u blocks\n", blocks);
    return 0;
}

/* ---- the sample ------------------------------------------------------- */

static int run_check(char **vag, char **wav)
{
    static vag_sound sound[SOUNDS];
    uint32_t number = 0, compared = 0, want = 0;
    check_time t;
    for (int i = 0; i < SOUNDS; i++) {
        open_sound(&sound[i], vag[i]);
        want += sound[i].count * VAG_BLOCK_SAMPLES;
    }
    REQUIRE(mixer_start() == 0, "start");
    for (int i = 0; i < SOUNDS; i++) {
        size_t size;
        uint8_t *data = read_whole(wav[i], &size);
        const char *why = check_sound(&number, &sound[i], data, size, &compared);
        REQUIRE(!why, "%s: %s after %u samples", wav[i], why, compared);
        /* The last sample counts too. */
        uint32_t ignored = 0;
        data[size - 1] ^= 1;
        why = check_sound(&number, &sound[i], data, size, &ignored);
        REQUIRE(why && strstr(why, "differs"), "%s: a wrong last sample was not seen", wav[i]);
        /* The check stopped with its voice on: silence, as after a good one. */
        mix_answer answer;
        int waited;
        memset(mixer_order(++number)->voice, 0, sizeof(mixer_order(number)->voice));
        REQUIRE(mixer_send(number) == 0 && mixer_take(number, &answer, &waited), "silence");
        free(data);
    }
    REQUIRE(compared == want, "%u samples compared, not %u", compared, want);
    for (uint32_t voices = 1; voices <= MIX_VOICES; voices *= 4) {
        const char *why = check_voices(&number, sound, voices, &t);
        REQUIRE(!why && t.voices == voices, "%u voices: %s, %u mixed", voices, why ? why : "-", t.voices);
        REQUIRE(t.average >= t.dma && t.most >= t.average && t.start > t.average, "times of %u voices", voices);
    }
    const char *why = check_scene(&number, sound, 40);
    REQUIRE(!why, "scene: %s", why);
    REQUIRE(mixer_stop() == 0, "stop");
    all_released();
    printf("OK compared=%u\n", compared);
    return 0;
}

/* One run of the scene; Quit in block `quit`.  Returns the last block with sound. */
static uint32_t run_song(const vag_sound *sound, uint32_t quit, uint32_t blocks, uint32_t *most, float *peak,
                         uint32_t *first_most)
{
    static scene s;
    static mix_state state;
    static mix_order order;
    static mix_out out;
    uint32_t last = 0;
    memset(&state, 0, sizeof(state));
    scene_start(&s, sound);
    *most = 0;
    *peak = 0;
    for (uint32_t block = 0; block < blocks; block++) {
        if (block == quit)
            scene_fade(&s, 4);
        scene_next(&s, &order);
        for (uint32_t v = 0; v < MIX_VOICES; v++)
            REQUIRE(!order.voice[v].serial || (order.voice[v].step > 0 && order.voice[v].step <= MIX_MAX_STEP),
                    "block %u, voice %u: step %u", block, v, order.voice[v].step);
        const uint32_t voices = mix_block(&state, &order, &mix_from_memory, &out);
        if (block < 2 * SCENE_CHORD)
            REQUIRE(voices <= 1, "block %u: %u voices in the part for one", block, voices);
        if (block >= SCENE_FULL && block < SCENE_BLOCKS)
            REQUIRE(voices == MIX_VOICES, "block %u: %u voices in the part for 64", block, voices);
        if (voices > *most) {
            *most = voices;
            *first_most = block;
        }
        for (uint32_t i = 0; i < 2 * MIX_FRAMES; i++) {
            const float a = i < MIX_FRAMES ? out.l[i] : out.r[i - MIX_FRAMES];
            const float loud = a < 0 ? -a : a;
            if (loud > *peak)
                *peak = loud;
            if (loud > 0)
                last = block;
        }
    }
    return last;
}

static int song(char **vag)
{
    static vag_sound sound[SOUNDS];
    uint32_t most, full = 0;
    float peak;
    for (int i = 0; i < SOUNDS; i++)
        open_sound(&sound[i], vag[i]);
    const uint32_t last = run_song(sound, SCENE_BLOCKS, SCENE_BLOCKS + 8, &most, &peak, &full);
    printf("song: %u blocks, last sound in %u, %u voices from block %u, peak %.3f\n", SCENE_BLOCKS, last, most, full,
           (double)peak);
    REQUIRE(last < SCENE_BLOCKS && last > SCENE_BLOCKS - SCENE_CHORD / 4, "the end is in the wrong place");
    REQUIRE(peak > 0.3f && peak < 0.95f, "too quiet, or cut off");
    /* Quit where it is loudest, and Quit while the end already fades. */
    const uint32_t at[2] = { SCENE_FULL + 100, SCENE_FADE + SCENE_CHORD / 2 };
    for (int i = 0; i < 2; i++) {
        const uint32_t silent = run_song(sound, at[i], at[i] + 40, &most, &peak, &full);
        REQUIRE(silent == at[i] + 3, "Quit in block %u: sound up to block %u", at[i], silent);
    }
    printf("OK Quit: silent 4 blocks after the fade begins\n");
    return 0;
}

/* ---- failures --------------------------------------------------------- */

static int run_dead(void)
{
    mix_answer answer;
    int waited;
    REQUIRE(mixer_start() == 0, "start");
    REQUIRE(mixer_send(1) == 0 && mixer_send(2) == 0, "send");
    REQUIRE(mixer_take(1, &answer, &waited), "the first answer");
    REQUIRE(mixer_take(2, &answer, &waited), "the second answer");
    dead = 1;
    REQUIRE(mixer_send(3) == 0, "send");
    const uint64_t from = now_us;
    REQUIRE(!mixer_take(3, &answer, &waited) && waited, "an answer of a dead SPU");
    REQUIRE(now_us - from >= 400000 && now_us - from <= 600000, "gave up after %u us", (unsigned)(now_us - from));
    REQUIRE(mixer_stop() != 0 && terminated && joined, "the dead SPU was not ended");
    all_released();
    printf("OK\n");
    return 0;
}

static int run_start(void)
{
    for (fail_at = 1; ; fail_at++) {
        calls = threads = 0;
        const int rc = mixer_start();
        if (rc == 0)
            break;
        REQUIRE(!started, "the SPU runs");
        all_released();
    }
    REQUIRE(fail_at == 8, "%d calls, not 7", fail_at - 1);
    REQUIRE(mixer_stop() == 0 && exited, "stop");
    all_released();
    printf("OK 7 failures\n");
    return 0;
}

static int run_join(void)
{
    REQUIRE(mixer_start() == 0, "start");
    fail_join = 1;
    REQUIRE(mixer_stop() != 0, "stop");
    REQUIRE(queues == 1 && images == 1 && groups == 1, "released under a running SPU");
    printf("OK\n");
    return 0;
}

/* The order nobody asks for any more: the end must not wait for it for ever. */
static int run_last(void)
{
    mix_answer answer;
    int waited;
    REQUIRE(mixer_start() == 0, "start");
    REQUIRE(mixer_send(1) == 0 && mixer_send(2) == 0 && mixer_take(1, &answer, &waited), "the first answer");
    dead = 1;
    const uint64_t from = now_us;
    REQUIRE(mixer_stop() != 0 && terminated && joined, "the dead SPU was not ended");
    REQUIRE(now_us - from >= 400000 && now_us - from <= 600000, "gave up after %u us", (unsigned)(now_us - from));
    all_released();
    printf("OK\n");
    return 0;
}

static int run_terminate(void)
{
    mix_answer answer;
    int waited;
    REQUIRE(mixer_start() == 0, "start");
    dead = fail_terminate = 1;
    REQUIRE(mixer_send(1) == 0 && !mixer_take(1, &answer, &waited), "an answer of a dead SPU");
    REQUIRE(mixer_stop() != 0, "stop");
    REQUIRE(queues == 1 && images == 1 && groups == 1, "released under a running SPU");
    printf("OK\n");
    return 0;
}

static int run_step(void)
{
    REQUIRE(mix_step(48000, MIX_ONE) == MIX_ONE && mix_step(24000, MIX_ONE) == MIX_ONE / 2, "step");
    REQUIRE(mix_step(96000, MIX_ONE) == MIX_MAX_STEP && mix_step(96001, MIX_ONE) == 0, "the highest step");
    /* 4294967297: in 32 bits it would be 1. */
    REQUIRE(mix_step(3145728001u, MIX_ONE) == 0, "a step beyond 32 bits");
    printf("OK\n");
    return 0;
}

/* ---- main.c ----------------------------------------------------------- */

static FILE *file;
static void (*callback)(uint64_t, uint64_t, void *);
static int port_open, port_opened;
static uint32_t played;

/* The files lie in the main memory of the mock. */
void *fake_memalign(size_t alignment, size_t size)
{
    static uint32_t used = 0x100000;
    REQUIRE(alignment == 128 && used + size <= MFC_MOCK_MEMORY, "memalign");
    void *at = mfc_mock_memory + used;
    used += ((uint32_t)size + 127u) & ~127u;
    return at;
}
void fake_free(void *at) { (void)at; }

int cellFsOpen(const char *path, int flags, int *fd, const void *arg, uint64_t size)
{
    (void)flags; (void)arg; (void)size;
    REQUIRE(!file, "a file is still open");
    file = fopen(path, "rb");
    *fd = 11;
    return file ? 0 : -1;
}
int cellFsFstat(int fd, CellFsStat *st)
{
    REQUIRE(fd == 11 && file, "fstat");
    fseek(file, 0, SEEK_END);
    st->st_size = (uint64_t)ftell(file);
    rewind(file);
    return 0;
}
/* In pieces, as a read may come. */
int cellFsRead(int fd, void *to, uint64_t size, uint64_t *got)
{
    REQUIRE(fd == 11 && file, "read");
    *got = fread(to, 1, size < 10000 ? (size_t)size : 10000, file);
    return 0;
}
int cellFsClose(int fd) { REQUIRE(fd == 11 && file, "close"); fclose(file); file = NULL; return 0; }

int cellSysutilRegisterCallback(int slot, void (*fn)(uint64_t, uint64_t, void *), void *user) { REQUIRE(slot == 0 && !user, "callback"); callback = fn; return 0; }
int cellSysutilUnregisterCallback(int slot) { REQUIRE(slot == 0 && callback, "callback"); callback = NULL; return 0; }
int cellSysutilCheckCallback(void)
{
    REQUIRE(callback, "no callback");
    if (quit_at && orders >= quit_at)
        callback(CELL_SYSUTIL_REQUEST_EXITGAME, 0, NULL);
    return 0;
}

int snd3_audio_out_open(snd3_audio_out_t *o) { o->core.resyncs = 0; port_open = port_opened = 1; return 0; }
int snd3_audio_out_play(snd3_audio_out_t *o, uint32_t ticks, snd3_ao_render_fn render, void *ctx)
{
    static float l[MIX_FRAMES], r[MIX_FRAMES];
    REQUIRE(port_open && o, "play");
    for (; ticks > 0; ticks--, played++) {
        const int rc = render(l, r, ctx);
        if (rc)
            return rc;
    }
    return 0;
}
int snd3_audio_out_close(snd3_audio_out_t *o) { REQUIRE(port_open && o, "close"); port_open = 0; return 0; }

static int run_sample(char *program, const char *quit)
{
    char *argv[2] = { program, NULL };
    quit_at = (uint32_t)atoi(quit);
    const int rc = sample_main(1, argv);
    REQUIRE(!callback && !port_open && !file, "the sample leaves something open");
    REQUIRE(!started || (exited && joined && !terminated), "the SPU program did not end by itself");
    all_released();
    printf("rc=%d orders=%u after-quit=%u port=%d played=%u\n", rc, orders, quit_at ? orders - quit_at : 0, port_opened,
           played);
    return 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc >= 4 && strcmp(argv[1], "ppu") == 0)
        return run_case(0, argv[2], argv[3]);
    if (argc >= 4 && strcmp(argv[1], "spu") == 0) {
        lose_events = argc == 5;
        return run_case(1, argv[2], argv[3]);
    }
    if (argc == 8 && strcmp(argv[1], "check") == 0)
        return run_check(argv + 2, argv + 5);
    if (argc == 5 && strcmp(argv[1], "song") == 0)
        return song(argv + 2);
    if (argc == 2 && strcmp(argv[1], "dead") == 0)
        return run_dead();
    if (argc == 2 && strcmp(argv[1], "start") == 0)
        return run_start();
    if (argc == 2 && strcmp(argv[1], "join") == 0)
        return run_join();
    if (argc == 2 && strcmp(argv[1], "last") == 0)
        return run_last();
    if (argc == 2 && strcmp(argv[1], "terminate") == 0)
        return run_terminate();
    if (argc == 2 && strcmp(argv[1], "step") == 0)
        return run_step();
    if (argc == 4 && strcmp(argv[1], "sample") == 0)
        return run_sample(argv[2], argv[3]);
    printf("FAIL: usage\n");
    return 2;
}

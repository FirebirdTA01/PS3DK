/* hello-edge-post - glow around bright lights, made by SPUs (libedgepost).
 *
 * Six stages: the bright parts of a picture of 1280x720 at half the size, blurred
 * twice across and down, then added to the picture.  The library cuts the pictures
 * in tiles, moves them through local store and starts each stage when the one
 * before is complete.
 *
 * The first part is a test: one SPU and then four must give the same picture as
 * plain code on the PPU, to the edges, and each tile must be worked on once.  Then
 * the picture is on the screen for some seconds, without glow on the left.
 *
 * Expected: the times and "hello-edge-post: PASS", then lamps at night; those to
 * the right of the white line glow. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/gcm.h>
#include <cell/sysutil.h>
#include <edge/post/edgepost_ppu.h>
#include <sys/process.h>
#include <sys/spu_image.h>
#include <sys/spu_initialize.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>
#include <sys/sys_time.h>
#include <sys/timer.h>
#include <sysutil/video.h>

#include "../../../gcm/common/gcm_host_buffer.h"
#include "glow.h"
#include "spu_glow_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

enum { HOST = 1 << 20, COMMANDS = 64 << 10, SECONDS = 8, STAGES = 6, HALF_W = WIDTH / 2, HALF_H = HEIGHT / 2, LABEL = 0x600d };

static EdgePostWorkload workload __attribute__((aligned(128)));
static EdgePostProcessStage stages[STAGES];
static Glow glow = { { 0.28f, 0.22f, 0.10f, 0.04f }, 1.2f, 0.45f, 3.0f, 255 };
static Report reports[SPUS];
static volatile uint32_t label __attribute__((aligned(16)));
static uint32_t *scene, *half[2], *result;          // a, r, g, b
static volatile bool leave;

static uint32_t *picture(int width, int height)
{
    return static_cast<uint32_t *>(memalign(128, size_t(width) * height * 4));
}

static void draw_scene()
{
    static const struct { float x, y, radius; uint32_t color; } lamps[] = {
        { 160, 200, 26, 0xfffff0c0 }, { 420, 330, 14, 0xffff9040 }, { 560, 130, 8, 0xffa0d0ff }, { 300, 560, 18, 0xff60ff90 },
        { 800, 200, 26, 0xfffff0c0 }, { 1060, 330, 14, 0xffff9040 }, { 1200, 130, 8, 0xffa0d0ff }, { 940, 560, 18, 0xff60ff90 },
        { 0, 440, 20, 0xffff60a0 }, { 1280, 500, 20, 0xffff60a0 }, { 720, 720, 22, 0xff80a0ff }, { 1100, 0, 16, 0xffffffff },
    };
    for (int y = 0; y < HEIGHT; ++y)
        for (int x = 0; x < WIDTH; ++x) {
            const uint32_t sky = 16 + 40 * (HEIGHT - y) / HEIGHT, bricks = (x / 32 + y / 16) % 2 ? 12 : 0;
            scene[y * WIDTH + x] = 0xff000000u | bricks << 16 | (bricks + sky / 3) << 8 | (bricks + sky);
        }
    for (const auto &l : lamps)
        for (int y = 0; y < HEIGHT; ++y)
            for (int x = 0; x < WIDTH; ++x)
                if ((x - l.x) * (x - l.x) + (y - l.y) * (y - l.y) < l.radius * l.radius) scene[y * WIDTH + x] = l.color;
}

// ---- The stages -------------------------------------------------------------------

static void make_stages()
{
    const EdgePostImage small_out[2] = { EdgePostImage(kEdgePostOutputTile, half[0], HALF_W, HALF_H, 4), EdgePostImage(kEdgePostOutputTile, half[1], HALF_W, HALF_H, 4) };
    const auto set = [](int i, Effect effect, const EdgePostImage *images, uint32_t count) {
        edgePostSetupStage(&stages[i], images, count, 0, 0, 0, &glow, sizeof glow, 0, 0, HEAP);
        stages[i].user0 = effect;
    };

    const EdgePostImage bright[] = { small_out[0], EdgePostImage(kEdgePostInputTile, scene, WIDTH, HEIGHT, 4) };
    set(0, BRIGHT, bright, 2);
    // The filter reads three pixels or rows around; a border is whole quadwords.
    const EdgePostImage across[] = { small_out[1], EdgePostImage(kEdgePostInputTile, half[0], HALF_W, HALF_H, 4, 4, 0) };
    const EdgePostImage down[] = { small_out[0], EdgePostImage(kEdgePostInputTile, half[1], HALF_W, HALF_H, 4, 0, 3) };
    for (int i = 1; i < 5; i += 2) {
        set(i, ACROSS, across, 2);
        set(i + 1, DOWN, down, 2);
    }
    // Cut like the others, the last one has two rows of a tile.
    const EdgePostImage add[] = { EdgePostImage(kEdgePostOutputTile, result, WIDTH, HEIGHT, 4), EdgePostImage(kEdgePostInputTile, scene, WIDTH, HEIGHT, 4),
                                  EdgePostImage(kEdgePostInputTile, half[0], HALF_W, HALF_H, 4, 4, 1), EdgePostImage(WIDTH, 16, 4) };
    static const uint32_t sizes[] = { 80, 90 };
    edgePostSetupStage(&stages[5], add, 4, 0, 0, 0, &glow, sizeof glow, sizes, 1, HEAP);
    stages[5].user0 = ADD;
    // For the RSX this would be a label that its commands wait for.
    stages[5].flags = EDGE_POST_WRITE_RSX_LABEL;
    stages[5].rsxLabelAddress = uint32_t(uintptr_t(&label));
    stages[5].rsxLabelValue = LABEL;
}

static int run(int spus, float *milliseconds)
{
    sys_spu_image_t image;
    sys_spu_thread_group_t group;
    int rc = sys_spu_image_import(&image, spu_glow_bin, SYS_SPU_IMAGE_PROTECT);
    if (rc != CELL_OK)
        return rc;
    sys_spu_thread_group_attribute_t ga = {};
    ga.nsize = 5;
    ga.name = "glow";
    rc = sys_spu_thread_group_create(&group, spus, 100, &ga);
    for (int i = 0; i < spus && rc == CELL_OK; ++i) {
        sys_spu_thread_t thread;
        sys_spu_thread_attribute_t ta = { .name = "glow", .nsize = 5, .option = SPU_THREAD_ATTR_NONE };
        sys_spu_thread_argument_t arg = { uint64_t(uintptr_t(&workload)), uint64_t(uintptr_t(&reports[i])), 0, 0 };
        rc = sys_spu_thread_initialize(&thread, group, i, &image, &ta, &arg);
    }
    if (rc == CELL_OK) {
        memset(reports, 0, sizeof reports);
        label = 0;
        edgePostInitializeWorkload(&workload, stages, STAGES);
        const uint64_t start = sys_time_get_system_time();
        rc = sys_spu_thread_group_start(group);
        if (rc == CELL_OK) {
            // A game would draw now, and look at the workload at the end of the frame.
            edgePostStallForWorkload(&workload);
            *milliseconds = float(sys_time_get_system_time() - start) / 1000;
            int cause, status;
            rc = sys_spu_thread_group_join(group, &cause, &status);
        }
        sys_spu_thread_group_destroy(group);
    }
    sys_spu_image_close(&image);
    return rc;
}

// ---- The same in plain code ---------------------------------------------------------

static uint32_t channel(uint32_t pixel, int shift) { return pixel >> shift & 255; }
static int inside(int i, int size) { return i < 0 ? 0 : i >= size ? size - 1 : i; }

static void plain_blur(uint32_t *out, const uint32_t *in, int dx, int dy)
{
    uint32_t weights[4];
    for (int i = 0; i < 4; ++i) weights[i] = uint32_t(glow.weights[i] * 32768 + 0.5f);
    for (int y = 0; y < HALF_H; ++y)
        for (int x = 0; x < HALF_W; ++x) {
            uint32_t sum[4] = {};
            for (int k = -3; k <= 3; ++k) {
                const uint32_t p = in[inside(y + k * dy, HALF_H) * HALF_W + inside(x + k * dx, HALF_W)];
                for (int c = 0; c < 4; ++c) sum[c] += weights[abs(k)] * channel(p, 8 * c);
            }
            uint32_t v = 0;
            for (int c = 0; c < 4; ++c) v |= ((sum[c] + 128) >> 15) << 8 * c;
            out[y * HALF_W + x] = v;
        }
}

static uint32_t *plain_glow()
{
    uint32_t *const a = picture(HALF_W, HALF_H), *const b = picture(HALF_W, HALF_H), *const all = picture(WIDTH, HEIGHT);
    for (int y = 0; y < HALF_H; ++y)
        for (int x = 0; x < HALF_W; ++x) {
            const uint32_t *const p = scene + 2 * y * WIDTH + 2 * x;
            float c[3];
            for (int i = 0; i < 3; ++i) {
                const int s = 16 - 8 * i;
                const uint32_t left = (channel(p[0], s) + channel(p[WIDTH], s) + 1) / 2, right = (channel(p[1], s) + channel(p[WIDTH + 1], s) + 1) / 2;
                c[i] = float((left + right + 1) / 2) / 255 * glow.exposure;
            }
            const float light = fmaxf(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2], glow.least);
            const float keep = fminf((light - glow.least) * glow.over, 1) / light;
            uint32_t v = 0;
            for (float i : c) v = v << 8 | uint32_t(fminf(i * keep, 1) * 255);
            a[y * HALF_W + x] = v;
        }
    for (int i = 0; i < 2; ++i) {
        plain_blur(b, a, 1, 0);
        plain_blur(a, b, 0, 1);
    }
    for (int y = 0; y < HEIGHT; ++y)
        for (int x = 0; x < WIDTH; ++x) {
            const int y0 = y / 2 * HALF_W, y1 = inside(y / 2 + (y & 1 ? 1 : -1), HALF_H) * HALF_W, x0 = x / 2, x1 = inside(x0 + (x & 1 ? 1 : -1), HALF_W);
            uint32_t v = 0;
            for (int s = 24; s >= 0; s -= 8) {
                const uint32_t g = (9 * channel(a[y0 + x0], s) + 3 * channel(a[y0 + x1], s) + 3 * channel(a[y1 + x0], s) + channel(a[y1 + x1], s)) / 16;
                const uint32_t sum = channel(scene[y * WIDTH + x], s) + (g * (glow.strength + 1) >> 8);
                v = v << 8 | (sum > 255 ? 255 : sum);
            }
            all[y * WIDTH + x] = v;
        }
    free(a);
    free(b);
    return all;
}

static bool test()
{
    const uint32_t *const want = plain_glow();
    uint32_t tiles = 0;
    for (const auto &s : stages) tiles += s.numTileX * s.numTileY;
    bool ok = true;
    for (int spus = 1; spus <= SPUS; spus += SPUS - 1) {
        float time = 0;
        memset(result, 0, WIDTH * HEIGHT * 4);
        const int rc = run(spus, &time);
        uint32_t done = 0, ended = 0, failed = 0;
        for (const auto &r : reports) {
            done += r.tiles;
            ended += r.ended;
            failed += r.failed;
        }
        int worst = 0, changed = 0;
        for (int i = 0; i < WIDTH * HEIGHT; ++i) {
            changed += result[i] != scene[i];
            for (int s = 0; s < 32; s += 8) {
                const int d = abs(int(channel(result[i], s)) - int(channel(want[i], s)));
                worst = d > worst ? d : worst;
            }
        }
        // The brightness is calculated with floats, so that one step is possible.
        const bool good = rc == CELL_OK && done == tiles && ended == 1 && !failed && label == LABEL && worst <= 1 && changed > 10000;
        printf("  %d SPU%s: %.2f ms, %u of %u tiles, ended %u, largest difference %d of 255: %s\n", spus, spus > 1 ? "s" : "", time,
               unsigned(done), unsigned(tiles), unsigned(ended), worst, good ? "ok" : "FAILED");
        if (rc != CELL_OK) printf("  SPU thread group: %#x\n", rc);
        ok = ok && good;
    }
    free(const_cast<uint32_t *>(want));
    return ok;
}

// ---- The screen -----------------------------------------------------------------

static void on_event(uint64_t status, uint64_t, void *)
{
    if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
        leave = true;
}

static bool show(CellGcmContextData *ctx)
{
    CellGcmConfig config;
    cellGcmGetConfiguration(&config);
    uint32_t offset;
    cellGcmAddressToOffset(config.localAddress, &offset);

    videoState state;
    videoResolution screen;
    videoConfiguration video = {};
    if (videoGetState(0, 0, &state) != 0 || videoGetResolution(state.displayMode.resolution, &screen) != 0)
        return false;
    const uint32_t pitch = cellGcmGetTiledPitchSize(screen.width * 4);
    video.resolution = state.displayMode.resolution;
    video.format = VIDEO_BUFFER_FORMAT_XRGB;
    video.pitch = pitch;
    if (videoConfigure(0, &video, nullptr, 0) != 0)
        return false;
    cellGcmSetFlipMode(CELL_GCM_DISPLAY_VSYNC);

    // The middle of the picture, or black around it.
    volatile uint32_t *const out = static_cast<volatile uint32_t *>(config.localAddress);
    const int left = (int(screen.width) - WIDTH) / 2, top = (int(screen.height) - HEIGHT) / 2;
    for (int y = 0; y < screen.height; ++y)
        for (int x = 0; x < screen.width; ++x) {
            const int px = x - left, py = y - top;
            uint32_t v = 0;
            if (px >= 0 && px < WIDTH && py >= 0 && py < HEIGHT)
                v = px == WIDTH / 2 ? 0xffffffffu : (px < WIDTH / 2 ? scene : result)[py * WIDTH + px];
            out[y * (pitch / 4) + x] = v;
        }
    cellGcmSetDisplayBuffer(0, offset, pitch, screen.width, screen.height);
    cellGcmResetFlipStatus();
    cellGcmSetFlip(ctx, 0);
    cellGcmFlush(ctx);
    for (int i = 0; i < SECONDS * 50 && !leave; ++i) {
        cellSysutilCheckCallback();
        sys_timer_usleep(20000);
    }
    cellGcmFinish(ctx, 1);
    return true;
}

int main()
{
    printf("hello-edge-post: glow on SPUs\n");
    scene = picture(WIDTH, HEIGHT);
    result = picture(WIDTH, HEIGHT);
    half[0] = picture(HALF_W, HALF_H);
    half[1] = picture(HALF_W, HALF_H);
    const int rc = sys_spu_initialize(6, 0);
    if (!scene || !result || !half[0] || !half[1] || (rc != CELL_OK && rc != int(EBUSY))) {
        printf("  memory or SPUs: %#x\nhello-edge-post: FAIL\n", rc);
        return 1;
    }
    draw_scene();
    make_stages();
    const bool ok = test();
    printf("hello-edge-post: %s\n", ok ? "PASS" : "FAIL");

    bool shown = false;
    sys_addr_t host;
    if (ok && gcm_host_buffer_alloc(HOST, &host) == CELL_OK && cellGcmInit(COMMANDS, HOST, reinterpret_cast<void *>(uintptr_t(host))) == 0) {
        cellSysutilRegisterCallback(0, on_event, nullptr);
        shown = show(gCellGcmCurrentContext);
    }
    printf("hello-edge-post: %s\n", shown ? "done" : "the picture was not shown");
    return shown ? 0 : 1;
}

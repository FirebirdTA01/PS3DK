/* hello-edge-mlaa - smooth outlines by SPURS tasks (libedgepost).
 *
 * Morphological antialiasing looks for the steps in the outlines of a finished
 * picture and mixes the pixels beside them as if the outline were a straight line.
 * Tasks on SPURS do it, one or more for a picture; the PPU only starts them.
 *
 * The first part is a test: the tasks must give exactly the same picture as plain
 * code on the PPU, with one and four tasks, in place, and in each mode.  Then a
 * part of the picture is on the screen for some seconds: on the left as it was, on
 * the right smoothed.
 *
 * Expected: a line for each case, "hello-edge-mlaa: PASS", and lines and circles
 * with steps on the left, without on the right. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/gcm.h>
#include <cell/spurs.h>
#include <cell/sysutil.h>
#include <edge/post/edgepost_mlaa_handler_ppu.h>
#include <sys/process.h>
#include <sys/spu_initialize.h>
#include <sys/sys_time.h>
#include <sys/timer.h>
#include <sysutil/video.h>

#include "../../../gcm/common/gcm_host_buffer.h"

SYS_PROCESS_PARAM(1001, 0x10000);

enum { HOST = 1 << 20, COMMANDS = 64 << 10, SECONDS = 8, WIDTH = 1280, HEIGHT = 720, TASKS = 4, LABEL = 100, BASE = 10, SCALE = 0x59 };

static volatile bool leave;

static uint32_t *picture(int width, int height)
{
    return static_cast<uint32_t *>(memalign(128, size_t(width) * height * 4));
}

// Lines of many slopes, circles, and some noise in a corner.
static void draw_scene(uint32_t *out, int width, int height)
{
    uint32_t random = 1;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float dx = x - width * 0.5f, dy = y - height * 0.5f, radius = sqrtf(dx * dx + dy * dy);
            uint32_t c = 0xff182030;
            if (int(atan2f(dy, dx) * 12 / 3.14159265f + 12) % 2) c = 0xffe0e8f0;
            if (radius < 90) c = 0xffff8020;
            if (radius < 60) c = 0xff2060c0;
            if (radius > 300 && radius < 304) c = 0xff40c040;
            random = random * 1664525 + 1013904223;
            if (x < 100 && y > height - 100) c = random >> 30 ? random : 0x80ffffff;
            out[y * width + x] = c;
        }
}

// ---- The same in plain code ---------------------------------------------------------

struct Case {
    const char *name;
    int width, height, tasks, work;
    uint32_t base, scale, mode;
    bool in_place;
};

static int channel(uint32_t pixel, int shift) { return pixel >> shift & 255; }

static int threshold(const Case &c, uint32_t pixel)
{
    int top = 0;
    for (int s = 0; s < 24; s += 8) top = channel(pixel, s) > top ? channel(pixel, s) : top;
    top = top * c.scale >> 8;
    return top > int(c.base) ? top : c.base;
}

static bool edge(const Case &c, uint32_t a, uint32_t b)
{
    const int ta = threshold(c, a), tb = threshold(c, b), limit = ta < tb ? ta : tb;
    for (int s = 0; s < 24; s += 8)
        if (abs(channel(a, s) - channel(b, s)) > limit) return true;
    return false;
}

static uint32_t mix(uint32_t pixel, uint32_t other, int weight)
{
    uint32_t v = pixel & 0xff000000;
    for (int s = 0; s < 24; s += 8) v |= uint32_t((channel(pixel, s) * 65536 + 32768 + (channel(other, s) - channel(pixel, s)) * weight) >> 16) << s;
    return v;
}

// The steps at the edges between lines of N pixels; STEP from pixel to pixel, LINE
// from line to line.
static void plain_pass(const Case &c, uint32_t *out, const uint32_t *in, int n, int step, int lines, int line)
{
    for (int y = 0; y + 1 < lines; ++y) {
        const uint32_t *const a = in + y * line, *const b = a + line;
        for (int x = 0; x < n; ++x) {
            if (!edge(c, a[x * step], b[x * step])) continue;
            const int start = x;
            while (x < n && edge(c, a[x * step], b[x * step])) ++x;
            int length = x - start;
            if (length == 1 && c.mode & EDGE_POST_MLAA_MODE_LOW_QUALITY) continue;
            // How the outline goes on at both ends: up, down, or neither.
            bool ups[2], steps[2];
            for (int side = 0; side < 2; ++side) {
                const int at = side ? x - 1 : start - 1;
                const bool inside = at >= 0 && at + 1 < n;
                ups[side] = inside && edge(c, a[at * step], a[(at + 1) * step]);
                steps[side] = inside && ups[side] != edge(c, b[at * step], b[(at + 1) * step]);
            }
            if (steps[0] != steps[1] && length > 16) length = 16;
            const int one = int(65536.0f / length + 0.5f);
            for (int side = 0; side < 2; ++side) {
                if (!steps[side]) continue;
                const bool up = ups[side];
                uint32_t *const to = out + (y + !up) * line;
                const uint32_t *const from = up ? b : a;
                for (int i = 0; i < (length + 1) / 2; ++i) {
                    const int p = (side ? x - 1 - i : start + i) * step;
                    to[p] = mix(to[p], from[p], i == length / 2 ? one / 8 : 32768 - one / 2 - i * one);
                }
            }
        }
    }
}

static void plain(const Case &c, uint32_t *out, uint32_t *between, const uint32_t *in)
{
    const int w = c.width, h = c.height;
    memcpy(out, in, w * h * 4);
    if (c.mode & EDGE_POST_MLAA_MODE_SHOW_EDGES) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const uint32_t *const p = in + y * w + x;
                const uint32_t mark = (y + 1 < h && edge(c, p[0], p[w]) ? 0xff0000 : 0) | (x + 1 < w && edge(c, p[0], p[1]) ? 0xff00 : 0);
                out[y * w + x] = 0xff000000 | (mark ? mark : p[0]);
            }
    } else if (c.mode & EDGE_POST_MLAA_MODE_ENABLED) {
        memcpy(between, in, w * h * 4);
        plain_pass(c, between, in, h, w, w, 1);
        memcpy(out, between, w * h * 4);
        plain_pass(c, out, between, w, 1, h, w);
    }
}

// ---- The tasks --------------------------------------------------------------------

static const Case cases[] = {
    { "one task", WIDTH, HEIGHT, 1, 1, BASE, SCALE, EDGE_POST_MLAA_MODE_ENABLED, false },
    { "four tasks, in place", WIDTH, HEIGHT, TASKS, TASKS, BASE, SCALE, EDGE_POST_MLAA_MODE_ENABLED, true },
    { "three of four tasks", WIDTH, HEIGHT, TASKS, 3, BASE, SCALE, EDGE_POST_MLAA_MODE_ENABLED, false },
    { "one threshold, blocks of 64", 704, 500, TASKS, TASKS, 32, 0, EDGE_POST_MLAA_MODE_ENABLED | EDGE_POST_MLAA_MODE_TRANSPOSE_64, true },
    { "low quality, one SPU turns", WIDTH, HEIGHT, TASKS, TASKS, BASE, SCALE,
      EDGE_POST_MLAA_MODE_ENABLED | EDGE_POST_MLAA_MODE_LOW_QUALITY | EDGE_POST_MLAA_MODE_SINGLE_SPU_TRANSPOSE, false },
    { "the edges", WIDTH, HEIGHT, TASKS, TASKS, BASE, SCALE, EDGE_POST_MLAA_MODE_ENABLED | EDGE_POST_MLAA_MODE_SHOW_EDGES, false },
    { "only a copy", WIDTH, HEIGHT, TASKS, TASKS, BASE, SCALE, 0, false },
    { "1920x1080", 1920, 1080, TASKS, TASKS, BASE, SCALE, EDGE_POST_MLAA_MODE_ENABLED, true },
};

static bool run(cell::Spurs::Spurs2 *spurs, const Case &c, uint32_t value, uint32_t *shown_in, uint32_t *shown_out)
{
    // The target has whole blocks of rows; after it and after the source, guards.
    enum { GUARD = 4096 };
    const size_t pixels = size_t(c.width) * c.height, padded = size_t(c.width) * ((c.height + 127) & ~127);
    uint32_t *const in = picture(c.width, c.height), *const want = picture(c.width, c.height), *const spare = picture(c.width, c.height);
    uint32_t *const out = picture(int(padded + GUARD), 1);
    const size_t size = EDGE_POST_MLAA_HANDLER_SPU_BUFFER_SIZE(c.tasks);
    void *const memory = memalign(EDGE_POST_MLAA_HANDLER_BUFFER_ALIGN, size);
    if (!in || !want || !spare || !out || !memory) {
        printf("  %s: no memory\n", c.name);
        return false;
    }
    draw_scene(in, c.width, c.height);
    plain(c, want, spare, in);
    for (size_t i = 0; i < padded + GUARD; ++i) out[i] = 0xa5a5a5a5;
    if (c.in_place) memcpy(out, in, pixels * 4);

    static const uint8_t priorities[8] = { 1, 1, 1, 1, 0, 0, 0, 0 };
    static EdgePostMlaaContext context;
    volatile uint32_t *const label = cellGcmGetLabelAddress(LABEL);
    int rc = edgePostMlaaInitializeContext(&context, c.tasks, spurs, priorities, LABEL, memory, size);
    float time = 0;
    bool same = true, signaled = true;
    // More than once: the tasks sleep between two pictures.
    for (int i = 0; i < 3 && rc == CELL_OK; ++i) {
        if (i && c.in_place) memcpy(out, in, pixels * 4);
        *label = 0;
        edgePostMlaaSetNumProcessingTasks(&context, c.work);
        edgePostMlaaPrepareWithRelativeThreshold(&context, c.in_place ? out : in, out, c.width, c.height, c.width * 4, c.base, c.scale, c.mode, value);
        const uint64_t start = sys_time_get_system_time();
        edgePostMlaaKickTasks(&context);
        edgePostMlaaWait(&context);
        time = float(sys_time_get_system_time() - start) / 1000;
        same = same && memcmp(out, want, pixels * 4) == 0;
        signaled = signaled && *label == value;
    }
    const int ended = edgePostMlaaDestroyContext(&context);
    size_t changed = 0, wrong = 0, outside = 0;
    for (size_t i = 0; i < pixels; ++i) {
        changed += want[i] != in[i];
        wrong += out[i] != want[i];
    }
    for (size_t i = padded; i < padded + GUARD; ++i) outside += out[i] != 0xa5a5a5a5;
    const bool ok = rc == CELL_OK && ended == CELL_OK && same && signaled && !outside && (changed > 1000 || !c.mode);
    printf("  %s: %.2f ms, %u pixels changed, %u wrong: %s\n", c.name, time, unsigned(changed), unsigned(wrong), ok ? "ok" : "FAILED");
    if (!ok) printf("    start %#x, end %#x, label %d, outside %u\n", rc, ended, signaled, unsigned(outside));
    if (shown_in) {
        memcpy(shown_in, in, pixels * 4);
        memcpy(shown_out, out, pixels * 4);
    }
    free(in);
    free(want);
    free(spare);
    free(out);
    free(memory);
    return ok;
}

// A picture is started as soon as the label of the one before is seen, as the RSX or a
// program that never calls edgePostMlaaWait would do it.
static bool restart(cell::Spurs::Spurs2 *spurs)
{
    enum { SIZE = 128, RUNS = 500 };
    static const uint8_t priorities[8] = { 1, 1, 1, 1, 0, 0, 0, 0 };
    static EdgePostMlaaContext context;
    const size_t size = EDGE_POST_MLAA_HANDLER_SPU_BUFFER_SIZE(TASKS);
    void *const memory = memalign(EDGE_POST_MLAA_HANDLER_BUFFER_ALIGN, size);
    uint32_t *pictures[4];
    for (auto &p : pictures) {
        p = picture(SIZE, SIZE);
        if (!p || !memory) return false;
    }
    uint32_t *const in = pictures[0], *const out = pictures[1], *const want = pictures[2], *const spare = pictures[3];
    const Case c = { "", SIZE, SIZE, TASKS, TASKS, BASE, SCALE, EDGE_POST_MLAA_MODE_ENABLED, false };
    draw_scene(in, SIZE, SIZE);
    plain(c, want, spare, in);
    volatile uint32_t *const label = cellGcmGetLabelAddress(LABEL);
    int rc = edgePostMlaaInitializeContext(&context, TASKS, spurs, priorities, LABEL, memory, size);
    uint32_t done = 0, wrong = 0;
    for (; done < RUNS && rc == CELL_OK; ++done) {
        memset(out, 0, SIZE * SIZE * 4);
        edgePostMlaaPrepareWithRelativeThreshold(&context, in, out, SIZE, SIZE, SIZE * 4, c.base, c.scale, c.mode, 0x1000 + done);
        edgePostMlaaKickTasks(&context);
        const uint64_t start = sys_time_get_system_time();
        if (done % 8 == 7) {
            edgePostMlaaWait(&context);         // must not return for an older picture
        } else {
            while (*label != 0x1000 + done && sys_time_get_system_time() - start < 2000000) {}
        }
        if (*label != 0x1000 + done) break;
        wrong += memcmp(out, want, SIZE * SIZE * 4) != 0;
    }
    const bool ok = rc == CELL_OK && done == RUNS && !wrong;
    printf("  started again from the label: %u of %u pictures, %u wrong: %s\n", unsigned(done), unsigned(RUNS), unsigned(wrong), ok ? "ok" : "FAILED");
    if (!ok) return false;                      // a task may hang: do not wait for it
    rc = edgePostMlaaDestroyContext(&context);
    for (uint32_t *p : pictures) free(p);
    free(memory);
    return rc == CELL_OK;
}

// ---- The screen -----------------------------------------------------------------

static void on_event(uint64_t status, uint64_t, void *)
{
    if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
        leave = true;
}

static bool show(CellGcmContextData *ctx, const uint32_t *scene, const uint32_t *result)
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

    // The same part of the picture twice, each pixel as four: before and after.
    volatile uint32_t *const out = static_cast<volatile uint32_t *>(config.localAddress);
    const int half = screen.width / 2;
    for (int y = 0; y < screen.height; ++y)
        for (int x = 0; x < screen.width; ++x) {
            const int px = 320 + x % half / 2, py = 180 + y / 2;
            const bool in = px < WIDTH && py < HEIGHT;
            out[y * (pitch / 4) + x] = x == half ? 0xffffffffu : in ? (x < half ? scene : result)[py * WIDTH + px] : 0;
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
    printf("hello-edge-mlaa: smooth outlines on SPUs\n");
    uint32_t *const before = picture(WIDTH, HEIGHT), *const after = picture(WIDTH, HEIGHT);
    auto *const spurs = static_cast<cell::Spurs::Spurs2 *>(memalign(cell::Spurs::Spurs2::kAlign, sizeof(cell::Spurs::Spurs2)));
    sys_addr_t host;
    int rc = sys_spu_initialize(6, 0);
    if (rc == int(EBUSY)) rc = CELL_OK;
    if (!before || !after || !spurs || rc != CELL_OK || gcm_host_buffer_alloc(HOST, &host) != CELL_OK
        || cellGcmInit(COMMANDS, HOST, reinterpret_cast<void *>(uintptr_t(host))) != 0) {
        printf("  memory, SPUs or RSX: %#x\nhello-edge-mlaa: FAIL\n", rc);
        return 1;
    }
    cell::Spurs::SpursAttribute attribute;
    rc = cell::Spurs::SpursAttribute::initialize(&attribute, TASKS, 100, 99, false);
    if (rc == CELL_OK) rc = cell::Spurs::Spurs2::initialize(spurs, &attribute);
    if (rc != CELL_OK) {
        printf("  SPURS: %#x\nhello-edge-mlaa: FAIL\n", rc);
        return 1;
    }
    bool ok = true;
    uint32_t number = 0;
    for (const Case &c : cases) {
        ok = run(spurs, c, 0x600d0000 + number, number ? nullptr : before, after) && ok;
        ++number;
    }
    if (ok && !restart(spurs)) {
        printf("hello-edge-mlaa: FAIL\n");
        return 1;
    }
    rc = spurs->finalize();
    if (rc != CELL_OK) printf("  end of SPURS: %#x\n", rc);
    ok = ok && rc == CELL_OK;
    printf("hello-edge-mlaa: %s\n", ok ? "PASS" : "FAIL");

    cellSysutilRegisterCallback(0, on_event, nullptr);
    const bool shown = ok && show(gCellGcmCurrentContext, before, after);
    printf("hello-edge-mlaa: %s\n", shown ? "done" : "the picture was not shown");
    return shown ? 0 : 1;
}

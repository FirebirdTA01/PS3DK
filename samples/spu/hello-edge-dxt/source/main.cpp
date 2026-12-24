/* hello-edge-dxt - compress and decompress textures on an SPU (libedgedxt).
 *
 * One SPU turns a picture of 256x256 pixels into DXT1, DXT1 with transparent
 * pixels, DXT3 and DXT5 blocks, and back.  The PPU compares the result with the
 * picture: the mean error must be small, the alpha of DXT1 must follow the
 * alpha test, and a block from the description of the format must decode to its
 * known colours.  It prints the quality and the speed.
 *
 * Expected: one line for each mode and "hello-edge-dxt: PASS". */
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include <sys/process.h>
#include <sys/spu_image.h>
#include <sys/spu_initialize.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>
#include <sys/sys_time.h>

#include "dxt.h"
#include "spu_dxt_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static Shared shared;

static int run_spu()
{
    sys_spu_image_t image;
    sys_spu_thread_group_t group;
    sys_spu_thread_t thread;
    int cause, status = -1;
    int rc = sys_spu_image_import(&image, spu_dxt_bin, SYS_SPU_IMAGE_PROTECT);
    if (rc != CELL_OK)
        return rc;
    sys_spu_thread_group_attribute_t ga = { .nsize = 4, .name = "dxt", .type = 0 };
    sys_spu_thread_attribute_t ta = { .name = "dxt", .nsize = 4, .option = SPU_THREAD_ATTR_NONE };
    sys_spu_thread_argument_t arg = { uint64_t(uintptr_t(&shared)), 0, 0, 0 };
    rc = sys_spu_thread_group_create(&group, 1, 100, &ga);
    if (rc == CELL_OK) {
        rc = sys_spu_thread_initialize(&thread, group, 0, &image, &ta, &arg);
        if (rc == CELL_OK)
            rc = sys_spu_thread_group_start(group);
        if (rc == CELL_OK)
            rc = sys_spu_thread_group_join(group, &cause, &status);
        sys_spu_thread_group_destroy(group);
    }
    sys_spu_image_close(&image);
    return rc;
}

static uint32_t pixel(int x, int y)
{
    const float u = float(x) / SIZE, v = float(y) / SIZE;
    uint32_t r = uint32_t(127.5f + 127.0f * sinf(9.0f * u + 4.0f * v));
    uint32_t g = uint32_t(255.0f * v), b = uint32_t(127.5f + 127.0f * cosf(7.0f * v - 3.0f * u));
    const uint32_t a = uint32_t(x);
    if ((x / 32 + y / 32) % 4 == 0)             /* flat fields with hard edges */
        r = 200, g = 60, b = 31;
    return a << 24 | r << 16 | g << 8 | b;
}

static double decibel(double error, double values)
{
    return error > 0.0 ? 10.0 * log10(255.0 * 255.0 * values / error) : 99.0;
}

int main()
{
    static const char *const names[MODES] = { "DXT1", "DXT1 with holes", "DXT3", "DXT5" };
    static const double colour_floor[MODES] = { 36.0, 36.0, 36.0, 36.0 }, alpha_floor[MODES] = { 0.0, 0.0, 33.0, 45.0 };
    bool ok = true;

    printf("hello-edge-dxt: textures on an SPU\n");
    for (int y = 0; y < SIZE; ++y)
        for (int x = 0; x < SIZE; ++x)
            shared.in[y][x] = pixel(x, y);
    /* Block 0 in all modes: black and white, exact in every format. */
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            shared.in[y][x] = x < 2 ? 0xff000000u : 0xffffffffu;

    int rc = sys_spu_initialize(6, 0);
    if (rc == CELL_OK || rc == int(EBUSY))
        rc = run_spu();
    if (rc != CELL_OK) {
        printf("  SPU thread: %#x\nhello-edge-dxt: FAIL\n", rc);
        return 1;
    }

    const double frequency = double(sys_time_get_timebase_frequency());
    for (int mode = 0; mode < MODES; ++mode) {
        double colour = 0.0, alpha = 0.0;
        unsigned counted = 0, wrong = 0;
        for (int y = 0; y < SIZE; ++y)
            for (int x = 0; x < SIZE; ++x) {
                const uint32_t p = shared.in[y][x], q = shared.out[mode][y][x];
                const int want = mode == DXT1 ? 255 : p >> 24 > ALPHA_TEST ? 255 : 0;
                if (mode <= DXT1A && int(q >> 24) != want)
                    ++wrong;
                const int da = int(p >> 24) - int(q >> 24);
                alpha += da * da;
                if (mode == DXT1A && q >> 24 == 0)
                    continue;
                for (int shift = 0; shift < 24; shift += 8) {
                    const int d = int(p >> shift & 255) - int(q >> shift & 255);
                    colour += d * d;
                }
                ++counted;
            }
        const double c = decibel(colour, 3.0 * counted), a = decibel(alpha, double(SIZE) * SIZE);
        const double blocks = double(BLOCKS) * BLOCKS, cycles = 3.2e9 / frequency;
        bool good = wrong == 0 && c >= colour_floor[mode] && (mode <= DXT1A || a >= alpha_floor[mode]);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                good = good && shared.out[mode][y][x] == shared.in[y][x];
        ok = ok && good;
        printf("  %-15s colour %.1f dB", names[mode], c);
        if (mode > DXT1A)
            printf(", alpha %.1f dB", a);
        printf(", compress %.0f and decompress %.0f cycles per block: %s\n",
               shared.ticks[mode][0] * cycles / blocks, shared.ticks[mode][1] * cycles / blocks, good ? "ok" : "FAILED");
    }
    printf("hello-edge-dxt: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

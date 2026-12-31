/* mstream-resample-run (SPU side): libmstream's resample_run, which makes four output frames at
 * a time, against resample_each, the one-frame-at-a-time form the library had before; both from
 * sdk/libmstream/ms_resample.h, built with the worker's options.  Every run is compared by its
 * count of frames and by the bits of every frame.
 *
 * Runs: the three input types; 1, 2 and 8 channels, first and last channel; steps on both sides of
 * the change from linear to cubic (0x8000), without a fraction, and past 4x
 * pitch, where a piece is one frame; phases with and without a fraction; lengths around 4 and around the piece of 128 frames;
 * staged data that ends at each of the last frames of a run, or holds one to three frames; the
 * input at an odd address.  Float input holds -0 and the smallest numbers; a second pass has any
 * bits, up to the largest numbers of the SPU's range.  That pass is counted apart: the SPU gives
 * one result for them, an emulator on a machine with infinities need not.
 * The counts of runs that took the fast form, that ended early, of frames with t = 0 and of
 * frames that are -0 go to the PPU, which refuses a run that did not meet them. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "ms_resample.h"
#include "../results.h"

uint32_t ms_frame_bytes(int input_type, int channels)   /* as in ms_render.c */
{
    if (channels < 1 || channels > MS_CHANNELS) return 0;
    switch (input_type) {
    case MS_IN_PCM16_BE: case MS_IN_PCM16_LE: return 2u * (uint32_t)channels;
    case MS_IN_FLOAT32: return 4u * (uint32_t)channels;
    default: return 0;
    }
}

#define MAX_N   520u
#define IN_MAX  ((MAX_N * 4u + 16u) * 32u + 64u)

static uint8_t input[IN_MAX] __attribute__((aligned(128)));
static float scratch[MS_RUN_ROOM(128u)] __attribute__((aligned(16)));
static float want[MAX_N + 8u] __attribute__((aligned(16))), got[MAX_N + 8u] __attribute__((aligned(16)));
static msrun_results res;
static uint32_t seed = 0x2545F491u;

static uint32_t next(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

static const uint32_t special[] = { 0x80000000u, 0u, 0x7FFFFFFFu, 0xFFFFFFFFu, 0x00800000u, 0x80800000u, 0x3F800000u, 0xBF800000u };

static int wide;   /* float input of any bits */

static void fill(int type, uint32_t bytes)
{
    if (type != MS_IN_FLOAT32) { for (uint32_t i = 0; i < bytes; i++) input[i] = (uint8_t)(next() >> 11); return; }
    for (uint32_t i = 0; i + 4u <= bytes; i += 4u) {   /* special numbers, sound, any bits */
        const uint32_t r = next(), kind = r >> 29;
        /* without `wide`: -0, 0, the smallest numbers, 1 and -1, and sound */
        uint32_t u = kind < 2u ? special[wide ? (r >> 8) & 7u : (0x76541054u >> ((r >> 8 & 7u) * 4u)) & 7u]
                   : kind < 6u || !wide ? ((r & 0x80FFFFFFu) | (((r >> 24 & 7u) + 120u) << 23)) : r;
        memcpy(input + i, &u, 4);
    }
}

static void one(int type, int channels, int ch, uint32_t step, uint32_t phase, uint32_t n, uint32_t in_frames, uint32_t shift)
{
    ms_voice v;
    memset(&v, 0, sizeof v);
    v.in_frames = in_frames; v.phase = phase; v.step = step; v.input_type = type; v.channels = channels;
    const uint8_t *in = input + shift;
    const uint32_t a = resample_each(&v, in, ch, phase, n, want);
    for (uint32_t i = 0; i < MAX_N + 8u; i++) ((uint32_t *)(void *)got)[i] = 0xDEADBEEFu;
    const ms_run run = { in_frames, step, type, channels };
    const uint32_t b = resample_run(&run, in, ch, phase, n, got, scratch, 128u);
    if (wide) res.wide_cases++; else res.cases++;
    res.frames += a;
    res.vector_runs += !wide && step <= MS_RUN_STEP;
    res.short_runs += a < n;
    uint32_t bad = a != b, at = 0;
    for (uint32_t f = 0; f < a; f++) {
        const uint32_t w = ((const uint32_t *)(const void *)want)[f], g = ((const uint32_t *)(const void *)got)[f];
        res.checksum = (res.checksum ^ w) * 16777619u;
        res.exact += ((phase + f * step) & 0xFFFFu) == 0u;
        res.minus_zero += w == 0x80000000u;
        if (!bad && w != g) { bad = 1; at = f; }
    }
    if (bad && wide) { res.wide_failed++; return; }
    if (bad && !res.failed++) {
        res.f_type = (uint32_t)type; res.f_channels = (uint32_t)channels; res.f_ch = (uint32_t)ch; res.f_step = step; res.f_phase = phase;
        res.f_n = n; res.f_in_frames = in_frames; res.f_shift = shift; res.f_want_count = a; res.f_got_count = b; res.f_frame = at;
        res.f_want = ((const uint32_t *)(const void *)want)[at]; res.f_got = ((const uint32_t *)(const void *)got)[at];
    }
}

static uint32_t ticks(int fast, uint32_t step)
{
    ms_voice v;
    uint32_t least = 0xFFFFFFFFu;
    memset(&v, 0, sizeof v);
    v.in_frames = 2100; v.step = step; v.input_type = MS_IN_PCM16_BE; v.channels = 1;
    for (int i = 0; i < 16; i++) {
        spu_writech(SPU_WrDec, 0xFFFFFFFFu);
        const uint32_t before = spu_readch(SPU_RdDec);
        const ms_run run = { v.in_frames, v.step, v.input_type, v.channels };
        const uint32_t n = fast ? resample_run(&run, input, 0, 0, 512, got, scratch, 128u) : resample_each(&v, input, 0, 0, 512, got);
        const uint32_t took = before - spu_readch(SPU_RdDec);
        if (n == 512u && took < least) least = took;
    }
    return least;
}

int main(uint64_t res_ea, uint64_t a2, uint64_t a3, uint64_t a4)
{
    static const int types[] = { MS_IN_PCM16_BE, MS_IN_PCM16_LE, MS_IN_FLOAT32, MS_IN_FLOAT32 };
    static const int chans[] = { 1, 2, 8 };
    static const uint32_t steps[] = { 0u, 1u, 0x7FFFu, 0x8000u, 0x8001u, 0xEB33u, 0x10000u, 0x18000u, 0x20000u, 0x3FFFFu, 0x40000u, 0x40001u };
    static const uint32_t phases[] = { 0u, 1u, 0x8000u, 0xFFFFu };
    static const uint32_t lengths[] = { 1u, 3u, 4u, 5u, 127u, 128u, 129u, 131u, 512u };
    (void)a2; (void)a3; (void)a4;
    memset(&res, 0, sizeof res);
    res.magic = MSRUN_MAGIC; res.checksum = 2166136261u;
    for (unsigned t = 0; t < 4; t++)   /* the float input twice: sound, then any bits */
        for (unsigned c = 0; c < 3; c++) {
            wide = t == 3;
            fill(types[t], IN_MAX);
            for (int ch = 0; ch < chans[c]; ch += chans[c] > 1 ? chans[c] - 1 : 1)
                for (unsigned s = 0; s < sizeof steps / sizeof *steps; s++)
                    for (unsigned p = 0; p < 4; p++)
                        for (unsigned l = 0; l < sizeof lengths / sizeof *lengths; l++) {
                            const uint32_t n = lengths[l], step = steps[s], phase = phases[p];
                            const uint32_t reach = (uint32_t)(((uint64_t)phase + (uint64_t)(n - 1u) * step) >> 16) + 1u;   /* the last frame's src */
                            /* all of it and two more; the data ends 0 to 5 input frames early; 1 to 3 frames in all */
                            const uint32_t sizes[] = { reach + 3u, reach + 2u, reach + 1u, reach, reach - 1u, reach > 2u ? reach - 2u : 1u,
                                                       reach > 5u ? reach - 5u : 1u, reach / 2u + 1u, 1u, 2u, 3u };
                            for (unsigned z = 0; z < sizeof sizes / sizeof *sizes; z++)
                                one(types[t], chans[c], ch, step, phase, n, sizes[z], (s + p + l + z) % 3u ? 0u : 5u);
                        }
        }
    static const uint32_t timed[3] = { 0xEB33u, 0x6000u, 0x10000u };
    for (int i = 0; i < 3; i++) { res.t_each[i] = ticks(0, timed[i]); res.t_run[i] = ticks(1, timed[i]); }
    mfc_put(&res, res_ea, sizeof res, 1, 0, 0);
    mfc_write_tag_mask(1u << 1);
    mfc_read_tag_status_all();
    sys_spu_thread_exit(res.failed != 0);
    return 0;
}

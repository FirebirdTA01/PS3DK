/* mstream-resample-run: what the SPU program reports (one DMA into PPU memory). */
#ifndef MSRUN_RESULTS_H
#define MSRUN_RESULTS_H
#include <stdint.h>

#define MSRUN_MAGIC 0x4D53524Eu   /* "MSRN" */

typedef struct msrun_results {
    uint32_t magic;
    uint32_t cases;        /* runs compared */
    uint32_t failed;       /* runs whose count or bytes differ */
    uint32_t frames;       /* frames compared in all */
    uint32_t vector_runs;  /* runs the four-at-a-time form made (not the fallback) */
    uint32_t short_runs;   /* runs that ended before their last frame: the data ended */
    uint32_t exact;        /* frames whose t is 0 */
    uint32_t minus_zero;   /* frames that are -0 */
    uint32_t checksum;     /* over the bytes of the one-frame results */
    /* the first failure */
    uint32_t f_type, f_channels, f_ch, f_step, f_phase, f_n, f_in_frames, f_shift;
    uint32_t f_want_count, f_got_count, f_frame, f_want, f_got;
    /* informational: SPU decrementer ticks for 512 frames of a mono 16-bit voice, least of 16, one frame at a time and
     * four at a time; steps 0xEB33 (cubic), 0x6000 (linear), 0x10000 (no fraction) */
    uint32_t t_each[3], t_run[3];
    /* float input of any bits: numbers at the end of the SPU's range, which an emulator need not compute like the SPU */
    uint32_t wide_cases, wide_failed;
    uint32_t pad[2];
} __attribute__((aligned(128))) msrun_results;

#endif

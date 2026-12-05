/*
 * hello-ppu-gcm-label-retire
 *
 * Question: once a label written after a CALLed command segment is visible
 * to the CPU, have the segment and everything it read retired, so the slot
 * can be rewritten?
 *
 * The main command ring holds CALL <segment> and then a label write with a
 * value unique to that use.  A segment is an external command buffer in
 * RSX-visible main memory.  It draws instanced quads with the frequency
 * divider: four instance-row attributes (9..12, F32 x4, stride 64, main
 * memory, DIVIDE by the mesh vertex count), mesh attributes in MODULO, and
 * one indexed draw per chunk from a replicated index buffer in local memory.
 * It ends in RETURN and never JUMPs or CALLs back into the ring.  Two slots,
 * A and B, alternate.
 *
 * Variants (one image each):
 *   tex-pos, tex-neg   texture label (cellGcmSetWriteTextureLabel)
 *   be-pos,  be-neg    back-end label (cellGcmSetWriteBackEndLabel)
 *   ctl                detector control (texture label)
 *
 * Ordering of one frame, GPU side:
 *   [gate (ctl)] CALL, use label, WaitLabel(release), WaitForIdle,
 *   copy of the colour buffer, completion label.
 * The release label is written by the CPU only AFTER its poison step, so no
 * idle or copy can run between the use label and the poisoning.  Nothing
 * else follows the use label before the release wait.
 *
 * Ordering, CPU side (pos): observe the use label, poison at once, release.
 * (neg): poison, then wait for the use label, then release.
 * Each frame the sample records whether the frame's copy was still not done
 * when the poison finished (the poison-before-check frontier).
 * See README.md.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../../common/gcm_host_buffer.h"
#include "retire_model.h"

#include <ppu-lv2.h>
#include <ppu-types.h>
#include <sys/process.h>
#include <sys/sys_time.h>
#include <cell/gcm.h>
#include <rsx/rsx.h>

#include "vpshader_vpo.h"
#include "fpshader_fpo.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#ifndef RETIRE_ARM
#error "RETIRE_ARM must be 0 (pos), 1 (neg) or 2 (ctl)"
#endif
#ifndef RETIRE_FRAMES
#define RETIRE_FRAMES 3000
#endif

#ifdef RETIRE_LABEL_TEXTURE
#define LABEL_KIND "texture"
#define LABEL_SHORT "tex"
#define WRITE_USE_LABEL(ctx, idx, val) cellGcmSetWriteTextureLabel((ctx), (idx), (val))
#else
#define LABEL_KIND "backend"
#define LABEL_SHORT "be"
#define WRITE_USE_LABEL(ctx, idx, val) cellGcmSetWriteBackEndLabel((ctx), (idx), (val))
#endif
#if RETIRE_ARM == 0
#define ARM_NAME "pos"
#define VARIANT LABEL_SHORT "-pos"
#elif RETIRE_ARM == 1
#define ARM_NAME "neg"
#ifdef RETIRE_POISON_V2
#define VARIANT LABEL_SHORT "-neg-data"
#else
#define VARIANT LABEL_SHORT "-neg"
#endif
#else
#ifndef RETIRE_LABEL_TEXTURE
#error "the ctl arm uses the texture label"
#endif
#define ARM_NAME "ctl"
#if defined(RETIRE_SEG_PAYLOAD) && defined(RETIRE_SEG_PRE)
#define VARIANT "ctl-seg-pre"
#elif defined(RETIRE_SEG_PAYLOAD)
#define VARIANT "ctl-seg"
#elif defined(RETIRE_POISON_V2)
#define VARIANT "ctl-data"
#else
#define VARIANT "ctl"
#endif
#endif
#if defined(RETIRE_SEG_PAYLOAD) && (RETIRE_ARM != 2 || defined(RETIRE_POISON_V2))
#error "RETIRE_SEG_PAYLOAD is only for the gated ctl arm, without RETIRE_POISON_V2"
#endif
#if defined(RETIRE_SEG_PRE) && !defined(RETIRE_SEG_PAYLOAD)
#error "RETIRE_SEG_PRE needs RETIRE_SEG_PAYLOAD"
#endif
#if RETIRE_ARM == 1 && !defined(RETIRE_POISON_V2)
/* The negative arm rewrites the slot while the GPU may still be reading it;
 * rewriting the command segment then can stall the RSX (measured on a
 * retail console), so it poisons data only. */
#error "the neg arm needs RETIRE_POISON_V2 (data-only poison)"
#endif
#ifdef RETIRE_SEG_PAYLOAD
#define RETIRE_DIAG 1      /* per-frame identity, snapshots and label observations */
#endif
#define SAMPLE_NAME "gcm-label-retire-" VARIANT

#define CB_SIZE        0x100000
#define HOST_SIZE      (16 * 1024 * 1024)
#define RING           4u            /* colour + readback buffers      */
#define WATCHDOG_US    2000000ull    /* deadline of every label wait   */

/* Labels. */
#define LABEL_USE      200u          /* 200 = slot A, 201 = slot B     */
#define LABEL_CHK      210u          /* 210..213, one per ring entry   */
#define LABEL_GATE     220u          /* ctl arm only                   */
#define LABEL_REL      230u          /* release: set after the poison  */
#define LABEL_FINAL    231u          /* end-of-run fence               */

/* Host-memory layout after the command ring. */
#define RB_OFFSET      0x1000u
#define RB_STRIDE      0x80000u      /* 512 x 256 x 4 = 0x80000        */
#define SLOT_OFFSET    (RB_OFFSET + RING * RB_STRIDE)
#define SLOT_STRIDE    0x4000u
#define SEG_WORDS      512u
#define GUARD_WORDS    64u           /* RETURN words after the segment */
#define OFF_SEG        0x0000u
#define OFF_GUARD      (SEG_WORDS * 4u)
#define OFF_VERTEX     0x1000u       /* mesh rows: 4 x 32 bytes        */
#define OFF_INST       0x1200u       /* instance rows: 8 x 64 bytes    */
#define VERT_BYTES     32u           /* pos float2 +pad, tint float4   */
#define INST_BYTES     64u           /* place, colour, mul, add float4 */

static u32 use_value(unsigned f)  { return 0x5a000000u | (f + 1u); }
static u32 rel_value(unsigned f)  { return 0x60000000u | (f + 1u); }
static u32 chk_value(unsigned f)  { return 0x1000u + 2u * f; }       /* done = +1 */
#if RETIRE_ARM == 2
static u32 gate_value(unsigned f) { return 0x7700u + f + 1u; }
#endif

static uint64_t now_us(void) { return (uint64_t)sys_time_get_system_time(); }
static inline void sync_mem(void) { __asm__ __volatile__("sync" ::: "memory"); }

/* ---- state -------------------------------------------------------------- */

static u32 g_local_heap;
static u32 color_pitch, depth_pitch, color_offset[RING], depth_offset;
static CGprogram vpo, fpo;
static void *vp_ucode;
static u32 fp_offset;
static int idx_pos, idx_tint, idx_inst[4];

static uint8_t *host_base;
static volatile u32 *readback[RING];
static u32 readback_offset[RING];
static u32 off_seg[2], off_vtx[2], off_inst[2], off_idx[2];
static volatile u32 *idx_ptr[2];       /* replicated index words, local memory */
static uint8_t classes[RT_PIXELS];

static unsigned next_verify, submitted;
static unsigned bad_frames, bad_pixels, poison_frames, stale_frames;
static unsigned first_bad = ~0u;
static unsigned lag_polls, early_confirmed, early_visible;
static unsigned poisons, poison_before_check, poison_after_check;
static unsigned observe_to_poison_max_us;
static int hang;
static char hang_what[96];
static const char *hang_kind = "none";
static unsigned hang_frame;
static u32 hang_seen, hang_want;
static char image_first[144], image_bad[144], receipt_path[144];
static int saved_first, saved_bad, image_fail;
#ifdef RETIRE_DIAG
/* Per-frame identity and what the CPU did and saw for each use. */
static uint8_t bad_bits[(RETIRE_FRAMES + 7) / 8];     /* bit j of byte k = frame 8k+j was bad */
static u32 diag_orig[RETIRE_FRAMES][8];               /* payload words as built */
static u32 diag_plan[RETIRE_FRAMES][8];               /* words the patch computed (private values) */
static u32 diag_obs[RETIRE_FRAMES][8];                /* words read back from the PUBLISHED slot after the patch */
static u32 diag_lab_patch[RETIRE_FRAMES];             /* use label read at the real patch (prepatch, or just before the in-place patch) */
static uint64_t diag_patch_done_us[RETIRE_FRAMES];    /* clock when the patched words were visible in the slot (after sync) */
static uint64_t prep_done_us;                         /* clock at the end of prepatch (pre arm) */
static u32 diag_prep_us[RETIRE_FRAMES];               /* pre arm: prepatch end to publication visible; 0 for the in-place arm */
static uint8_t diag_gap_status[RETIRE_FRAMES];        /* 0 ok, 1 clock regressed, 2 saturated */
static u32 diag_lab_first[RETIRE_FRAMES];             /* use label at the first look after the release */
static u32 diag_polls[RETIRE_FRAMES];                 /* extra looks before it matched */
static u32 diag_gap_us[RETIRE_FRAMES];                /* published patch visible to gate release */
static unsigned clean_count, clean_listed, clean_frame = ~0u;
static unsigned clean_list[64];
static unsigned wl_first_seen, wl_spins, diag_f;
static char image_clean[144];
static int saved_clean;
#endif

/* ---- helpers ---------------------------------------------------------- */

static volatile u32 *label_ptr(unsigned idx) { return (volatile u32 *)cellGcmGetLabelAddress((uint8_t)idx); }

/* Wait for a label to equal value, with a deadline.  The deadline is checked
 * on every look, including the one that sees the value.  Returns 1 only for
 * an in-time match.  Otherwise the run is INCOMPLETE and the kind is one of
 *   clock_regression  the clock went backwards during the wait,
 *   late_match        the value arrived but only after the deadline,
 *   timeout           the value never arrived within the deadline.
 * None of the three is test evidence for any arm.
 * Covered: every label wait in this file.  NOT covered: the FIFO wrap wait
 * inside the cellGcm emit calls, and the loader/harness around the process;
 * those end in an external timeout, a HARNESS result, never test evidence. */
static int wait_label(unsigned idx, u32 value, const char *what, unsigned f)
{
    volatile u32 *p = label_ptr(idx);
    uint64_t start = now_us();
    unsigned spins = 0;
    for (;;) {
        u32 seen = *p;
#ifdef RETIRE_DIAG
        if (spins == 0) wl_first_seen = seen;
        wl_spins = spins;
#endif
        uint64_t t = now_us();
        if (t < start || t - start >= WATCHDOG_US) {
            hang = 1; hang_frame = f; hang_seen = seen; hang_want = value;
            hang_kind = (t < start) ? "clock_regression" : (seen == value ? "late_match" : "timeout");
            snprintf(hang_what, sizeof hang_what, "%s label=%u", what, idx);
            return 0;
        }
        if (seen == value) { sync_mem(); return 1; }
        ++spins;
        if (spins > 4000u) usleep(20);
    }
}

static int close_file(FILE *f, int ok)
{
    if (fflush(f) != 0) ok = 0;
    if (fsync(fileno(f)) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    return ok;
}

static int save_ppm(const char *path, const volatile u32 *pix)
{
    char tmp[160]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb"); if (!f) return 0;
    int ok = fprintf(f, "P6\n%u %u\n255\n", RT_W, RT_H) > 0;
    uint8_t row[RT_W * 3u];
    for (unsigned y = 0; ok && y < RT_H; ++y) {
        for (unsigned x = 0; x < RT_W; ++x) {
            u32 c = pix[y * RT_W + x];
            row[3 * x] = (uint8_t)(c >> 16); row[3 * x + 1] = (uint8_t)(c >> 8); row[3 * x + 2] = (uint8_t)c;
        }
        if (fwrite(row, 1, sizeof row, f) != sizeof row) ok = 0;
    }
    ok = close_file(f, ok);
    if (ok && rename(tmp, path) != 0) ok = 0;
    if (!ok) unlink(tmp);
    return ok;
}

/* ---- slot content ------------------------------------------------------ */

/* Chunk k of frame f holds instances 4k .. min(4k+4, n)-1. */
static unsigned chunk_instances(unsigned f, unsigned k)
{
    unsigned n = retire_instances(f);
    return n > RT_CHUNK * k ? (n - RT_CHUNK * k < RT_CHUNK ? n - RT_CHUNK * k : RT_CHUNK) : 0u;
}

static unsigned build_segment(u32 *dst, unsigned cap, unsigned s, unsigned f)
{
    CellGcmContextData c;
    c.begin = dst; c.end = dst + cap; c.current = dst; c.callback = NULL;
    cellGcmSetInvalidateVertexCache(&c);
    /* Mesh attributes: MODULO; instance attributes: DIVIDE (bit clear). */
    cellGcmSetFrequencyDividerOperation(&c, (uint16_t)((1u << idx_pos) | (1u << idx_tint)));
    cellGcmSetVertexDataArray(&c, (uint8_t)idx_pos, RT_VERTS, VERT_BYTES, 2, CELL_GCM_VERTEX_F,
                              CELL_GCM_LOCATION_MAIN, off_vtx[s]);
    cellGcmSetVertexDataArray(&c, (uint8_t)idx_tint, RT_VERTS, VERT_BYTES, 4, CELL_GCM_VERTEX_F,
                              CELL_GCM_LOCATION_MAIN, off_vtx[s] + 16u);
    for (unsigned k = 0; chunk_instances(f, k) != 0; ++k) {
        for (unsigned a = 0; a < 4; ++a)
            cellGcmSetVertexDataArray(&c, (uint8_t)idx_inst[a], RT_VERTS, INST_BYTES, 4, CELL_GCM_VERTEX_F,
                                      CELL_GCM_LOCATION_MAIN, off_inst[s] + k * RT_CHUNK * INST_BYTES + a * 16u);
        cellGcmSetDrawIndexArray(&c, CELL_GCM_PRIMITIVE_TRIANGLES, 6u * chunk_instances(f, k),
                                 CELL_GCM_DRAW_INDEX_ARRAY_TYPE_32, CELL_GCM_LOCATION_LOCAL, off_idx[s]);
    }
    cellGcmSetFrequencyDividerOperation(&c, 0);
    cellGcmSetReturnCommand(&c);
    return (unsigned)(c.current - dst);
}

static volatile float *slot_f(unsigned s, unsigned off) { return (volatile float *)(host_base + SLOT_OFFSET + s * SLOT_STRIDE + off); }
static volatile u32 *slot_w(unsigned s, unsigned off) { return (volatile u32 *)(host_base + SLOT_OFFSET + s * SLOT_STRIDE + off); }

static void write_instance_rows(unsigned s, unsigned f)
{
    volatile float *r = slot_f(s, OFF_INST);
    for (unsigned i = 0; i < RT_INSTANCES; ++i) {
        uint32_t rgb = retire_color(f, i);
        volatile float *row = r + (INST_BYTES / 4u) * i;
        row[0] = (float)retire_cx(i) / (RT_W / 2.0f) - 1.0f;       /* place */
        row[1] = 1.0f - (float)retire_cy(i) / (RT_H / 2.0f);
        row[2] = (float)RT_HALF / (RT_W / 2.0f);
        row[3] = (float)RT_HALF / (RT_H / 2.0f);
        row[4] = ((rgb >> 16) & 0xffu) ? 1.0f : 0.0f;               /* colour */
        row[5] = ((rgb >> 8) & 0xffu) ? 1.0f : 0.0f;
        row[6] = (rgb & 0xffu) ? 1.0f : 0.0f;
        row[7] = 1.0f;
        row[8] = row[9] = row[10] = row[11] = 1.0f;                 /* mul */
        row[12] = row[13] = row[14] = row[15] = 0.0f;               /* add */
    }
}

#ifdef RETIRE_SEG_PAYLOAD
static int locate_payload(const u32 *w, unsigned n, unsigned s);
#ifdef RETIRE_SEG_PRE
static void prepatch(u32 *w, unsigned s, unsigned f);
static void publish_readback(unsigned s, unsigned f);
#endif
#endif

/* Correct content of slot s for frame f.  Returns 0 if the segment is not a
 * well-formed self-contained segment. */
static int write_slot(unsigned s, unsigned f)
{
    static const float corner[8] = { -1.f, -1.f, 1.f, -1.f, 1.f, 1.f, -1.f, 1.f };
    volatile float *v = slot_f(s, OFF_VERTEX);
    for (unsigned k = 0; k < RT_VERTS; ++k) {
        volatile float *m = v + (VERT_BYTES / 4u) * k;
        m[0] = corner[2 * k]; m[1] = corner[2 * k + 1]; m[2] = 0.0f; m[3] = 0.0f;
        m[4] = m[5] = m[6] = m[7] = 1.0f;                            /* tint */
    }
    /* Replicated indices: instance j of a chunk uses vertices 4j..4j+3. */
    static const u32 tri[6] = { 0, 1, 2, 0, 2, 3 };
    for (unsigned j = 0; j < RT_CHUNK; ++j)
        for (unsigned t = 0; t < 6; ++t) idx_ptr[s][6 * j + t] = tri[t] + RT_VERTS * j;
    write_instance_rows(s, f);
    u32 tmp[SEG_WORDS];
    unsigned used = build_segment(tmp, SEG_WORDS - 4u, s, f);
    if (used == 0 || used > SEG_WORDS - 4u) return 0;
    if (retire_walk_segment(tmp, used) != 0) return 0;
#ifdef RETIRE_SEG_PAYLOAD
    if (!locate_payload(tmp, used, s)) return 0;
#ifdef RETIRE_SEG_PRE
    prepatch(tmp, s, f);
#endif
#endif
    volatile u32 *seg = slot_w(s, OFF_SEG);
    for (unsigned k = 0; k < used; ++k) seg[k] = tmp[k];
    for (unsigned k = used; k < SEG_WORDS; ++k) seg[k] = 0;
    sync_mem();
#ifdef RETIRE_SEG_PRE
    publish_readback(s, f);               /* published words, read back after publication and sync */
#endif
    return 1;
}

#ifdef RETIRE_POISON_V2
/* Poison DATA only, with legal, finite, mapped values that draw visibly wrong
 * pictures, so the command stream (CALL, draws, RETURN, the label) is reached
 * whatever the GPU reads:
 *   mesh rows      corners at half size (a smaller quad), tint unchanged;
 *   instance rows  place, mul and add unchanged, colour = the poison colour;
 *   index words    in bounds (< 4 * chunk instances), each quad drawn as
 *                  triangles 0,1,2 and 1,2,3 instead of 0,1,2 and 0,2,3.
 * No command word is touched. */
static void poison_data(unsigned s)
{
    static const float corner[8] = { -1.f, -1.f, 1.f, -1.f, 1.f, 1.f, -1.f, 1.f };
    static const u32 pt[6] = { 0, 1, 2, 1, 2, 3 };
    volatile float *v = slot_f(s, OFF_VERTEX);
    volatile float *r = slot_f(s, OFF_INST);
    for (unsigned k = 0; k < RT_VERTS; ++k) {
        volatile float *m = v + (VERT_BYTES / 4u) * k;
        m[0] = corner[2 * k] * 0.5f; m[1] = corner[2 * k + 1] * 0.5f; m[2] = 0.0f; m[3] = 0.0f;
        m[4] = m[5] = m[6] = m[7] = 1.0f;
    }
    for (unsigned j = 0; j < RT_CHUNK; ++j)
        for (unsigned t = 0; t < 6; ++t) idx_ptr[s][6 * j + t] = pt[t] + RT_VERTS * j;
    for (unsigned i = 0; i < RT_INSTANCES; ++i) {
        volatile float *row = r + (INST_BYTES / 4u) * i;
        row[0] = (float)retire_cx(i) / (RT_W / 2.0f) - 1.0f;         /* place, as written */
        row[1] = 1.0f - (float)retire_cy(i) / (RT_H / 2.0f);
        row[2] = (float)RT_HALF / (RT_W / 2.0f);
        row[3] = (float)RT_HALF / (RT_H / 2.0f);
        row[4] = 128.0f / 255.0f; row[5] = 64.0f / 255.0f;            /* colour: poison */
        row[6] = 191.0f / 255.0f; row[7] = 1.0f;
        row[8] = row[9] = row[10] = row[11] = 1.0f;                   /* mul */
        row[12] = row[13] = row[14] = row[15] = 0.0f;                 /* add */
    }
}
#elif !defined(RETIRE_SEG_PAYLOAD)
/* Poison the data: mesh rows, the replicated index words (local memory) and
 * the instance rows in their real layout. */
static void poison_data(unsigned s)
{
    volatile float *v = slot_f(s, OFF_VERTEX);
    volatile float *r = slot_f(s, OFF_INST);
    for (unsigned k = 0; k < 32; ++k) v[k] = RT_POISON_VERTEX_F;      /* 128 bytes */
    for (unsigned k = 0; k < 32; ++k) idx_ptr[s][k] = retire_poison_index(k);
    for (unsigned i = 0; i < RT_INSTANCES; ++i) {
        volatile float *row = r + (INST_BYTES / 4u) * i;
        row[0] = 0.0f; row[1] = 0.0f; row[2] = 4.0f; row[3] = 4.0f;  /* place */
        row[4] = 128.0f / 255.0f; row[5] = 64.0f / 255.0f;            /* colour */
        row[6] = 191.0f / 255.0f; row[7] = 1.0f;
        row[8] = row[9] = row[10] = row[11] = 1.0f;                   /* mul */
        row[12] = row[13] = row[14] = row[15] = 0.0f;                 /* add */
    }
}

/* Poison the segment words: a valid command that clears the surface to the
 * poison colour, then method-header/data pairs for a method that does not
 * exist, to the end of the segment area.  RETURN is gone; the guard words
 * after the area are RETURNs, so a stream that runs off the end still ends. */
/* Poison the segment words with zeros.  The negative arm rewrites the
 * segment while the GPU may be part-way through a packet, so any word may be
 * read either as a header or as data.  A zero is a NOP header (count 0) and a
 * harmless data word, so however the GPU lands it walks NOPs to the guard
 * RETURN words after the segment area and returns.  (The earlier poison - a
 * clear-colour command and method-header/data pairs - could be read as a
 * CALL to a garbage address, 0xff8040bf has bit 1 set, or as a header with a
 * count of about 1771 words that runs past the guard.)  A poisoned segment
 * draws nothing, so a frame that read it shows missing quads. */
static void poison_segment(unsigned s)
{
    volatile u32 *seg = slot_w(s, OFF_SEG);
    for (unsigned k = 0; k < SEG_WORDS; ++k) seg[k] = 0;
}
#endif /* RETIRE_POISON_V2 */

#ifdef RETIRE_SEG_PAYLOAD
/* Segment-word sensitivity, payload words only.  The method headers, packet
 * boundaries, lengths, the CALLed buffer's final RETURN and every other word
 * stay exactly as built.  Each vertex-array ADDRESS packet of the four
 * instance attributes (header count 1, method 0x1680 + 4 * attribute) has one
 * payload word, location bit | offset.  Only the offset bits are replaced, by
 * the same relative offset in a decoy block of finite, mapped instance rows
 * (same places, a different colour).  A race can mix old and new words; every
 * mix is a valid stream that points at valid mapped rows. */
static unsigned payload_idx[2][32];
static unsigned payload_n[2];
static unsigned payload_min = ~0u, payload_max;
static u32 off_decoy;
static u32 seg_shadow[2][SEG_WORDS];     /* the segment as built */
static unsigned seg_used[2];
static unsigned payload_struct_bad;       /* checks that failed after a payload poison */

/* Locate and validate the payload words of a built segment. */
static int locate_payload(const u32 *w, unsigned n, unsigned s)
{
    unsigned i = 0, found = 0;
    while (i < n) {
        u32 h = w[i];
        if (h == RT_RETURN_WORD) break;
        unsigned count = (h >> 18) & 0x7ffu;
        if (h == 0u) { ++i; continue; }
        unsigned method = h & 0x1ffcu;
        for (unsigned a = 0; a < 4; ++a) {
            if (method == 0x1680u + 4u * (unsigned)idx_inst[a] && count == 1u) {
                u32 d = w[i + 1];
                u32 off = d & 0x0fffffffu;
                if ((d & 0xf0000000u) != 0x80000000u || off < off_inst[s] || off >= off_inst[s] + RT_INSTANCES * INST_BYTES)
                    return 0;
                if (found >= 32u) return 0;
                payload_idx[s][found++] = i + 1u;
            }
        }
        i += 1u + count;
    }
    payload_n[s] = found;
    for (unsigned k = 0; k < n; ++k) seg_shadow[s][k] = w[k];
    seg_used[s] = n;
    if (found < payload_min) payload_min = found;
    if (found > payload_max) payload_max = found;
    return found == 8u;                    /* exactly 8 payload words, never fewer or more */
}

/* Structure check of a patched copy of segment s: every word outside the payload
 * words is as built, every payload word kept its top nibble and now points
 * into the decoy block, and the stream still walks as a segment.  Returns the
 * number of failures. */
static unsigned payload_check(const u32 *now, unsigned s)
{
    unsigned n = seg_used[s], bad = 0;
    for (unsigned k = 0; k < n; ++k) {
        int is_payload = 0;
        for (unsigned q = 0; q < payload_n[s]; ++q) if (payload_idx[s][q] == k) is_payload = 1;
        if (!is_payload && now[k] != seg_shadow[s][k]) ++bad;
        if (is_payload && ((now[k] & 0xf0000000u) != (seg_shadow[s][k] & 0xf0000000u) ||
            (now[k] & 0x0fffffffu) < off_decoy || (now[k] & 0x0fffffffu) >= off_decoy + RT_INSTANCES * INST_BYTES)) ++bad;
    }
    if (retire_walk_segment(now, n) != 0) ++bad;
    return bad;
}

static u32 patched_word(u32 d, unsigned s)
{
    return (d & 0xf0000000u) | (((d & 0x0fffffffu) - off_inst[s]) + off_decoy);
}

#ifdef RETIRE_SEG_PRE
/* Comparison control: patch the payload words in the private copy BEFORE the
 * segment is published to the slot or submitted.  The GPU can only ever fetch
 * the patched words. */
static void prepatch(u32 *w, unsigned s, unsigned f)
{
    diag_lab_patch[f] = *label_ptr(LABEL_USE + s);     /* the real label at the real patch */
    for (unsigned k = 0; k < payload_n[s] && k < 8; ++k) diag_orig[f][k] = w[payload_idx[s][k]];
    for (unsigned k = 0; k < payload_n[s]; ++k) w[payload_idx[s][k]] = patched_word(w[payload_idx[s][k]], s);
    for (unsigned k = 0; k < payload_n[s] && k < 8; ++k) diag_plan[f][k] = w[payload_idx[s][k]];   /* private, planned */
    if (payload_check(w, s)) ++payload_struct_bad;
    prep_done_us = now_us();
}
#endif /* RETIRE_SEG_PRE */

/* After the patched words were copied into the slot and synced: read the PUBLISHED
 * slot back, check its structure, and stamp when the patch became visible. */
static void publish_readback(unsigned s, unsigned f)
{
    volatile u32 *seg = slot_w(s, OFF_SEG);
    u32 now[SEG_WORDS];
    for (unsigned k = 0; k < seg_used[s]; ++k) now[k] = seg[k];
    for (unsigned k = 0; k < payload_n[s] && k < 8; ++k) diag_obs[f][k] = now[payload_idx[s][k]];
    if (payload_check(now, s)) ++payload_struct_bad;
    uint64_t t = now_us();
    diag_patch_done_us[f] = t;
    diag_prep_us[f] = (t >= prep_done_us && t - prep_done_us <= 0xffffffffull) ? (u32)(t - prep_done_us) : 0u;
}


static void poison_payload(unsigned s)
{
#ifdef RETIRE_SEG_PRE
    (void)s;                               /* already patched before publication */
#else
    volatile u32 *seg = slot_w(s, OFF_SEG);
    for (unsigned k = 0; k < payload_n[s]; ++k) {
        u32 d = seg[payload_idx[s][k]];
        u32 np = patched_word(d, s);
        if (k < 8) { diag_orig[diag_f][k] = d; diag_plan[diag_f][k] = np; }
        seg[payload_idx[s][k]] = np;
    }
    sync_mem();
    publish_readback(s, diag_f);          /* observed words come from the slot, after the sync */
    diag_prep_us[diag_f] = 0;             /* no prepatch step in this arm */
#endif
}

static void init_decoy(void)
{
    volatile float *r = (volatile float *)(host_base + SLOT_OFFSET + 2u * SLOT_STRIDE + OFF_INST);
    for (unsigned i = 0; i < RT_INSTANCES; ++i) {
        volatile float *row = r + (INST_BYTES / 4u) * i;
        row[0] = (float)retire_cx(i) / (RT_W / 2.0f) - 1.0f;
        row[1] = 1.0f - (float)retire_cy(i) / (RT_H / 2.0f);
        row[2] = (float)RT_HALF / (RT_W / 2.0f);
        row[3] = (float)RT_HALF / (RT_H / 2.0f);
        row[4] = 64.0f / 255.0f; row[5] = 191.0f / 255.0f;            /* decoy colour 40BF80 */
        row[6] = 128.0f / 255.0f; row[7] = 1.0f;
        row[8] = row[9] = row[10] = row[11] = 1.0f;
        row[12] = row[13] = row[14] = row[15] = 0.0f;
    }
}
#endif /* RETIRE_SEG_PAYLOAD */

static void poison_slot(unsigned s, int with_segment)
{
#if defined(RETIRE_SEG_PAYLOAD)
    (void)with_segment;
    poison_payload(s);
#elif defined(RETIRE_POISON_V2)
    (void)with_segment;                    /* data only; command words untouched */
    poison_data(s);
#else
    poison_data(s);
    if (with_segment) poison_segment(s);
#endif
    sync_mem();
}

/* ---- frame submission and checks ---------------------------------------- */

static void set_render_target(CellGcmContextData *ctx, unsigned c)
{
    CellGcmSurface sf; memset(&sf, 0, sizeof sf);
    sf.colorFormat = GCM_SURFACE_X8R8G8B8;
    sf.colorTarget = GCM_SURFACE_TARGET_0;
    sf.colorLocation[0] = GCM_LOCATION_RSX;
    sf.colorOffset[0] = color_offset[c];
    sf.colorPitch[0] = color_pitch;
    sf.colorLocation[1] = sf.colorLocation[2] = sf.colorLocation[3] = GCM_LOCATION_RSX;
    sf.colorPitch[1] = sf.colorPitch[2] = sf.colorPitch[3] = 64;
    sf.depthFormat = GCM_SURFACE_ZETA_Z16;
    sf.depthLocation = GCM_LOCATION_RSX;
    sf.depthOffset = depth_offset;
    sf.depthPitch = depth_pitch;
    sf.type = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;
    sf.width = RT_W;
    sf.height = RT_H;
    cellGcmSetSurface(ctx, &sf);
}

static void set_draw_env(CellGcmContextData *ctx)
{
    cellGcmSetColorMask(ctx, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    cellGcmSetColorMaskMrt(ctx, 0);
    float scale[4]  = { RT_W * 0.5f, RT_H * -0.5f, 0.5f, 0.0f };
    float offset[4] = { RT_W * 0.5f, RT_H *  0.5f, 0.5f, 0.0f };
    cellGcmSetViewport(ctx, 0, 0, RT_W, RT_H, 0.0f, 1.0f, scale, offset);
    rsxSetScissor(ctx, 0, 0, RT_W, RT_H);
    cellGcmSetDepthTestEnable(ctx, GCM_FALSE);
    cellGcmSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);
    cellGcmSetCullFaceEnable(ctx, GCM_FALSE);
    cellGcmSetBlendEnable(ctx, GCM_FALSE);
}

/* Commands for frame f.  Nothing sits between the use label and the release
 * wait; the idle, the copy and the completion label all follow the release
 * wait, which the CPU satisfies only after its poison step. */
static void submit_frame(CellGcmContextData *ctx, unsigned f)
{
    unsigned s = f & 1u, c = f & 3u;
    set_render_target(ctx, c);
    set_draw_env(ctx);
    cellGcmSetClearColor(ctx, 0xff000000u | RT_BACKGROUND);
    cellGcmSetClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
    cellGcmSetVertexProgram(ctx, vpo, vp_ucode);
    cellGcmSetFragmentProgram(ctx, fpo, fp_offset);
#if RETIRE_ARM == 2
    cellGcmSetWaitLabel(ctx, LABEL_GATE, gate_value(f));
#endif
    cellGcmSetCallCommand(ctx, off_seg[s]);
    WRITE_USE_LABEL(ctx, (uint8_t)(LABEL_USE + s), use_value(f));
    cellGcmSetWaitLabel(ctx, LABEL_REL, rel_value(f));
    cellGcmSetWaitForIdle(ctx);
    cellGcmSetWriteBackEndLabel(ctx, (uint8_t)(LABEL_CHK + c), chk_value(f));
    cellGcmSetWaitLabel(ctx, (uint8_t)(LABEL_CHK + c), chk_value(f));
    cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN, readback_offset[c], color_pitch, 0, 0,
                            color_offset[c], color_pitch, 0, 0, RT_W, RT_H, 4);
    cellGcmSetWriteBackEndLabel(ctx, (uint8_t)(LABEL_CHK + c), chk_value(f) + 1u);
    cellGcmFlush(ctx);
}

static void verify_frame(unsigned g)
{
    volatile u32 *pix = readback[g & 3u];
    retire_diff d = retire_compare(pix, RT_W, classes, g);
    if (g == 0 && !saved_first) {
        saved_first = save_ppm(image_first, pix);
        if (!saved_first) image_fail = 1;
    }
#ifdef RETIRE_DIAG
    if (d.mismatches) bad_bits[g >> 3] |= (uint8_t)(1u << (g & 7u));
    else {
        ++clean_count;
        if (clean_listed < 64u) clean_list[clean_listed++] = g;
        if (clean_frame == ~0u) {
            clean_frame = g;
            saved_clean = save_ppm(image_clean, pix);
            if (!saved_clean) image_fail = 1;
            printf("first unexpectedly clean frame %u\n", g);
        }
    }
#endif
    if (d.mismatches) {
        ++bad_frames; bad_pixels += d.mismatches;
        if (d.poison_like) ++poison_frames;
        if (g >= 2) {
            retire_diff e = retire_compare(pix, RT_W, classes, g - 2u);
            if (e.mismatches == 0) ++stale_frames;
        }
        if (first_bad == ~0u) {
            first_bad = g;
            printf("first bad frame %u: %u of %u pixels differ, %u poison-coloured\n", g, d.mismatches, d.checked, d.poison_like);
            saved_bad = save_ppm(image_bad, pix);
            if (!saved_bad) image_fail = 1;
        }
    }
    /* Leave a recognisable value so a copy that never ran cannot pass. */
    for (unsigned k = 0; k < RT_PIXELS; k += 4096u) pix[k] = 0xfff100f1u;
    ++next_verify;
}

/* Verify every completed frame up to and including limit.  blocking waits for
 * the frames' completion labels (with the deadline). */
static int verify_upto(unsigned limit, int blocking)
{
    while (next_verify <= limit && next_verify < RETIRE_FRAMES) {
        unsigned g = next_verify;
        if (*label_ptr(LABEL_CHK + (g & 3u)) != chk_value(g) + 1u) {
            if (!blocking) return 1;
            if (!wait_label(LABEL_CHK + (g & 3u), chk_value(g) + 1u, "check copy", g)) return 0;
        }
        sync_mem();
        verify_frame(g);
    }
    return 1;
}

/* ---- init ------------------------------------------------------------ */

static void *local_align(u32 alignment, u32 size)
{
    g_local_heap = (g_local_heap + alignment - 1u) & ~(alignment - 1u);
    u32 base = g_local_heap;
    g_local_heap += (size + 1023u) & ~1023u;
    return (void *)(uintptr_t)base;
}

static int init_resources(u32 host_addr)
{
    CellGcmConfig cfg;
    cellGcmGetConfiguration(&cfg);
    g_local_heap = (u32)(uintptr_t)cfg.localAddress;
    color_pitch = RT_W * 4u;
    depth_pitch = RT_W * 2u;
    for (unsigned i = 0; i < RING; ++i) {
        void *a = local_align(64, color_pitch * RT_H);
        if (cellGcmAddressToOffset(a, &color_offset[i]) != 0) return 0;
    }
    void *d = local_align(64, depth_pitch * RT_H);
    if (cellGcmAddressToOffset(d, &depth_offset) != 0) return 0;
    for (unsigned s = 0; s < 2; ++s) {
        void *ix = local_align(128, 128);
        idx_ptr[s] = (volatile u32 *)ix;
        if (cellGcmAddressToOffset(ix, &off_idx[s]) != 0) return 0;
        for (unsigned k = 0; k < 32; ++k) idx_ptr[s][k] = 0;
    }

    host_base = (uint8_t *)(uintptr_t)host_addr;
    for (unsigned i = 0; i < RING; ++i) {
        readback[i] = (volatile u32 *)(host_base + CB_SIZE + RB_OFFSET + i * RB_STRIDE);
        if (cellGcmAddressToOffset((void *)readback[i], &readback_offset[i]) != 0) return 0;
        for (unsigned k = 0; k < RT_PIXELS; ++k) readback[i][k] = 0xfff100f1u;
    }
    host_base += CB_SIZE;
    for (unsigned s = 0; s < 2; ++s) {
        u32 base = 0;
        if (cellGcmAddressToOffset(host_base + SLOT_OFFSET + s * SLOT_STRIDE, &base) != 0) return 0;
        off_seg[s] = base + OFF_SEG; off_vtx[s] = base + OFF_VERTEX; off_inst[s] = base + OFF_INST;
        volatile u32 *g = slot_w(s, OFF_GUARD);
        for (unsigned k = 0; k < GUARD_WORDS; ++k) g[k] = RT_RETURN_WORD;
    }
#ifdef RETIRE_SEG_PAYLOAD
    {
        u32 base = 0;
        if (cellGcmAddressToOffset(host_base + SLOT_OFFSET + 2u * SLOT_STRIDE, &base) != 0) return 0;
        off_decoy = base + OFF_INST;
        init_decoy();
    }
#endif
    sync_mem();

    u32 vpsize = 0, fpsize = 0;
    vpo = (CGprogram)vpshader_vpo; fpo = (CGprogram)fpshader_fpo;
    cellGcmCgInitProgram(vpo); cellGcmCgInitProgram(fpo);
    cellGcmCgGetUCode(vpo, &vp_ucode, &vpsize);
    void *fp_blob; cellGcmCgGetUCode(fpo, &fp_blob, &fpsize);
    void *fp_copy = local_align(64, fpsize);
    memcpy(fp_copy, fp_blob, fpsize);
    if (cellGcmAddressToOffset(fp_copy, &fp_offset) != 0) return 0;
    static const char *const names[6] = { "in_position", "in_tint", "in_place", "in_color", "in_mul", "in_add" };
    int idx[6];
    for (unsigned i = 0; i < 6; ++i) {
        CGparameter p = cellGcmCgGetNamedParameter(vpo, names[i]);
        if (!p) { printf("vertex program parameter %s missing\n", names[i]); return 0; }
        idx[i] = (int)cellGcmCgGetParameterResource(vpo, p) - CG_ATTR0;
    }
    idx_pos = idx[0]; idx_tint = idx[1];
    for (unsigned a = 0; a < 4; ++a) idx_inst[a] = idx[2 + a];
    printf("attributes: position %d tint %d instance %d %d %d %d\n", idx_pos, idx_tint,
           idx_inst[0], idx_inst[1], idx_inst[2], idx_inst[3]);
    /* The instance rows must sit on attributes 9..12 and the mesh below. */
    for (unsigned a = 0; a < 4; ++a)
        if (idx_inst[a] != 9 + (int)a) { puts("instance attributes are not 9..12"); return 0; }
    if (idx_pos < 0 || idx_pos > 8 || idx_tint < 0 || idx_tint > 8) { puts("mesh attribute out of range"); return 0; }
    return 1;
}

static int write_receipt(uint64_t run_id, const char *verdict)
{
    char tmp[160]; snprintf(tmp, sizeof tmp, "%s.tmp", receipt_path);
    FILE *f = fopen(tmp, "wb"); if (!f) return 0;
    int ok = fprintf(f,
        "sample=%s run=%016llx arm=%s label=%s variant=%s frames_requested=%u frames_submitted=%u "
        "frames_verified=%u bad_frames=%u bad_pixels=%u poison_coloured_frames=%u stale_frames=%u "
        "first_bad=%d hang=%d image_ok=%d verdict=%s receipt=complete\n",
        SAMPLE_NAME, (unsigned long long)run_id, ARM_NAME, LABEL_KIND, VARIANT, (unsigned)RETIRE_FRAMES,
        submitted, next_verify, bad_frames, bad_pixels, poison_frames, stale_frames,
        first_bad == ~0u ? -1 : (int)first_bad, hang, image_fail ? 0 : ((hang && !saved_first) ? 2 : 1), verdict) > 0;
    if (ok) ok = fprintf(f,
        "ordering poisons=%u poison_before_check=%u poison_after_check=%u observe_to_poison_max_us=%u "
        "lag_polls=%u early_visible=%u early_confirmed=%u\n",
        poisons, poison_before_check, poison_after_check, observe_to_poison_max_us,
        lag_polls, early_visible, early_confirmed) > 0;
#ifdef RETIRE_SEG_PAYLOAD
    if (ok) ok = fprintf(f, "payload words_min=%u words_max=%u headers_untouched=%d limit=%u\n",
        payload_min == ~0u ? 0u : payload_min, payload_max, payload_struct_bad ? 0 : 1, (unsigned)SEG_WORDS) > 0;
#endif
#ifdef RETIRE_DIAG
    if (ok) {
        ok = fprintf(f, "frames bad_bitmap=") > 0;
        for (unsigned k = 0; ok && k < (RETIRE_FRAMES + 7) / 8; ++k) ok = fprintf(f, "%02x", (unsigned)bad_bits[k]) > 0;
        if (ok) ok = fprintf(f, " clean_count=%u clean_list=", clean_count) > 0;
        if (ok && clean_listed == 0) ok = fprintf(f, "none") > 0;
        for (unsigned k = 0; ok && k < clean_listed; ++k) ok = fprintf(f, k ? ",%u" : "%u", clean_list[k]) > 0;
        if (ok) ok = fprintf(f, "\n") > 0;
    }
    if (ok && clean_frame == ~0u) ok = fprintf(f, "diag none\n") > 0;
    if (ok && clean_frame != ~0u) {
        unsigned c = clean_frame;
        ok = fprintf(f, "diag frame=%u orig=", c) > 0;
        for (unsigned k = 0; ok && k < 8; ++k) ok = fprintf(f, k ? ",%08x" : "%08x", (unsigned)diag_orig[c][k]) > 0;
        if (ok) ok = fprintf(f, " planned=") > 0;
        for (unsigned k = 0; ok && k < 8; ++k) ok = fprintf(f, k ? ",%08x" : "%08x", (unsigned)diag_plan[c][k]) > 0;
        if (ok) ok = fprintf(f, " observed=") > 0;
        for (unsigned k = 0; ok && k < 8; ++k) ok = fprintf(f, k ? ",%08x" : "%08x", (unsigned)diag_obs[c][k]) > 0;
#ifdef RETIRE_SEG_PRE
        if (ok) ok = fprintf(f, " patch_kind=prepublish") > 0;
#else
        if (ok) ok = fprintf(f, " patch_kind=inplace") > 0;
#endif
        static const char *const gap_names[3] = { "ok", "clock_regressed", "saturated" };
        if (ok) ok = fprintf(f, " label_at_patch=0x%08x label_first=0x%08x label_polls=%u gap_us=%u gap_status=%s prepare_to_publish_us=%u\n",
            (unsigned)diag_lab_patch[c], (unsigned)diag_lab_first[c], (unsigned)diag_polls[c], (unsigned)diag_gap_us[c],
            gap_names[diag_gap_status[c] > 2 ? 2 : diag_gap_status[c]], (unsigned)diag_prep_us[c]) > 0;
    }
#endif
    if (ok && hang) ok = fprintf(f, "hang frame=%u kind=%s what=\"%s\" seen=0x%08x want=0x%08x\n",
        hang_frame, hang_kind, hang_what, (unsigned)hang_seen, (unsigned)hang_want) > 0;
#ifdef RETIRE_DIAG
    if (ok) ok = fprintf(f, "images first=%s bad=%s clean=%s\n", saved_first ? image_first : "none", saved_bad ? image_bad : "none",
        saved_clean ? image_clean : "none") > 0;
#else
    if (ok) ok = fprintf(f, "images first=%s bad=%s\n", saved_first ? image_first : "none", saved_bad ? image_bad : "none") > 0;
#endif
    ok = close_file(f, ok);
    if (ok && rename(tmp, receipt_path) != 0) ok = 0;
    if (!ok) unlink(tmp);
    return ok;
}

/* Record the poison-before-check frontier for frame f after its poison. */
static void record_frontier(unsigned f, uint64_t t_first, uint64_t t_done)
{
    ++poisons;
    if (*label_ptr(LABEL_CHK + (f & 3u)) == chk_value(f) + 1u) ++poison_after_check;
    else ++poison_before_check;
    uint64_t d = t_done >= t_first ? t_done - t_first : 0;
    if (d > observe_to_poison_max_us) observe_to_poison_max_us = (unsigned)d;
}

/* Arm-specific work after frame f is submitted.  Ends by releasing the
 * frame's copy with the release label. */
static int after_submit(unsigned f)
{
    unsigned s = f & 1u;
    uint64_t t0, t1;
#if RETIRE_ARM == 0
    /* Positive: observe the use label, then poison at once. */
    if (*label_ptr(LABEL_USE + s) != use_value(f)) ++lag_polls;
    if (!wait_label(LABEL_USE + s, use_value(f), "use label (pos)", f)) return 0;
    t0 = now_us();
    poison_slot(s, 1);
    t1 = now_us();
#elif RETIRE_ARM == 1
    /* Negative: poison first, while the GPU may still be reading, then wait
     * for the label so the slot is only rewritten after the use retired. */
    t0 = now_us();
    poison_slot(s, 1);
    t1 = now_us();
    if (*label_ptr(LABEL_USE + s) != use_value(f)) ++early_confirmed; else ++early_visible;
    if (!wait_label(LABEL_USE + s, use_value(f), "use label (neg)", f)) return 0;
#else
    /* Control: the GPU is stalled at the gate; poison the data, release. */
#ifdef RETIRE_DIAG
    diag_f = f;
#ifndef RETIRE_SEG_PRE
    diag_lab_patch[f] = *label_ptr(LABEL_USE + s);     /* just before the in-place patch */
#endif
#endif
    t0 = now_us();
    poison_slot(s, 0);
    t1 = now_us();
    *label_ptr(LABEL_GATE) = gate_value(f);
    sync_mem();
#ifdef RETIRE_DIAG
    {
        /* Published patch visible to gate release, as a checked interval. */
        uint64_t rel = now_us(), pd = diag_patch_done_us[f];
        if (rel < pd) { diag_gap_status[f] = 1; diag_gap_us[f] = 0; }
        else if (rel - pd > 0xffffffffull) { diag_gap_status[f] = 2; diag_gap_us[f] = 0xffffffffu; }
        else { diag_gap_status[f] = 0; diag_gap_us[f] = (u32)(rel - pd); }
    }
#endif
    if (!wait_label(LABEL_USE + s, use_value(f), "use label (ctl)", f)) return 0;
#ifdef RETIRE_DIAG
    diag_lab_first[f] = wl_first_seen;
    diag_polls[f] = wl_spins;
#endif
#endif
    record_frontier(f, t0, t1);
    *label_ptr(LABEL_REL) = rel_value(f);    /* releases the idle and copy */
    sync_mem();
    return 1;
}

int main(void)
{
    printf(SAMPLE_NAME ": label retirement test, %u frames, label=" LABEL_KIND "\n", (unsigned)RETIRE_FRAMES);
    uint64_t run_id = (uint64_t)sys_time_get_system_time();
    snprintf(receipt_path, sizeof receipt_path, "/dev_hdd0/tmp/" SAMPLE_NAME "-%016llx.txt", (unsigned long long)run_id);
    snprintf(image_first, sizeof image_first, "/dev_hdd0/tmp/" SAMPLE_NAME "-%016llx-first.ppm", (unsigned long long)run_id);
    snprintf(image_bad, sizeof image_bad, "/dev_hdd0/tmp/" SAMPLE_NAME "-%016llx-bad.ppm", (unsigned long long)run_id);
#ifdef RETIRE_DIAG
    snprintf(image_clean, sizeof image_clean, "/dev_hdd0/tmp/" SAMPLE_NAME "-%016llx-clean.ppm", (unsigned long long)run_id);
#endif

    sys_addr_t host = 0;
    if (gcm_host_buffer_alloc(HOST_SIZE, &host) != 0) { puts("host buffer failed"); return 2; }
    if (cellGcmInit(CB_SIZE, HOST_SIZE, (void *)(uintptr_t)host) != 0) { puts("cellGcmInit failed"); return 2; }
    CellGcmContextData *ctx = CELL_GCM_CURRENT;
    if (!init_resources((u32)host)) { puts("resource init failed"); return 2; }
    retire_build_classes(classes);

    /* Self-check: the largest segment fits and walks clean. */
    {
        u32 tmp[SEG_WORDS];
        unsigned used = build_segment(tmp, SEG_WORDS - 4u, 0, 3);
        printf("segment words (8 instances): %u of %u, walk=%d\n", used, SEG_WORDS, retire_walk_segment(tmp, used));
        if (used == 0 || used > SEG_WORDS - 4u || retire_walk_segment(tmp, used) != 0) return 2;
        /* The CALL word the ring will carry: the offset with the CALL flag. */
        u32 cw[4];
        CellGcmContextData cc;
        cc.begin = cw; cc.end = cw + 4; cc.current = cw; cc.callback = NULL;
        cellGcmSetCallCommand(&cc, 0x12340u);
        printf("CALL word 0x%08x (%u words)\n", (unsigned)cw[0], (unsigned)(cc.current - cw));
        if (cc.current - cw != 1 || cw[0] != (0x12340u | 2u)) return 2;
    }

    for (unsigned i = 0; i < 2; ++i) *label_ptr(LABEL_USE + i) = 0;
    for (unsigned i = 0; i < RING; ++i) *label_ptr(LABEL_CHK + i) = 0;
    *label_ptr(LABEL_GATE) = 0;
    *label_ptr(LABEL_REL) = 0;
    *label_ptr(LABEL_FINAL) = 0;
    sync_mem();
    cellGcmCgUploadInternalConsts(ctx, vpo);

    uint64_t t_start = now_us();
    for (unsigned f = 0; f < RETIRE_FRAMES && !hang; ++f) {
        if (f >= RING && !verify_upto(f - RING, 1)) break;
        if (!write_slot(f & 1u, f)) { puts("segment build failed"); return 2; }
        submit_frame(ctx, f);
        ++submitted;                         /* counts even if what follows fails */
        if (!after_submit(f)) break;
        if (!verify_upto(f > 2 ? f - 2 : 0, 0)) break;
        if ((f % 250u) == 249u)
            printf("frame %u: verified %u bad %u\n", f + 1u, next_verify, bad_frames);
    }
    if (!hang && !verify_upto(RETIRE_FRAMES - 1u, 1)) { /* hang recorded */ }
    if (!hang) {
        /* End-of-run fence, with the same deadline (replaces cellGcmFinish). */
        cellGcmSetWriteBackEndLabel(ctx, LABEL_FINAL, 0xf1f1f1f1u);
        cellGcmFlush(ctx);
        wait_label(LABEL_FINAL, 0xf1f1f1f1u, "final fence", submitted);
    }
    uint64_t elapsed = now_us() - t_start;
    printf("done: submitted %u verified %u bad %u hang %d in %llu ms\n", submitted, next_verify, bad_frames, hang,
           (unsigned long long)(elapsed / 1000u));

    const char *verdict;
    int pass = 0;
    int complete = !hang && next_verify == RETIRE_FRAMES && submitted == RETIRE_FRAMES;
    int images_missing = !hang && (!saved_first || (first_bad != ~0u && !saved_bad));
    if (images_missing) image_fail = 1;
#ifdef RETIRE_SEG_PAYLOAD
    if (payload_struct_bad) image_fail = 1;     /* the structure check failed: invalid evidence */
#endif
    /* A publication or image failure invalidates every outcome, a hang
     * included.  Otherwise a hang is INCOMPLETE data, never a result. */
    if (image_fail) verdict = "INVALID-EVIDENCE";
    else if (hang) verdict = "INCOMPLETE";
#if RETIRE_ARM == 0
    else { pass = complete && bad_frames == 0; verdict = pass ? "POSITIVE-CLEAN" : "POSITIVE-FAIL"; }
#elif RETIRE_ARM == 1
    else { pass = complete && bad_frames > 0; verdict = pass ? "NEGATIVE-CORRUPTION-OBSERVED" : "NEGATIVE-UNEXERCISED"; }
#else
    else { pass = complete && bad_frames == RETIRE_FRAMES; verdict = pass ? "DETECTOR-OK" : "DETECTOR-WEAK"; }
#endif
    int wrote = write_receipt(run_id, verdict);
    printf(SAMPLE_NAME ": %s receipt=%s\n", verdict, wrote ? receipt_path : "FAILED");
    /* Exit status: 0 for POSITIVE-CLEAN, NEGATIVE-CORRUPTION-OBSERVED and
     * DETECTOR-OK; 1 for a reported test failure with a written receipt
     * (POSITIVE-FAIL, NEGATIVE-UNEXERCISED, DETECTOR-WEAK, INCOMPLETE);
     * 2 for invalid evidence, a receipt that could not be written, or a
     * setup failure.  Anything else seen by a runner is a loader failure. */
    if (!wrote || image_fail) return 2;
    return pass ? 0 : 1;
}

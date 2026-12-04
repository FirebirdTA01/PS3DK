/* gcm-spu-words (PPU side): GPU-free equivalence of the SPU GCM writers.
 *
 * The SPU program (spu/main.c) builds every case of cases.h in local store
 * and puts the words, their counts, its canary checks and the callback /
 * refusal matrix result to `res`.  The PPU builds the same cases in its own
 * 128-byte aligned buffer and compares word for word.  Nothing is sent to
 * the GPU.
 *
 * Prints, per run:
 *   GCMSPU_IMAGE load-hash=<hash of the SPU image's loaded segments> segments=<n>
 *   GCMSPU_OK cases=6 words=<total> matrix=16
 * or GCMSPU_FAIL with the first difference.  The ILP32 and LP64 selves embed
 * SPU images built from the same sources; their GCMSPU_IMAGE lines must be
 * equal (the same loaded code and data).
 *
 * The mutant self (GSW_MUTANT, built with an SPU image that changes one word)
 * prints GCMSPU_MUTANT_CAUGHT when the comparison finds the change, and
 * GCMSPU_MUTANT_MISSED when it does not.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/spu.h>
#include <cell/gcm.h>

#include "cases.h"
#include "result.h"
#include GSW_SPU_HEADER

static uint32_t ppu_buf[GSW_BUF_WORDS] __attribute__((aligned(128)));

static uint32_t fnv1a(uint32_t h, const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint32_t be16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }

/* Hash of what the SPU loads: each PT_LOAD segment's address and file
 * bytes (an ELF32 big-endian image).  The symbol table and other unloaded
 * sections are left out: they carry build-path details that differ between
 * two builds of the same program.  0 when the image is not a valid ELF. */
static uint32_t image_hash(const uint8_t *img, uint32_t size, uint32_t *nload)
{
    uint32_t h = 2166136261u;
    *nload = 0;
    if (size < 52 || img[0] != 0x7f || img[1] != 'E' || img[2] != 'L' || img[3] != 'F')
        return 0;
    uint32_t phoff = be32(img + 28), phentsize = be16(img + 42), phnum = be16(img + 44);
    for (uint32_t i = 0; i < phnum; ++i) {
        const uint8_t *ph = img + phoff + i * phentsize;
        if (phoff + (i + 1) * phentsize > size)
            return 0;
        if (be32(ph) != 1)           /* PT_LOAD */
            continue;
        uint32_t off = be32(ph + 4), vaddr = be32(ph + 8), filesz = be32(ph + 16);
        if (off > size || filesz > size - off)
            return 0;
        h = fnv1a(h, ph + 8, 4);      /* the load address */
        h = fnv1a(h, img + off, filesz);
        ++*nload;
        (void)vaddr;
    }
    return h;
}

static int run_spu(gsw_result *res)
{
    sysSpuImage image;
    u32 thread_id, group_id, cause = 0, status = 0;
    s32 exit_status = -1;
    sysSpuThreadArgument arg = { (u64)(uintptr_t)res, 0, 0, 0 };
    sysSpuThreadGroupAttribute grpattr = { .nsize = sizeof("gswgrp"), .name = "gswgrp", .type = 0 };
    sysSpuThreadAttribute attr = { .name = "gswthr", .nsize = sizeof("gswthr"), .option = SPU_THREAD_ATTR_NONE };

    if (sysSpuInitialize(6, 0) != 0
            || sysSpuImageImport(&image, GSW_SPU_IMAGE, 0) != 0
            || sysSpuThreadGroupCreate(&group_id, 1, 100, &grpattr) != 0
            || sysSpuThreadInitialize(&thread_id, group_id, 0, &image, &attr, &arg) != 0
            || sysSpuThreadGroupStart(group_id) != 0
            || sysSpuThreadGroupJoin(group_id, &cause, &status) != 0
            || sysSpuThreadGetExitStatus(thread_id, &exit_status) != 0) {
        printf("GCMSPU_FAIL spu thread setup\n");
        return 0;
    }
    sysSpuThreadGroupDestroy(group_id);
    sysSpuImageClose(&image);
    if (exit_status != 0) {
        printf("GCMSPU_FAIL spu exit status %d\n", (int)exit_status);
        return 0;
    }
    return 1;
}

#ifndef GSW_MUTANT   /* the mutant self reports only the word comparison */
static const char *const matrix_names[GSW_MATRIX_KINDS] = {
    "exact-fit", "one-short-null-cb", "one-short-refusing-cb", "one-short-relocating-cb",
    "cb-0-without-room", "empty-setup-null-cb", "empty-setup-relocating-cb", "invalid-setup-inputs",
};
#endif

int main(void)
{
    gsw_result *res = (gsw_result *)memalign(128, sizeof(gsw_result));
    if (!res) {
        printf("GCMSPU_FAIL no memory\n");
        return 0;
    }
    memset(res, 0, sizeof(*res));
    uint32_t nload = 0;
    uint32_t ih = image_hash((const uint8_t *)GSW_SPU_IMAGE, (uint32_t)GSW_SPU_IMAGE_SIZE, &nload);
    printf("GCMSPU_IMAGE load-hash=%08x segments=%u\n", (unsigned)ih, (unsigned)nload);
    if (ih == 0 || nload == 0) {
        printf("GCMSPU_FAIL embedded SPU image is not a loadable ELF\n");
        return 0;
    }
    if (!run_spu(res))
        return 0;
    if (res->done != GSW_DONE_MAGIC) {
        printf("GCMSPU_FAIL result block not filled (done=%08x)\n", (unsigned)res->done);
        return 0;
    }

    int bad = 0;
    uint32_t total = 0, first_case = 0, first_word = 0, spu_w = 0, ppu_w = 0;
    for (int k = 0; k < GSW_NCASES; ++k) {
        CellGcmContextData c;
        for (uint32_t i = 0; i < GSW_BUF_WORDS; ++i)
            ppu_buf[i] = GSW_CANARY;
        cellGcmSetupContextData(&c, ppu_buf, sizeof(ppu_buf), 0);
        gsw_run_case(k, &c);
        uint32_t used = (uint32_t)(c.current - c.begin);
        int ok = 1;
        if (used != res->c[k].count || used > GSW_MAX_WORDS) {
            printf("GCMSPU_DIFF case=%s count ppu=%u spu=%u\n", gsw_case_names[k],
                   (unsigned)used, (unsigned)res->c[k].count);
            ok = 0;
        } else {
            for (uint32_t i = 0; i < used; ++i)
                if (ppu_buf[i] != res->c[k].words[i]) {
                    if (!bad && ok) {
                        first_case = (uint32_t)k; first_word = i;
                        ppu_w = ppu_buf[i]; spu_w = res->c[k].words[i];
                    }
                    ok = 0;
                    break;
                }
        }
        if (!res->c[k].canary_ok) {
            printf("GCMSPU_DIFF case=%s spu canary overwritten\n", gsw_case_names[k]);
            ok = 0;
        }
        for (uint32_t i = used; i < GSW_BUF_WORDS; ++i)
            if (ppu_buf[i] != GSW_CANARY) {
                printf("GCMSPU_DIFF case=%s ppu canary overwritten at %u\n", gsw_case_names[k], (unsigned)i);
                ok = 0;
                break;
            }
        if (used == 0) {
            printf("GCMSPU_DIFF case=%s wrote nothing\n", gsw_case_names[k]);
            ok = 0;
        }
        if (!ok)
            ++bad;
        total += used;
    }

#ifdef GSW_MUTANT
    if (bad && first_case == 0)
        printf("GCMSPU_MUTANT_CAUGHT case=%s word=%u ppu=%08x spu=%08x\n", gsw_case_names[first_case],
               (unsigned)first_word, (unsigned)ppu_w, (unsigned)spu_w);
    else
        printf("GCMSPU_MUTANT_MISSED bad=%d words=%u\n", bad, (unsigned)total);
    return 0;
#else
    if (bad)
        printf("GCMSPU_DIFF first case=%s word=%u ppu=%08x spu=%08x\n", gsw_case_names[first_case],
               (unsigned)first_word, (unsigned)ppu_w, (unsigned)spu_w);
    for (int w = 0; w < 2; ++w)
        for (int kind = 0; kind < GSW_MATRIX_KINDS; ++kind)
            if (res->matrix_fail & (1u << (w * 16 + kind))) {
                printf("GCMSPU_DIFF matrix writer=%s case=%s\n", w ? "legacy-jump" : "native-clear-color",
                       matrix_names[kind]);
                ++bad;
            }
    if (bad)
        printf("GCMSPU_FAIL %d problem(s)\n", bad);
    else
        printf("GCMSPU_OK cases=%d words=%u matrix=%d\n", GSW_NCASES, (unsigned)total, 2 * GSW_MATRIX_KINDS);
    return 0;
#endif
}

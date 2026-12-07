/* libsnd3-1-host.c -- focused host regression controls for libsnd3 Batch 1:
 *   - HD3 parser (sdhd3.c): overflow-safe 64-bit bounds and extent checks for
 *     P3HD, P3PG, P3TN, and P3VA blocks, strides, index spans, and program
 *     record counts (including 32-bit wrap-around synthetic tables).
 *   - Request queue (queue.c): overflow-safe payload-size validation in both
 *     _cellSnd3QueReadQue and _cellSnd3QueAddQue (including 0xfffffff8..0xffffffff
 *     malformed sizes, verifying outputs stay untouched and malformed records
 *     drain cleanly instead of sticking as CELL_SND3_ERROR_PARAM).
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cell/snd3.h>

static uint32_t g_checks;
static uint32_t g_failures;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(cond)) {                                                        \
            ++g_failures;                                                     \
            fprintf(stderr, "libsnd3-1-host: FAIL [%u] %s\n",                 \
                    g_checks, (msg));                                         \
        }                                                                     \
    } while (0)

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static void build_valid_hd3(uint8_t buf[0x440])
{
    const uint32_t pg_off  = 0x040u;
    const uint32_t pg0_off = 0x260u;
    const uint32_t tn_off  = 0x280u;
    const uint32_t va_off  = 0x3e0u;
    uint32_t i;

    memset(buf, 0, 0x440u);

    /* P3HD */
    put_be32(buf + 0,  CELL_HD3_ID_COMMON_U32);
    put_be32(buf + 4,  56u);
    put_be32(buf + 8,  CELL_HD3_VERSION_1_0);
    put_be32(buf + 16, pg_off);
    put_be32(buf + 20, tn_off);
    put_be32(buf + 24, va_off);

    /* P3PG */
    put_be32(buf + pg_off + 0, CELL_HD3_ID_PROGRAM_U32);
    put_be32(buf + pg_off + 4, 560u);
    for (i = 0; i < CELL_HD3_MAX_PROGRAMS; ++i)
        put_be32(buf + pg_off + 32u + i * 4u, CELL_HD3_UNUSED_INDEX);
    put_be32(buf + pg_off + 32u + 0u, pg0_off);

    /* Program 0 -> 2 tones (24 bytes at 0x260..0x278) */
    put_be32(buf + pg0_off + 0,  2u);
    put_be32(buf + pg0_off + 16, 0u);
    put_be32(buf + pg0_off + 20, 1u);

    /* P3TN (2 tones at indices 0..1) */
    put_be32(buf + tn_off + 0,  CELL_HD3_ID_TONE_U32);
    put_be32(buf + tn_off + 4,  32u - 8u + 2u * (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(buf + tn_off + 8,  (uint32_t)sizeof(CellHd3ToneParamCtx));
    put_be32(buf + tn_off + 16, 0u);
    put_be32(buf + tn_off + 20, 1u);
    put_be32(buf + tn_off + 32u + 4, 64u);
    put_be32(buf + tn_off + 32u + (uint32_t)sizeof(CellHd3ToneParamCtx) + 4, 32u);

    /* P3VA (1 VAG at index 0) */
    put_be32(buf + va_off + 0,  CELL_HD3_ID_VAG_U32);
    put_be32(buf + va_off + 4,  32u - 8u + (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(buf + va_off + 8,  (uint32_t)sizeof(CellHd3VagParamCtx));
    put_be32(buf + va_off + 16, 0u);
    put_be32(buf + va_off + 20, 0u);
    put_be32(buf + va_off + 32u + 0, 0u);
    put_be32(buf + va_off + 32u + 4, 48000u);
    put_be32(buf + va_off + 32u + 8, 32u);
}

static void test_hd3_bounds_and_overflow(void)
{
    uint8_t img[0x440];
    const CellHd3ProgramParamCtx *pg_sentinel =
        (const CellHd3ProgramParamCtx *)(const void *)(img + 1);
    const CellHd3ToneParamCtx *tn_sentinel =
        (const CellHd3ToneParamCtx *)(const void *)(img + 2);
    const CellHd3VagParamCtx *va_sentinel =
        (const CellHd3VagParamCtx *)(const void *)(img + 3);
    const CellHd3ProgramParamCtx *pg;
    const CellHd3ToneParamCtx *tn;
    const CellHd3VagParamCtx *va;
    uint32_t ver;

    /* Baseline valid HD3 succeeds. */
    build_valid_hd3(img);
    ver = 0xdeadbeefu;
    pg = pg_sentinel;
    tn = tn_sentinel;
    va = va_sentinel;
    CHECK(_cellSnd3Sdhd3GetVersion(img, sizeof(img), &ver) == CELL_OK
          && ver == CELL_HD3_VERSION_1_0, "valid hd3 version");
    CHECK(_cellSnd3Sdhd3GetProgramParam(img, sizeof(img), 0u, &pg) == CELL_OK
          && pg == (const CellHd3ProgramParamCtx *)(const void *)(img + 0x260),
          "valid hd3 prog 0");
    CHECK(_cellSnd3Sdhd3GetToneParam(img, sizeof(img), 0u, &tn) == CELL_OK
          && tn == (const CellHd3ToneParamCtx *)(const void *)(img + 0x280 + 32),
          "valid hd3 tone 0");
    CHECK(_cellSnd3Sdhd3GetVagParam(img, sizeof(img), 0u, &va) == CELL_OK
          && va == (const CellHd3VagParamCtx *)(const void *)(img + 0x3e0 + 32),
          "valid hd3 vag 0");

    /* Truncated P3HD and wrapping P3HD attrSize (0xfffffff8 -> 8 + attrSize == 0 in 32-bit). */
    ver = 0x12345678u;
    CHECK(_cellSnd3Sdhd3GetVersion(img, 63u, &ver) == CELL_SND3_ERROR_FORMAT
          && ver == 0x12345678u, "p3hd truncated < 64 bytes");
    build_valid_hd3(img);
    put_be32(img + 4, 0xfffffff8u);
    CHECK(_cellSnd3Sdhd3GetVersion(img, sizeof(img), &ver) == CELL_SND3_ERROR_FORMAT
          && ver == 0x12345678u, "p3hd attrSize 0xfffffff8 wrap");
    build_valid_hd3(img);
    put_be32(img + 4, (uint32_t)sizeof(img)); /* 8 + sizeof(img) > sizeof(img) */
    CHECK(_cellSnd3Sdhd3GetVersion(img, sizeof(img), &ver) == CELL_SND3_ERROR_FORMAT
          && ver == 0x12345678u, "p3hd attrSize past hd3_size");

    /* Exact synthetic P3TN stride wrap: stride=0x80000000, low=0, high=2.
     * In 32-bit arithmetic (2 - 0) * 0x80000000 wraps to 0 (alias of index 0). */
    {
        uint8_t syn[256];
        memset(syn, 0, sizeof(syn));
        put_be32(syn + 0,  CELL_HD3_ID_COMMON_U32);
        put_be32(syn + 4,  56u);
        put_be32(syn + 8,  CELL_HD3_VERSION_1_0);
        put_be32(syn + 20, 64u); /* tn_off = 64 -> elem 0 would be at offset 96 */
        put_be32(syn + 64 + 0,  CELL_HD3_ID_TONE_U32);
        put_be32(syn + 64 + 4,  32u - 8u + (uint32_t)sizeof(CellHd3ToneParamCtx));
        put_be32(syn + 64 + 8,  0x80000000u);
        put_be32(syn + 64 + 16, 0u);
        put_be32(syn + 64 + 20, 2u);
        put_be32(syn + 64 + 32 + 4, 64u); /* plausible tone 0 at offset 96 */

        tn = tn_sentinel;
        CHECK(_cellSnd3Sdhd3GetToneParam(syn, sizeof(syn), 2u, &tn)
              == CELL_SND3_ERROR_FORMAT && tn == tn_sentinel,
              "p3tn stride 0x80000000 index 2 wrap rejected");
        tn = tn_sentinel;
        CHECK(_cellSnd3Sdhd3GetToneParam(syn, sizeof(syn), 0u, &tn)
              == CELL_SND3_ERROR_FORMAT && tn == tn_sentinel,
              "p3tn stride 0x80000000 table extent rejected even for index 0");
    }

    /* Synthetic P3VA stride wrap: stride=0x80000000, low=0, high=2. */
    {
        uint8_t syn[256];
        memset(syn, 0, sizeof(syn));
        put_be32(syn + 0,  CELL_HD3_ID_COMMON_U32);
        put_be32(syn + 4,  56u);
        put_be32(syn + 8,  CELL_HD3_VERSION_1_0);
        put_be32(syn + 24, 64u);
        put_be32(syn + 64 + 0,  CELL_HD3_ID_VAG_U32);
        put_be32(syn + 64 + 4,  32u - 8u + (uint32_t)sizeof(CellHd3VagParamCtx));
        put_be32(syn + 64 + 8,  0x80000000u);
        put_be32(syn + 64 + 16, 0u);
        put_be32(syn + 64 + 20, 2u);
        put_be32(syn + 64 + 32 + 4, 48000u);

        va = va_sentinel;
        CHECK(_cellSnd3Sdhd3GetVagParam(syn, sizeof(syn), 2u, &va)
              == CELL_SND3_ERROR_FORMAT && va == va_sentinel,
              "p3va stride 0x80000000 index 2 wrap rejected");
        va = va_sentinel;
        CHECK(_cellSnd3Sdhd3GetVagParam(syn, sizeof(syn), 0u, &va)
              == CELL_SND3_ERROR_FORMAT && va == va_sentinel,
              "p3va stride 0x80000000 table extent rejected");
    }

    /* P3TN huge index span (low=0, high=0xffffffff) and attrSize=0xfffffff8 wrap. */
    build_valid_hd3(img);
    put_be32(img + 0x280 + 20, 0xffffffffu);
    tn = tn_sentinel;
    CHECK(_cellSnd3Sdhd3GetToneParam(img, sizeof(img), 0u, &tn)
          == CELL_SND3_ERROR_FORMAT && tn == tn_sentinel,
          "p3tn low=0 high=0xffffffff span rejected");

    build_valid_hd3(img);
    put_be32(img + 0x280 + 4, 0xfffffff8u);
    tn = tn_sentinel;
    CHECK(_cellSnd3Sdhd3GetToneParam(img, sizeof(img), 0u, &tn)
          == CELL_SND3_ERROR_FORMAT && tn == tn_sentinel,
          "p3tn attrSize 0xfffffff8 wrap rejected");

    /* P3TN truncated buffer (1 byte short of tone block end). */
    build_valid_hd3(img);
    tn = tn_sentinel;
    CHECK(_cellSnd3Sdhd3GetToneParam(img, 0x280u + 32u + 2u * sizeof(CellHd3ToneParamCtx) - 1u,
                                     1u, &tn) == CELL_SND3_ERROR_FORMAT
          && tn == tn_sentinel, "p3tn truncated hd3_size rejected");

    /* P3VA attrSize wrap and 1-byte-short buffer. */
    build_valid_hd3(img);
    put_be32(img + 0x3e0 + 4, 0xfffffff8u);
    va = va_sentinel;
    CHECK(_cellSnd3Sdhd3GetVagParam(img, sizeof(img), 0u, &va)
          == CELL_SND3_ERROR_FORMAT && va == va_sentinel,
          "p3va attrSize 0xfffffff8 wrap rejected");

    build_valid_hd3(img);
    va = va_sentinel;
    CHECK(_cellSnd3Sdhd3GetVagParam(img, 0x3e0u + 32u + sizeof(CellHd3VagParamCtx) - 1u,
                                    0u, &va) == CELL_SND3_ERROR_FORMAT
          && va == va_sentinel, "p3va truncated hd3_size rejected");

    /* P3PG malformed offsets and wrapping toneParamCtx_count. */
    build_valid_hd3(img);
    put_be32(img + 0x040 + 4, 0xfffffff8u);
    pg = pg_sentinel;
    CHECK(_cellSnd3Sdhd3GetProgramParam(img, sizeof(img), 0u, &pg)
          == CELL_SND3_ERROR_FORMAT && pg == pg_sentinel,
          "p3pg attrSize 0xfffffff8 wrap rejected");

    /* P3PG entry_off pointing inside P3PG header (< pg_off + 544). */
    build_valid_hd3(img);
    put_be32(img + 0x040 + 32u, 0x040u);
    pg = pg_sentinel;
    CHECK(_cellSnd3Sdhd3GetProgramParam(img, sizeof(img), 0u, &pg)
          == CELL_SND3_ERROR_FORMAT && pg == pg_sentinel,
          "p3pg entry_off overlapping header rejected");

    /* P3PG entry_off past P3PG block end. */
    build_valid_hd3(img);
    put_be32(img + 0x040 + 32u, 0x280u);
    pg = pg_sentinel;
    CHECK(_cellSnd3Sdhd3GetProgramParam(img, sizeof(img), 0u, &pg)
          == CELL_SND3_ERROR_FORMAT && pg == pg_sentinel,
          "p3pg entry_off past block end rejected");

    /* P3PG toneParamCtx_count = 0x40000000 (4 * count wraps to 0 in 32-bit). */
    build_valid_hd3(img);
    put_be32(img + 0x260 + 0, 0x40000000u);
    pg = pg_sentinel;
    CHECK(_cellSnd3Sdhd3GetProgramParam(img, sizeof(img), 0u, &pg)
          == CELL_SND3_ERROR_FORMAT && pg == pg_sentinel,
          "p3pg toneParamCtx_count 0x40000000 wrap rejected");

    /* P3PG toneParamCtx_count = 3 (needs 28 bytes, only 24 left in P3PG block). */
    build_valid_hd3(img);
    put_be32(img + 0x260 + 0, 3u);
    pg = pg_sentinel;
    CHECK(_cellSnd3Sdhd3GetProgramParam(img, sizeof(img), 0u, &pg)
          == CELL_SND3_ERROR_FORMAT && pg == pg_sentinel,
          "p3pg toneParamCtx_count exceeding block end rejected");

    /* attr_offset pointing past hd3_size or overlapping P3HD. */
    build_valid_hd3(img);
    put_be32(img + 16, 0xffffff00u);
    pg = pg_sentinel;
    CHECK(_cellSnd3Sdhd3GetProgramParam(img, sizeof(img), 0u, &pg)
          == CELL_SND3_ERROR_FORMAT && pg == pg_sentinel,
          "p3pg attr_offset out of bounds rejected");

    build_valid_hd3(img);
    put_be32(img + 20, 32u); /* overlaps P3HD */
    tn = tn_sentinel;
    CHECK(_cellSnd3Sdhd3GetToneParam(img, sizeof(img), 0u, &tn)
          == CELL_SND3_ERROR_FORMAT && tn == tn_sentinel,
          "p3tn attr_offset overlapping P3HD rejected");
}

static void test_queue_malformed_sizes(void)
{
    static const uint32_t bad_sizes[] = {
        0xfffffff8u, /* exact 8 + align4(payload_size) == 0 wrap */
        0xfffffff9u,
        0xfffffffcu,
        0xfffffffdu,
        0xffffffffu,
        0x80000000u,
        5u,          /* 1 byte larger than remaining 4 bytes in 12-byte record */
        8u           /* exceeds remaining 4 bytes */
    };
    uint8_t q0[64], q1[64];
    CellSnd3RequestQueueCtx ctx;
    uint32_t i;

    ctx.frontQueue     = q0;
    ctx.frontQueueSize = sizeof(q0);
    ctx.rearQueue      = q1;
    ctx.rearQueueSize  = sizeof(q1);

    for (i = 0; i < (uint32_t)(sizeof(bad_sizes) / sizeof(bad_sizes[0])); ++i) {
        uint32_t payload = 0x11223344u;
        uint32_t cmd = 0xa5a5a5a5u;
        uint32_t out_sz = 0x5a5a5a5au;
        uint8_t out_buf[16];
        uint8_t expected_buf[16];
        uint32_t corrupt_size = bad_sizes[i];
        int32_t rc;

        memset(q0, 0, sizeof(q0));
        memset(q1, 0, sizeof(q1));
        memset(out_buf, 0xcc, sizeof(out_buf));
        memset(expected_buf, 0xcc, sizeof(expected_buf));

        CHECK(_cellSnd3QueBindRequestQue(&ctx) == CELL_OK, "bind for malformed test");
        CHECK(_cellSnd3QueAddQue(0x77u, &payload, sizeof(payload)) == CELL_OK,
              "add seed record");
        CHECK(_cellSnd3QueChangeActiveQue() == CELL_OK, "swap for malformed test");

        /* Corrupt the framed header's payload_size in the active read buffer (q0). */
        memcpy(q0 + 4, &corrupt_size, sizeof(corrupt_size));

        rc = _cellSnd3QueReadQue(&cmd, out_buf, sizeof(out_buf), &out_sz);
        CHECK(rc == CELL_SND3_ERROR_FORMAT,
              "malformed payload_size returns CELL_SND3_ERROR_FORMAT");
        CHECK(cmd == 0xa5a5a5a5u && out_sz == 0x5a5a5a5au
              && memcmp(out_buf, expected_buf, sizeof(out_buf)) == 0,
              "malformed ReadQue leaves caller outputs unchanged");
        CHECK(_cellSnd3QueCheckQue() == 0u,
              "malformed ReadQue drains pending count");
        CHECK(_cellSnd3QueReadQue(&cmd, out_buf, sizeof(out_buf), &out_sz) == 1,
              "subsequent ReadQue returns empty (not stuck as PARAM)");
        CHECK(_cellSnd3QueUnbindRequestQue() == CELL_OK, "unbind after malformed test");
    }

    /* AddQue wrapping payload sizes must return REQUESTQUEFULL without corrupting queue. */
    {
        static const uint32_t wrap_add[] = {
            0xfffffff8u, 0xfffffff9u, 0xfffffffcu, 0xffffffffu, 0x80000000u
        };
        uint32_t val = 0x33445566u, cmd = 0, out_sz = 0, got = 0;

        CHECK(_cellSnd3QueBindRequestQue(&ctx) == CELL_OK, "bind for add wrap test");
        for (i = 0; i < (uint32_t)(sizeof(wrap_add) / sizeof(wrap_add[0])); ++i) {
            CHECK(_cellSnd3QueAddQue(1u, &val, wrap_add[i])
                  == CELL_SND3_ERROR_REQUESTQUEFULL,
                  "AddQue wrapping size rejected with REQUESTQUEFULL");
        }
        /* Valid command after rejected wrapping attempts still succeeds cleanly. */
        CHECK(_cellSnd3QueAddQue(42u, &val, sizeof(val)) == CELL_OK,
              "AddQue valid record after wrap rejections");
        CHECK(_cellSnd3QueChangeActiveQue() == CELL_OK, "swap after wrap rejections");
        CHECK(_cellSnd3QueReadQue(&cmd, &got, sizeof(got), &out_sz) == CELL_OK
              && cmd == 42u && out_sz == sizeof(val) && got == val,
              "ReadQue recovers valid record after AddQue wrap rejections");
        CHECK(_cellSnd3QueUnbindRequestQue() == CELL_OK, "unbind after add wrap test");
    }
}

int main(void)
{
    test_hd3_bounds_and_overflow();
    test_queue_malformed_sizes();

    if (g_failures == 0) {
        printf("SND3_1_HOST_OK checks=%u\n", g_checks);
        return 0;
    }
    fprintf(stderr, "SND3_1_HOST_FAIL checks=%u failures=%u\n",
            g_checks, g_failures);
    return 1;
}

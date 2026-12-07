/*
 * hello-spurs-hash - verify libmd5SPURS and libsha1SPURS against PPU libmd5
 * and libsha1 on a SPURS Taskset2.
 *
 * Covers:
 *   - Empty (0-byte), "abc", and ~70 KB multi-chunk payloads with uneven
 *     boundary sizes (1, 15, 16, 17, 63, 64, 65, 128, 4097, 65537 bytes)
 *   - Auto-allocated (queue=NULL, event=NULL) and caller-provided 128B-aligned
 *     CellSpursQueue / CellSpursEventFlag objects
 *   - Default (0 -> 2 KB), small (64 B), and maximum (16 KB) spu_dma_buffer_size
 *   - Exact-length digest DMA (canary byte check past 16 B MD5 / 20 B SHA-1)
 *   - Documented argument/alignment/state error returns
 *
 * Prints HASH_SPURS_OK on full agreement, or HASH_SPURS_FAIL <case>.
 */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <sys/process.h>
#include <sys/spu_thread_group.h>
#include <cell/spurs.h>
#include <cell/hash/libmd5.h>
#include <cell/hash/libsha1.h>
#include <cell/hash/libmd5SPURS.h>
#include <cell/hash/libsha1SPURS.h>
#include <spu_printf.h>

#include "spurs_teardown.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define EA(p) ((uint64_t)(uintptr_t)(p))

static const unsigned int kNumSpu            = 4;
static const int          kPpuThreadPriority = 2;
static const int          kSpuThreadPriority = 100;
static const int          kSpuPrintfPriority = 999;

static const unsigned int kChunkSizes[] = {
    1u, 15u, 16u, 17u, 63u, 64u, 65u, 128u, 4097u, 65537u
};
static const unsigned int kTotalLen =
    1u + 15u + 16u + 17u + 63u + 64u + 65u + 128u + 4097u + 65537u;

alignas(128) static unsigned char g_payload[70016];
alignas(128) static unsigned char g_chunk_buf[2][65552];
alignas(128) static unsigned char g_digest_buf[64];
alignas(128) static CellSpursQueue     g_user_queue;
alignas(128) static CellSpursEventFlag g_user_event;

static SpursHashRunState g_run = { 0, 0, 0, 0 };

static void fail_case(const char *name, const char *detail, int rc)
{
    std::printf("HASH_SPURS_FAIL %s (%s rc=0x%08x)\n", name, detail, (unsigned)rc);
    ++g_run.fails;
}

static void init_payload(void)
{
    uint32_t x = 0x48415348u;
    for (unsigned int i = 0; i < kTotalLen; ++i) {
        x = x * 1103515245u + 12345u;
        g_payload[i] = (unsigned char)(x >> 16);
    }
}

static bool init_spurs(cell::Spurs::Spurs2 *spurs)
{
    cell::Spurs::SpursAttribute attr;
    int rc = cell::Spurs::SpursAttribute::initialize(
        &attr, kNumSpu, kSpuThreadPriority, kPpuThreadPriority, false);
    if (rc) { fail_case("spurs_init", "SpursAttribute::initialize", rc); return false; }

    rc = attr.setNamePrefix("HashSP", 6);
    if (rc) { fail_case("spurs_init", "setNamePrefix", rc); return false; }

    rc = attr.setSpuThreadGroupType(SYS_SPU_THREAD_GROUP_TYPE_EXCLUSIVE_NON_CONTEXT);
    if (rc) { fail_case("spurs_init", "setSpuThreadGroupType", rc); return false; }

    rc = attr.enableSpuPrintfIfAvailable();
    if (rc) { fail_case("spurs_init", "enableSpuPrintfIfAvailable", rc); return false; }

    rc = cell::Spurs::Spurs2::initialize(spurs, &attr);
    if (rc) { fail_case("spurs_init", "Spurs2::initialize", rc); return false; }
    return true;
}

static int end_md5_cb(void *ctx)
{
    CellMd5SpuInstance *md5 = static_cast<CellMd5SpuInstance *>(ctx);
    return cellMd5SpuEndTask2(md5, EA(g_digest_buf));
}

static int end_sha1_cb(void *ctx)
{
    CellSha1SpuInstance *sha1 = static_cast<CellSha1SpuInstance *>(ctx);
    return cellSha1SpuEndTask2(sha1, EA(g_digest_buf));
}

static SpursHashCaseStatus check_md5_case(const char *label,
                                          CellSpursTaskset2 *ts2,
                                          CellSpursQueue *q,
                                          CellSpursEventFlag *ev,
                                          int dma_buf_size,
                                          const unsigned char *data,
                                          unsigned int len,
                                          bool multi_chunk,
                                          bool zero_chunks)
{
    unsigned char want[CELL_MD5_DIGEST_SIZE];
    static CellMd5SpuInstance inst;
    bool step_ok = true;
    int rc;

    ++g_run.cases;
    std::memset(&inst, 0, sizeof(inst));
    cellMd5Digest(data, len, want);
    std::memset(g_digest_buf, 0xA5, sizeof(g_digest_buf));

    rc = cellMd5SpuCreateTask2(&inst, ts2, q, ev, 4, dma_buf_size);
    if (rc != CELL_OK) {
        fail_case(label, "CreateTask2", rc);
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus cst = spurs_hash_handle_create_failure(
            end_md5_cb, &inst, (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (cst == SPURS_HASH_CASE_UNJOINED)
            fail_case(label, "CreateTask2 cleanup", cleanup_rc);
        return cst;
    }

    if (zero_chunks) {
        /* No ProcessData calls at all; EndTask2 directly hashes empty input. */
    } else if (!multi_chunk) {
        if (len > 0u)
            std::memcpy(g_chunk_buf[0], data, len);
        rc = cellMd5SpuProcessData(&inst, EA(g_chunk_buf[0]), len, 1u << 0, 0);
        if (rc != CELL_OK) {
            fail_case(label, "ProcessData(wait=0)", rc);
            step_ok = false;
        } else {
            /* Exercise non-blocking CheckStatus(wait=0) before blocking wait. */
            rc = cellMd5SpuCheckStatus(&inst, 1u << 0, 0);
            if (rc != CELL_OK) {
                rc = cellMd5SpuCheckStatus(&inst, 1u << 0, 1);
                if (rc != CELL_OK) {
                    fail_case(label, "CheckStatus", rc);
                    step_ok = false;
                }
            }
        }
    } else {
        unsigned int off = 0u;
        bool in_flight[2] = { false, false };
        const unsigned int nchunks = (unsigned int)(sizeof(kChunkSizes) / sizeof(kChunkSizes[0]));
        for (unsigned int ci = 0; ci < nchunks && step_ok; ++ci) {
            unsigned int slot = ci & 1u;
            uint16_t flag = (uint16_t)(1u << slot);
            if (in_flight[slot]) {
                rc = cellMd5SpuCheckStatus(&inst, flag, 1);
                if (rc != CELL_OK) { fail_case(label, "CheckStatus(refill)", rc); step_ok = false; break; }
                in_flight[slot] = false;
            }
            unsigned int n = kChunkSizes[ci];
            std::memcpy(g_chunk_buf[slot], data + off, n);
            off += n;
            rc = cellMd5SpuProcessData(&inst, EA(g_chunk_buf[slot]), n, flag, 1);
            if (rc != CELL_OK) { fail_case(label, "ProcessData(stream)", rc); step_ok = false; break; }
            in_flight[slot] = true;
        }
        for (unsigned int slot = 0; slot < 2u && step_ok; ++slot) {
            if (in_flight[slot]) {
                rc = cellMd5SpuCheckStatus(&inst, (uint16_t)(1u << slot), 1);
                if (rc != CELL_OK) { fail_case(label, "CheckStatus(drain)", rc); step_ok = false; break; }
            }
        }
    }

    rc = cellMd5SpuEndTask2(&inst, EA(g_digest_buf));
    if (rc != CELL_OK) {
        fail_case(label, "EndTask2", rc);
        return SPURS_HASH_CASE_UNJOINED;
    }
    if (!step_ok)
        return SPURS_HASH_CASE_FAIL;

    if (std::memcmp(g_digest_buf, want, CELL_MD5_DIGEST_SIZE) != 0) {
        fail_case(label, "digest mismatch", -1);
        return SPURS_HASH_CASE_FAIL;
    }
    if (g_digest_buf[CELL_MD5_DIGEST_SIZE] != 0xA5) {
        fail_case(label, "digest overwrote canary", -2);
        return SPURS_HASH_CASE_FAIL;
    }

    /* Post-EndTask2 calls must report INVALID_STATE. */
    if (cellMd5SpuProcessData(&inst, EA(g_chunk_buf[0]), 16u, 1u, 1) != (int)CELL_ERROR_HASH_INVALID_STATE ||
        cellMd5SpuCheckStatus(&inst, 1u, 0) != (int)CELL_ERROR_HASH_INVALID_STATE ||
        cellMd5SpuEndTask2(&inst, EA(g_digest_buf)) != (int)CELL_ERROR_HASH_INVALID_STATE) {
        fail_case(label, "post-end state check", -3);
        return SPURS_HASH_CASE_FAIL;
    }
    std::printf("  ok   %s (len=%u dma=%d)\n", label, len, dma_buf_size);
    return SPURS_HASH_CASE_OK;
}

static SpursHashCaseStatus check_sha1_case(const char *label,
                                           CellSpursTaskset2 *ts2,
                                           CellSpursQueue *q,
                                           CellSpursEventFlag *ev,
                                           int dma_buf_size,
                                           const unsigned char *data,
                                           unsigned int len,
                                           bool multi_chunk,
                                           bool zero_chunks)
{
    unsigned char want[CELL_SHA1_DIGEST_SIZE];
    static CellSha1SpuInstance inst;
    bool step_ok = true;
    int rc;

    ++g_run.cases;
    std::memset(&inst, 0, sizeof(inst));
    cellSha1Digest(data, len, want);
    std::memset(g_digest_buf, 0x5A, sizeof(g_digest_buf));

    rc = cellSha1SpuCreateTask2(&inst, ts2, q, ev, 4, dma_buf_size);
    if (rc != CELL_OK) {
        fail_case(label, "CreateTask2", rc);
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus cst = spurs_hash_handle_create_failure(
            end_sha1_cb, &inst, (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (cst == SPURS_HASH_CASE_UNJOINED)
            fail_case(label, "CreateTask2 cleanup", cleanup_rc);
        return cst;
    }

    if (zero_chunks) {
        /* No ProcessData calls at all; EndTask2 directly hashes empty input. */
    } else if (!multi_chunk) {
        if (len > 0u)
            std::memcpy(g_chunk_buf[0], data, len);
        rc = cellSha1SpuProcessData(&inst, EA(g_chunk_buf[0]), len, 1u << 0, 0);
        if (rc != CELL_OK) {
            fail_case(label, "ProcessData(wait=0)", rc);
            step_ok = false;
        } else {
            rc = cellSha1SpuCheckStatus(&inst, 1u << 0, 0);
            if (rc != CELL_OK) {
                rc = cellSha1SpuCheckStatus(&inst, 1u << 0, 1);
                if (rc != CELL_OK) {
                    fail_case(label, "CheckStatus", rc);
                    step_ok = false;
                }
            }
        }
    } else {
        unsigned int off = 0u;
        bool in_flight[2] = { false, false };
        const unsigned int nchunks = (unsigned int)(sizeof(kChunkSizes) / sizeof(kChunkSizes[0]));
        for (unsigned int ci = 0; ci < nchunks && step_ok; ++ci) {
            unsigned int slot = ci & 1u;
            uint16_t flag = (uint16_t)(1u << slot);
            if (in_flight[slot]) {
                rc = cellSha1SpuCheckStatus(&inst, flag, 1);
                if (rc != CELL_OK) { fail_case(label, "CheckStatus(refill)", rc); step_ok = false; break; }
                in_flight[slot] = false;
            }
            unsigned int n = kChunkSizes[ci];
            std::memcpy(g_chunk_buf[slot], data + off, n);
            off += n;
            rc = cellSha1SpuProcessData(&inst, EA(g_chunk_buf[slot]), n, flag, 1);
            if (rc != CELL_OK) { fail_case(label, "ProcessData(stream)", rc); step_ok = false; break; }
            in_flight[slot] = true;
        }
        for (unsigned int slot = 0; slot < 2u && step_ok; ++slot) {
            if (in_flight[slot]) {
                rc = cellSha1SpuCheckStatus(&inst, (uint16_t)(1u << slot), 1);
                if (rc != CELL_OK) { fail_case(label, "CheckStatus(drain)", rc); step_ok = false; break; }
            }
        }
    }

    rc = cellSha1SpuEndTask2(&inst, EA(g_digest_buf));
    if (rc != CELL_OK) {
        fail_case(label, "EndTask2", rc);
        return SPURS_HASH_CASE_UNJOINED;
    }
    if (!step_ok)
        return SPURS_HASH_CASE_FAIL;

    if (std::memcmp(g_digest_buf, want, CELL_SHA1_DIGEST_SIZE) != 0) {
        fail_case(label, "digest mismatch", -1);
        return SPURS_HASH_CASE_FAIL;
    }
    if (g_digest_buf[CELL_SHA1_DIGEST_SIZE] != 0x5A) {
        fail_case(label, "digest overwrote canary", -2);
        return SPURS_HASH_CASE_FAIL;
    }

    if (cellSha1SpuProcessData(&inst, EA(g_chunk_buf[0]), 16u, 1u, 1) != (int)CELL_ERROR_HASH_INVALID_STATE ||
        cellSha1SpuCheckStatus(&inst, 1u, 0) != (int)CELL_ERROR_HASH_INVALID_STATE ||
        cellSha1SpuEndTask2(&inst, EA(g_digest_buf)) != (int)CELL_ERROR_HASH_INVALID_STATE) {
        fail_case(label, "post-end state check", -3);
        return SPURS_HASH_CASE_FAIL;
    }
    std::printf("  ok   %s (len=%u dma=%d)\n", label, len, dma_buf_size);
    return SPURS_HASH_CASE_OK;
}

static SpursHashCaseStatus check_error_paths(CellSpursTaskset2 *ts2)
{
    static CellMd5SpuInstance md5;
    static CellSha1SpuInstance sha1;
    int rc;
    int end_rc = CELL_OK;
    int validation_failed = 0;

    ++g_run.cases;
    std::memset(&md5, 0, sizeof(md5));
    std::memset(&sha1, 0, sizeof(sha1));
    CellSpursQueue *bad_q = reinterpret_cast<CellSpursQueue *>(
        reinterpret_cast<uintptr_t>(&g_user_queue) + 16u);
    CellSpursEventFlag *bad_ev = reinterpret_cast<CellSpursEventFlag *>(
        reinterpret_cast<uintptr_t>(&g_user_event) + 16u);

    if ((rc = cellMd5SpuCreateTask2(nullptr, ts2, nullptr, nullptr, 4, 0)) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        (rc = cellMd5SpuCreateTask2(&md5, nullptr, nullptr, nullptr, 4, 0)) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        (rc = cellMd5SpuCreateTask2(&md5, ts2, bad_q, nullptr, 4, 0)) != (int)CELL_ERROR_HASH_INVALID_ALIGN ||
        (rc = cellMd5SpuCreateTask2(&md5, ts2, nullptr, bad_ev, 4, 0)) != (int)CELL_ERROR_HASH_INVALID_ALIGN ||
        (rc = cellMd5SpuCreateTask2(&md5, ts2, nullptr, nullptr, 4, 17)) != (int)CELL_ERROR_HASH_INVALID_BUFFER_SIZE ||
        (rc = cellMd5SpuCreateTask2(&md5, ts2, nullptr, nullptr, 4, 16400)) != (int)CELL_ERROR_HASH_INVALID_BUFFER_SIZE ||
        (rc = cellSha1SpuCreateTask2(&sha1, ts2, nullptr, nullptr, 4, -16)) != (int)CELL_ERROR_HASH_INVALID_BUFFER_SIZE) {
        fail_case("error_paths", "CreateTask2 validation", rc);
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus s_md5 = spurs_hash_handle_create_failure(
            end_md5_cb, &md5, (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (s_md5 == SPURS_HASH_CASE_UNJOINED) {
            fail_case("error_paths", "md5 validation cleanup", cleanup_rc);
            return SPURS_HASH_CASE_UNJOINED;
        }
        SpursHashCaseStatus s_sha1 = spurs_hash_handle_create_failure(
            end_sha1_cb, &sha1, (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (s_sha1 == SPURS_HASH_CASE_UNJOINED) {
            fail_case("error_paths", "sha1 validation cleanup", cleanup_rc);
            return SPURS_HASH_CASE_UNJOINED;
        }
        return SPURS_HASH_CASE_FAIL;
    }

    rc = cellSha1SpuCreateTask2(&sha1, ts2, nullptr, nullptr, 4, 0);
    if (rc != CELL_OK) {
        fail_case("error_paths", "sha1 create", rc);
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus cst = spurs_hash_handle_create_failure(
            end_sha1_cb, &sha1, (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (cst == SPURS_HASH_CASE_UNJOINED)
            fail_case("error_paths", "sha1 create cleanup", cleanup_rc);
        return cst;
    }

    if ((rc = cellSha1SpuProcessData(&sha1, 0u, 16u, 1u, 1)) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        (rc = cellSha1SpuProcessData(&sha1, EA(g_chunk_buf[0]) + 1u, 16u, 1u, 1)) != (int)CELL_ERROR_HASH_INVALID_ALIGN ||
        (rc = cellSha1SpuEndTask2(&sha1, 0u)) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        (rc = cellSha1SpuEndTask2(&sha1, EA(g_digest_buf) + 4u)) != (int)CELL_ERROR_HASH_INVALID_ALIGN) {
        fail_case("error_paths", "ProcessData/EndTask2 validation", rc);
        validation_failed = 1;
    }

    SpursHashCaseStatus st = spurs_hash_end_validation_task(
        validation_failed, end_sha1_cb, &sha1, &end_rc);
    if (st == SPURS_HASH_CASE_UNJOINED) {
        fail_case("error_paths", "sha1 cleanup EndTask2", end_rc);
        return SPURS_HASH_CASE_UNJOINED;
    }
    if (st != SPURS_HASH_CASE_OK)
        return st;

    std::printf("  ok   error_paths\n");
    return SPURS_HASH_CASE_OK;
}

typedef struct SampleCaseSpec {
    int                  kind; /* 0 = md5, 1 = sha1, 2 = error_paths */
    const char          *label;
    CellSpursQueue      *q;
    CellSpursEventFlag  *ev;
    int                  dma_buf_size;
    const unsigned char *data;
    unsigned int         len;
    bool                 multi_chunk;
    bool                 zero_chunks;
} SampleCaseSpec;

typedef struct SampleRunCtx {
    CellSpursTaskset2    *ts2;
    const SampleCaseSpec *specs;
} SampleRunCtx;

static SpursHashCaseStatus dispatch_case(int idx, void *ctx)
{
    SampleRunCtx *rctx = static_cast<SampleRunCtx *>(ctx);
    const SampleCaseSpec &s = rctx->specs[idx];
    if (s.kind == 0)
        return check_md5_case(s.label, rctx->ts2, s.q, s.ev, s.dma_buf_size,
                              s.data, s.len, s.multi_chunk, s.zero_chunks);
    if (s.kind == 1)
        return check_sha1_case(s.label, rctx->ts2, s.q, s.ev, s.dma_buf_size,
                               s.data, s.len, s.multi_chunk, s.zero_chunks);
    return check_error_paths(rctx->ts2);
}

typedef struct SampleTeardownCtx {
    cell::Spurs::Spurs2   *spurs;
    cell::Spurs::Taskset2 *ts2;
} SampleTeardownCtx;

static int td_ts2_shutdown(void *ctx)
{
    return static_cast<SampleTeardownCtx *>(ctx)->ts2->shutdown();
}
static int td_ts2_join(void *ctx)
{
    return static_cast<SampleTeardownCtx *>(ctx)->ts2->join();
}
static void td_ts2_free(void *ctx)
{
    SampleTeardownCtx *t = static_cast<SampleTeardownCtx *>(ctx);
    std::free(t->ts2);
    t->ts2 = nullptr;
}
static int td_spurs_finalize(void *ctx)
{
    return static_cast<SampleTeardownCtx *>(ctx)->spurs->finalize();
}
static void td_spurs_delete(void *ctx)
{
    SampleTeardownCtx *t = static_cast<SampleTeardownCtx *>(ctx);
    delete t->spurs;
    t->spurs = nullptr;
}
static void td_spu_printf_fin(void *ctx)
{
    (void)ctx;
    spu_printf_finalize();
}

static const SpursHashTeardownOps kTeardownOps = {
    td_ts2_shutdown,
    td_ts2_join,
    td_ts2_free,
    td_spurs_finalize,
    td_spurs_delete,
    td_spu_printf_fin
};

int main(void)
{
    std::printf("hello-spurs-hash: MD5 + SHA-1 SPURS Task2 check\n");
    init_payload();

    int rc = spu_printf_initialize(kSpuPrintfPriority, 0);
    if (rc) std::printf("  spu_printf_initialize: %#x\n", rc);

    SampleTeardownCtx td_ctx = { nullptr, nullptr };
    SpursHashTeardownResult td_res;

    td_ctx.spurs = new cell::Spurs::Spurs2;
    if (!init_spurs(td_ctx.spurs)) {
        delete td_ctx.spurs;
        spu_printf_finalize();
        return 1;
    }

    td_ctx.ts2 = static_cast<cell::Spurs::Taskset2 *>(
        ::aligned_alloc(CELL_SPURS_TASKSET2_ALIGN, CELL_SPURS_TASKSET2_SIZE));
    if (!td_ctx.ts2) {
        fail_case("taskset2", "aligned_alloc", -1);
        spurs_hash_finalize_spurs_only(&kTeardownOps, &td_ctx, &td_res);
        if (td_res.rc != 0) fail_case("teardown", td_res.step, td_res.rc);
        return 1;
    }

    CellSpursTasksetAttribute2 tsAttr;
    cell::Spurs::TasksetAttribute2::initialize(&tsAttr);
    rc = cell::Spurs::Taskset2::create(td_ctx.spurs, td_ctx.ts2, &tsAttr);
    if (rc) {
        fail_case("taskset2", "Taskset2::create", rc);
        std::free(td_ctx.ts2);
        td_ctx.ts2 = nullptr;
        spurs_hash_finalize_spurs_only(&kTeardownOps, &td_ctx, &td_res);
        if (td_res.rc != 0) fail_case("teardown", td_res.step, td_res.rc);
        return 1;
    }

    static const unsigned char abc[3] = { 'a', 'b', 'c' };
    static const SampleCaseSpec kCases[] = {
        { 0, "md5_zero_chunks",       nullptr,       nullptr,       0,     abc,       0u,        false, true  },
        { 0, "md5_empty_auto",        nullptr,       nullptr,       0,     abc,       0u,        false, false },
        { 0, "md5_abc_auto",          nullptr,       nullptr,       0,     abc,       3u,        false, false },
        { 0, "md5_stream_auto_2k",    nullptr,       nullptr,       0,     g_payload, kTotalLen, true,  false },
        { 0, "md5_stream_user_64b",   &g_user_queue, &g_user_event, 64,    g_payload, kTotalLen, true,  false },
        { 0, "md5_stream_auto_16k",   nullptr,       nullptr,       16384, g_payload, kTotalLen, true,  false },
        { 1, "sha1_zero_chunks",      nullptr,       nullptr,       0,     abc,       0u,        false, true  },
        { 1, "sha1_empty_auto",       nullptr,       nullptr,       0,     abc,       0u,        false, false },
        { 1, "sha1_abc_auto",         nullptr,       nullptr,       0,     abc,       3u,        false, false },
        { 1, "sha1_stream_auto_2k",   nullptr,       nullptr,       0,     g_payload, kTotalLen, true,  false },
        { 1, "sha1_stream_user_64b",  &g_user_queue, &g_user_event, 64,    g_payload, kTotalLen, true,  false },
        { 1, "sha1_stream_auto_16k",  nullptr,       nullptr,       16384, g_payload, kTotalLen, true,  false },
        { 2, "error_paths",           nullptr,       nullptr,       0,     nullptr,   0u,        false, false }
    };

    SampleRunCtx run_ctx = { td_ctx.ts2, kCases };
    spurs_hash_run_cases(&g_run, (int)(sizeof(kCases) / sizeof(kCases[0])),
                         dispatch_case, &run_ctx);

    spurs_hash_teardown(&kTeardownOps, &td_ctx, g_run.unjoined_tasks, &td_res);
    if (td_res.rc != 0)
        fail_case("teardown", td_res.step, td_res.rc);

    if (g_run.fails != 0) {
        std::printf("HASH_SPURS_FAIL total=%d/%d\n", g_run.fails, g_run.cases);
        return 1;
    }

    std::printf("HASH_SPURS_OK cases=%d\n", g_run.cases);
    return 0;
}

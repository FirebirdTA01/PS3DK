/*
 * hello-spurs-hash - verify all six SPURS hash task libraries (MD5, SHA-1,
 * SHA-224, SHA-256, SHA-384, SHA-512) against PPU libhash on a SPURS Taskset2.
 *
 * Covers for all 6 algorithms:
 *   - Single-task API: zero-chunk, "abc" (non-blocking wait=0), and ~70 KB
 *     uneven multi-chunk streams with auto-allocated and caller-provided
 *     queue/event objects and 2 KB / 64 B / 16 KB SPU DMA buffers
 *   - Concurrent streaming API: 6 concurrent streams (2 SPURS tasks),
 *     GetStreamTaskStatus idle -> busy -> idle transitions, stream slot reuse
 *     for a second payload, and TerminateStreamingTasks
 *   - 64-stream max-concurrency pass (16 SPURS tasks, SHA-512)
 *   - Exact-length digest DMA canary checks (16, 20, 28, 32, 48, 64 bytes)
 *   - Documented argument, alignment, stream-id, and state error returns
 *
 * Prints HASH_SPURS_OK cases=38 on full agreement, or HASH_SPURS_FAIL <case>.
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
#include <cell/hash/libsha224.h>
#include <cell/hash/libsha256.h>
#include <cell/hash/libsha384.h>
#include <cell/hash/libsha512.h>
#include <cell/hash/libmd5SPURS.h>
#include <cell/hash/libsha1SPURS.h>
#include <cell/hash/libsha224SPURS.h>
#include <cell/hash/libsha256SPURS.h>
#include <cell/hash/libsha384SPURS.h>
#include <cell/hash/libsha512SPURS.h>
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
alignas(128) static unsigned char g_stream_buf[6][2][1024];
alignas(128) static unsigned char g_stream64_buf[64][1024];
alignas(128) static unsigned char g_digest_buf[128];
alignas(128) static unsigned char g_stream_digests[64][128];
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

template <typename Inst, typename StreamsInst>
struct HashAlgTraits {
    const char  *name;
    unsigned int digest_size;
    int (*ppu_digest)(const void *, unsigned int, unsigned char *);
    int (*create_task2)(Inst *, CellSpursTaskset2 *, CellSpursQueue *, CellSpursEventFlag *, int, int);
    int (*process_data)(Inst *, uint64_t, unsigned int, uint16_t, int);
    int (*check_status)(Inst *, uint16_t, int);
    int (*end_task2)(Inst *, uint64_t);
    int (*create_streams)(StreamsInst *, CellSpursTaskset2 *, uint32_t);
    int (*process_stream)(StreamsInst *, uint64_t, unsigned int, uint64_t, uint16_t, int);
    int (*check_stream)(StreamsInst *, uint16_t, uint64_t, int);
    int (*get_stream_status)(StreamsInst *, uint64_t, int *);
    int (*get_stream_result)(StreamsInst *, uint64_t, uint64_t);
    int (*terminate_streams)(StreamsInst *);
};

template <typename Inst, typename StreamsInst>
struct SingleCleanupCtx {
    const HashAlgTraits<Inst, StreamsInst> *alg;
    Inst *inst;
};

template <typename Inst, typename StreamsInst>
static int single_cleanup_cb(void *ctx)
{
    SingleCleanupCtx<Inst, StreamsInst> *c =
        static_cast<SingleCleanupCtx<Inst, StreamsInst> *>(ctx);
    return c->alg->end_task2(c->inst, EA(g_digest_buf));
}

template <typename Inst, typename StreamsInst>
struct StreamCleanupCtx {
    const HashAlgTraits<Inst, StreamsInst> *alg;
    StreamsInst *st;
};

template <typename Inst, typename StreamsInst>
static int stream_cleanup_cb(void *ctx)
{
    StreamCleanupCtx<Inst, StreamsInst> *c =
        static_cast<StreamCleanupCtx<Inst, StreamsInst> *>(ctx);
    return c->alg->terminate_streams(c->st);
}

template <typename Inst, typename StreamsInst>
static SpursHashCaseStatus run_single_case(const HashAlgTraits<Inst, StreamsInst> &alg,
                                           const char *suffix,
                                           CellSpursTaskset2 *ts2,
                                           CellSpursQueue *q,
                                           CellSpursEventFlag *ev,
                                           int dma_buf_size,
                                           const unsigned char *data,
                                           unsigned int len,
                                           bool multi_chunk,
                                           bool zero_chunks)
{
    char label[64];
    std::snprintf(label, sizeof(label), "%s_%s", alg.name, suffix);

    unsigned char want[64];
    static Inst inst;
    bool step_ok = true;
    int rc;

    ++g_run.cases;
    std::memset(&inst, 0, sizeof(inst));
    alg.ppu_digest(data, len, want);
    std::memset(g_digest_buf, 0xA5, sizeof(g_digest_buf));

    rc = alg.create_task2(&inst, ts2, q, ev, 4, dma_buf_size);
    if (rc != CELL_OK) {
        fail_case(label, "CreateTask2", rc);
        SingleCleanupCtx<Inst, StreamsInst> cctx = { &alg, &inst };
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus cst = spurs_hash_handle_create_failure(
            single_cleanup_cb<Inst, StreamsInst>, &cctx,
            (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (cst == SPURS_HASH_CASE_UNJOINED)
            fail_case(label, "CreateTask2 cleanup", cleanup_rc);
        return cst;
    }

    if (zero_chunks) {
        /* EndTask2 directly hashes 0 bytes. */
    } else if (!multi_chunk) {
        if (len > 0u)
            std::memcpy(g_chunk_buf[0], data, len);
        rc = alg.process_data(&inst, EA(g_chunk_buf[0]), len, 1u << 0, 0);
        if (rc != CELL_OK) {
            fail_case(label, "ProcessData(wait=0)", rc);
            step_ok = false;
        } else {
            rc = alg.check_status(&inst, 1u << 0, 0);
            if (rc != CELL_OK) {
                rc = alg.check_status(&inst, 1u << 0, 1);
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
                rc = alg.check_status(&inst, flag, 1);
                if (rc != CELL_OK) { fail_case(label, "CheckStatus(refill)", rc); step_ok = false; break; }
                in_flight[slot] = false;
            }
            unsigned int n = kChunkSizes[ci];
            std::memcpy(g_chunk_buf[slot], data + off, n);
            off += n;
            rc = alg.process_data(&inst, EA(g_chunk_buf[slot]), n, flag, 1);
            if (rc != CELL_OK) { fail_case(label, "ProcessData(stream)", rc); step_ok = false; break; }
            in_flight[slot] = true;
        }
        for (unsigned int slot = 0; slot < 2u && step_ok; ++slot) {
            if (in_flight[slot]) {
                rc = alg.check_status(&inst, (uint16_t)(1u << slot), 1);
                if (rc != CELL_OK) { fail_case(label, "CheckStatus(drain)", rc); step_ok = false; break; }
            }
        }
    }

    rc = alg.end_task2(&inst, EA(g_digest_buf));
    if (rc != CELL_OK) {
        fail_case(label, "EndTask2", rc);
        return SPURS_HASH_CASE_UNJOINED;
    }
    if (!step_ok)
        return SPURS_HASH_CASE_FAIL;

    if (std::memcmp(g_digest_buf, want, alg.digest_size) != 0) {
        fail_case(label, "digest mismatch", -1);
        return SPURS_HASH_CASE_FAIL;
    }
    if (g_digest_buf[alg.digest_size] != 0xA5) {
        fail_case(label, "digest overwrote canary", -2);
        return SPURS_HASH_CASE_FAIL;
    }
    if (alg.process_data(&inst, EA(g_chunk_buf[0]), 16u, 1u, 1) != (int)CELL_ERROR_HASH_INVALID_STATE ||
        alg.check_status(&inst, 1u, 0) != (int)CELL_ERROR_HASH_INVALID_STATE ||
        alg.end_task2(&inst, EA(g_digest_buf)) != (int)CELL_ERROR_HASH_INVALID_STATE) {
        fail_case(label, "post-end state check", -3);
        return SPURS_HASH_CASE_FAIL;
    }
    std::printf("  ok   %s (len=%u dma=%d)\n", label, len, dma_buf_size);
    return SPURS_HASH_CASE_OK;
}

template <typename Inst, typename StreamsInst>
static SpursHashCaseStatus run_streaming_case(const HashAlgTraits<Inst, StreamsInst> &alg,
                                              CellSpursTaskset2 *ts2)
{
    char label[64];
    std::snprintf(label, sizeof(label), "%s_streams_6", alg.name);

    static StreamsInst st;
    bool ok = true;
    int rc;

    ++g_run.cases;
    std::memset(&st, 0, sizeof(st));
    rc = alg.create_streams(&st, ts2, 6u);
    if (rc != CELL_OK) {
        fail_case(label, "CreateStreamingTasks", rc);
        StreamCleanupCtx<Inst, StreamsInst> cctx = { &alg, &st };
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus cst = spurs_hash_handle_create_failure(
            stream_cleanup_cb<Inst, StreamsInst>, &cctx,
            (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (cst == SPURS_HASH_CASE_UNJOINED)
            fail_case(label, "CreateStreamingTasks cleanup", cleanup_rc);
        return cst;
    }

    /* Pass 1: 6 concurrent streams (2 SPURS tasks), 2 chunks per stream. */
    const unsigned int len_a[6] = { 0u, 1u, 15u, 64u, 129u, 513u };
    const unsigned int len_b[6] = { 0u, 63u, 128u, 255u, 384u, 777u };

    for (unsigned int s = 0; s < 6u && ok; ++s) {
        int idle = 0;
        rc = alg.get_stream_status(&st, s, &idle);
        if (rc != CELL_OK || idle != 1) {
            fail_case(label, "initial GetStreamTaskStatus", rc ? rc : idle);
            ok = false;
            break;
        }
        unsigned int off = s * 2048u;
        if (len_a[s] > 0u)
            std::memcpy(g_stream_buf[s][0], g_payload + off, len_a[s]);
        if (len_b[s] > 0u)
            std::memcpy(g_stream_buf[s][1], g_payload + off + len_a[s], len_b[s]);

        rc = alg.process_stream(&st, EA(g_stream_buf[s][0]), len_a[s], s, 1u << 0, 1);
        if (rc != CELL_OK) { fail_case(label, "ProcessStreamData chunk 0", rc); ok = false; break; }
        rc = alg.process_stream(&st, EA(g_stream_buf[s][1]), len_b[s], s, 1u << 1, 1);
        if (rc != CELL_OK) { fail_case(label, "ProcessStreamData chunk 1", rc); ok = false; break; }

        rc = alg.get_stream_status(&st, s, &idle);
        if (rc != CELL_OK || idle != 0) {
            fail_case(label, "busy GetStreamTaskStatus", rc ? rc : idle);
            ok = false;
            break;
        }
    }

    for (unsigned int s = 0; s < 6u && ok; ++s) {
        rc = alg.check_stream(&st, (1u << 0) | (1u << 1), s, 1);
        if (rc != CELL_OK) { fail_case(label, "CheckStreamStatus", rc); ok = false; break; }

        std::memset(g_stream_digests[s], 0x5A, 128u);
        rc = alg.get_stream_result(&st, s, EA(g_stream_digests[s]));
        if (rc != CELL_OK) { fail_case(label, "GetStreamResult pass 1", rc); ok = false; break; }

        unsigned char want[64];
        alg.ppu_digest(g_payload + s * 2048u, len_a[s] + len_b[s], want);
        if (std::memcmp(g_stream_digests[s], want, alg.digest_size) != 0) {
            fail_case(label, "digest mismatch pass 1", (int)s);
            ok = false;
            break;
        }
        if (g_stream_digests[s][alg.digest_size] != 0x5A) {
            fail_case(label, "digest canary pass 1", (int)s);
            ok = false;
            break;
        }
        int idle = 0;
        rc = alg.get_stream_status(&st, s, &idle);
        if (rc != CELL_OK || idle != 1) {
            fail_case(label, "post-result idle status", rc ? rc : idle);
            ok = false;
            break;
        }
    }

    /* Pass 2: reuse all 6 idle stream slots for new distinct payloads. */
    for (unsigned int s = 0; s < 6u && ok; ++s) {
        unsigned int off = 20000u + s * 1024u;
        unsigned int len2 = 131u + s * 97u;
        std::memcpy(g_stream_buf[s][0], g_payload + off, len2);
        rc = alg.process_stream(&st, EA(g_stream_buf[s][0]), len2, s, 1u << 2, 1);
        if (rc != CELL_OK) { fail_case(label, "ProcessStreamData reuse", rc); ok = false; break; }
    }
    for (unsigned int s = 0; s < 6u && ok; ++s) {
        rc = alg.check_stream(&st, 1u << 2, s, 1);
        if (rc != CELL_OK) { fail_case(label, "CheckStreamStatus reuse", rc); ok = false; break; }

        std::memset(g_stream_digests[s], 0xC3, 128u);
        rc = alg.get_stream_result(&st, s, EA(g_stream_digests[s]));
        if (rc != CELL_OK) { fail_case(label, "GetStreamResult reuse", rc); ok = false; break; }

        unsigned char want[64];
        alg.ppu_digest(g_payload + 20000u + s * 1024u, 131u + s * 97u, want);
        if (std::memcmp(g_stream_digests[s], want, alg.digest_size) != 0) {
            fail_case(label, "digest mismatch reuse", (int)s);
            ok = false;
            break;
        }
        if (g_stream_digests[s][alg.digest_size] != 0xC3) {
            fail_case(label, "digest canary reuse", (int)s);
            ok = false;
            break;
        }
    }

    rc = alg.terminate_streams(&st);
    if (rc != CELL_OK) {
        fail_case(label, "TerminateStreamingTasks", rc);
        return SPURS_HASH_CASE_UNJOINED;
    }
    if (!ok)
        return SPURS_HASH_CASE_FAIL;

    if (alg.terminate_streams(&st) != (int)CELL_ERROR_HASH_INVALID_STATE) {
        fail_case(label, "double TerminateStreamingTasks", -4);
        return SPURS_HASH_CASE_FAIL;
    }
    std::printf("  ok   %s (6 streams x 2 passes)\n", label);
    return SPURS_HASH_CASE_OK;
}

template <typename Inst, typename StreamsInst>
static SpursHashCaseStatus dispatch_alg_subcase(const HashAlgTraits<Inst, StreamsInst> &alg,
                                                int sub,
                                                CellSpursTaskset2 *ts2)
{
    static const unsigned char abc[3] = { 'a', 'b', 'c' };
    switch (sub) {
    case 0: return run_single_case(alg, "zero_chunks",     ts2, nullptr,       nullptr,       0,     abc,       0u,        false, true);
    case 1: return run_single_case(alg, "abc_auto",        ts2, nullptr,       nullptr,       0,     abc,       3u,        false, false);
    case 2: return run_single_case(alg, "stream_auto_2k",  ts2, nullptr,       nullptr,       0,     g_payload, kTotalLen, true,  false);
    case 3: return run_single_case(alg, "stream_user_64b", ts2, &g_user_queue, &g_user_event, 64,    g_payload, kTotalLen, true,  false);
    case 4: return run_single_case(alg, "stream_auto_16k", ts2, nullptr,       nullptr,       16384, g_payload, kTotalLen, true,  false);
    default: return run_streaming_case(alg, ts2);
    }
}

static int end_md5_validation_cb(void *ctx)
{
    return cellMd5SpuEndTask2(static_cast<CellMd5SpuInstance *>(ctx), EA(g_digest_buf));
}

static int end_sha256_validation_cb(void *ctx)
{
    return cellSha256SpuEndTask2(static_cast<CellSha256SpuInstance *>(ctx), EA(g_digest_buf));
}

static int end_sha512_stream_validation_cb(void *ctx)
{
    return cellSha512SpuTerminateStreamingTasks(static_cast<CellSha512SpuStreamsInstance *>(ctx));
}

static SpursHashCaseStatus run_64_stream_stress(CellSpursTaskset2 *ts2)
{
    static CellSha512SpuStreamsInstance st64;
    bool ok = true;
    int rc;

    ++g_run.cases;
    std::memset(&st64, 0, sizeof(st64));
    rc = cellSha512SpuCreateStreamingTasks(&st64, ts2, 64u);
    if (rc != CELL_OK) {
        fail_case("sha512_streams_64", "CreateStreamingTasks(64)", rc);
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus cst = spurs_hash_handle_create_failure(
            end_sha512_stream_validation_cb, &st64,
            (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (cst == SPURS_HASH_CASE_UNJOINED)
            fail_case("sha512_streams_64", "CreateStreamingTasks(64) cleanup", cleanup_rc);
        return cst;
    }

    for (unsigned int s = 0; s < 64u && ok; ++s) {
        unsigned int len = (s * 15u) % 900u;
        if (len > 0u)
            std::memcpy(g_stream64_buf[s], g_payload + s * 64u, len);
        rc = cellSha512SpuProcessStreamData(&st64, EA(g_stream64_buf[s]), len, s, 1u, 1);
        if (rc != CELL_OK) { fail_case("sha512_streams_64", "ProcessStreamData", rc); ok = false; break; }
    }
    for (unsigned int s = 0; s < 64u && ok; ++s) {
        rc = cellSha512SpuCheckStreamStatus(&st64, 1u, s, 1);
        if (rc != CELL_OK) { fail_case("sha512_streams_64", "CheckStreamStatus", rc); ok = false; break; }
        std::memset(g_stream_digests[s], 0x3C, 128u);
        rc = cellSha512SpuGetStreamResult(&st64, s, EA(g_stream_digests[s]));
        if (rc != CELL_OK) { fail_case("sha512_streams_64", "GetStreamResult", rc); ok = false; break; }

        unsigned char want[CELL_SHA512_DIGEST_SIZE];
        unsigned int len = (s * 15u) % 900u;
        cellSha512Digest(g_payload + s * 64u, len, want);
        if (std::memcmp(g_stream_digests[s], want, CELL_SHA512_DIGEST_SIZE) != 0 ||
            g_stream_digests[s][CELL_SHA512_DIGEST_SIZE] != 0x3C) {
            fail_case("sha512_streams_64", "digest/canary mismatch", (int)s);
            ok = false;
            break;
        }
    }

    rc = cellSha512SpuTerminateStreamingTasks(&st64);
    if (rc != CELL_OK) {
        fail_case("sha512_streams_64", "TerminateStreamingTasks", rc);
        return SPURS_HASH_CASE_UNJOINED;
    }
    if (!ok)
        return SPURS_HASH_CASE_FAIL;
    std::printf("  ok   sha512_streams_64 (64 streams across 16 tasks)\n");
    return SPURS_HASH_CASE_OK;
}

static SpursHashCaseStatus check_error_paths(CellSpursTaskset2 *ts2)
{
    static CellMd5SpuInstance md5;
    static CellSha256SpuInstance sha256;
    static CellSha512SpuStreamsInstance st;
    int idle = 0;
    int rc;
    int end_rc = CELL_OK;

    ++g_run.cases;
    std::memset(&md5, 0, sizeof(md5));
    std::memset(&sha256, 0, sizeof(sha256));
    std::memset(&st, 0, sizeof(st));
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
        (rc = cellSha512SpuCreateStreamingTasks(nullptr, ts2, 4)) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        (rc = cellSha512SpuCreateStreamingTasks(&st, nullptr, 4)) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        (rc = cellSha512SpuCreateStreamingTasks(&st, ts2, 0)) != (int)CELL_ERROR_HASH_INVALID_STREAM_ID ||
        (rc = cellSha512SpuCreateStreamingTasks(&st, ts2, 65)) != (int)CELL_ERROR_HASH_INVALID_STREAM_ID) {
        fail_case("error_paths", "create validation", rc);
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus s_md5 = spurs_hash_handle_create_failure(
            end_md5_validation_cb, &md5,
            (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (s_md5 == SPURS_HASH_CASE_UNJOINED) {
            fail_case("error_paths", "md5 validation cleanup", cleanup_rc);
            return SPURS_HASH_CASE_UNJOINED;
        }
        SpursHashCaseStatus s_st = spurs_hash_handle_create_failure(
            end_sha512_stream_validation_cb, &st,
            (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (s_st == SPURS_HASH_CASE_UNJOINED) {
            fail_case("error_paths", "sha512 streaming validation cleanup", cleanup_rc);
            return SPURS_HASH_CASE_UNJOINED;
        }
        return SPURS_HASH_CASE_FAIL;
    }

    rc = cellSha256SpuCreateTask2(&sha256, ts2, nullptr, nullptr, 4, 0);
    if (rc != CELL_OK) {
        fail_case("error_paths", "sha256 create", rc);
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus cst = spurs_hash_handle_create_failure(
            end_sha256_validation_cb, &sha256,
            (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (cst == SPURS_HASH_CASE_UNJOINED)
            fail_case("error_paths", "sha256 create cleanup", cleanup_rc);
        return cst;
    }

    int single_bad = 0;
    if (cellSha256SpuProcessData(&sha256, 0u, 16u, 1u, 1) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        cellSha256SpuProcessData(&sha256, EA(g_chunk_buf[0]) + 1u, 16u, 1u, 1) != (int)CELL_ERROR_HASH_INVALID_ALIGN ||
        cellSha256SpuEndTask2(&sha256, 0u) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        cellSha256SpuEndTask2(&sha256, EA(g_digest_buf) + 4u) != (int)CELL_ERROR_HASH_INVALID_ALIGN) {
        fail_case("error_paths", "single-task validation", -1);
        single_bad = 1;
    }

    SpursHashCaseStatus s1 = spurs_hash_end_validation_task(
        single_bad, end_sha256_validation_cb, &sha256, &end_rc);
    if (s1 == SPURS_HASH_CASE_UNJOINED) {
        fail_case("error_paths", "sha256 cleanup EndTask2", end_rc);
        return SPURS_HASH_CASE_UNJOINED;
    }
    if (s1 != SPURS_HASH_CASE_OK)
        return s1;

    rc = cellSha512SpuCreateStreamingTasks(&st, ts2, 2u);
    if (rc != CELL_OK) {
        fail_case("error_paths", "sha512 streaming create", rc);
        int cleanup_rc = CELL_OK;
        SpursHashCaseStatus cst = spurs_hash_handle_create_failure(
            end_sha512_stream_validation_cb, &st,
            (int)CELL_ERROR_HASH_INVALID_STATE, 4, &cleanup_rc);
        if (cst == SPURS_HASH_CASE_UNJOINED)
            fail_case("error_paths", "sha512 streaming create cleanup", cleanup_rc);
        return cst;
    }

    int stream_bad = 0;
    if (cellSha512SpuProcessStreamData(&st, 0u, 16u, 0u, 1u, 1) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        cellSha512SpuProcessStreamData(&st, EA(g_chunk_buf[0]) + 2u, 16u, 0u, 1u, 1) != (int)CELL_ERROR_HASH_INVALID_ALIGN ||
        cellSha512SpuProcessStreamData(&st, EA(g_chunk_buf[0]), 16u, 2u, 1u, 1) != (int)CELL_ERROR_HASH_INVALID_STREAM_ID ||
        cellSha512SpuCheckStreamStatus(&st, 1u, 2u, 0) != (int)CELL_ERROR_HASH_INVALID_STREAM_ID ||
        cellSha512SpuGetStreamTaskStatus(&st, 0u, nullptr) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        cellSha512SpuGetStreamTaskStatus(&st, 2u, &idle) != (int)CELL_ERROR_HASH_INVALID_STREAM_ID ||
        cellSha512SpuGetStreamResult(&st, 0u, 0u) != (int)CELL_ERROR_HASH_NULL_POINTER ||
        cellSha512SpuGetStreamResult(&st, 0u, EA(g_digest_buf) + 8u) != (int)CELL_ERROR_HASH_INVALID_ALIGN ||
        cellSha512SpuGetStreamResult(&st, 2u, EA(g_digest_buf)) != (int)CELL_ERROR_HASH_INVALID_STREAM_ID) {
        fail_case("error_paths", "streaming validation", -2);
        stream_bad = 1;
    }

    SpursHashCaseStatus s2 = spurs_hash_end_validation_task(
        stream_bad, end_sha512_stream_validation_cb, &st, &end_rc);
    if (s2 == SPURS_HASH_CASE_UNJOINED) {
        fail_case("error_paths", "sha512 streaming cleanup terminate", end_rc);
        return SPURS_HASH_CASE_UNJOINED;
    }
    if (s2 != SPURS_HASH_CASE_OK)
        return s2;

    std::printf("  ok   error_paths\n");
    return SPURS_HASH_CASE_OK;
}

static const HashAlgTraits<CellMd5SpuInstance, CellMd5SpuStreamsInstance> kMd5Alg = {
    "md5", CELL_MD5_DIGEST_SIZE, cellMd5Digest,
    cellMd5SpuCreateTask2, cellMd5SpuProcessData, cellMd5SpuCheckStatus, cellMd5SpuEndTask2,
    cellMd5SpuCreateStreamingTasks, cellMd5SpuProcessStreamData, cellMd5SpuCheckStreamStatus,
    cellMd5SpuGetStreamTaskStatus, cellMd5SpuGetStreamResult, cellMd5SpuTerminateStreamingTasks
};
static const HashAlgTraits<CellSha1SpuInstance, CellSha1SpuStreamsInstance> kSha1Alg = {
    "sha1", CELL_SHA1_DIGEST_SIZE, cellSha1Digest,
    cellSha1SpuCreateTask2, cellSha1SpuProcessData, cellSha1SpuCheckStatus, cellSha1SpuEndTask2,
    cellSha1SpuCreateStreamingTasks, cellSha1SpuProcessStreamData, cellSha1SpuCheckStreamStatus,
    cellSha1SpuGetStreamTaskStatus, cellSha1SpuGetStreamResult, cellSha1SpuTerminateStreamingTasks
};
static const HashAlgTraits<CellSha224SpuInstance, CellSha224SpuStreamsInstance> kSha224Alg = {
    "sha224", CELL_SHA224_DIGEST_SIZE, cellSha224Digest,
    cellSha224SpuCreateTask2, cellSha224SpuProcessData, cellSha224SpuCheckStatus, cellSha224SpuEndTask2,
    cellSha224SpuCreateStreamingTasks, cellSha224SpuProcessStreamData, cellSha224SpuCheckStreamStatus,
    cellSha224SpuGetStreamTaskStatus, cellSha224SpuGetStreamResult, cellSha224SpuTerminateStreamingTasks
};
static const HashAlgTraits<CellSha256SpuInstance, CellSha256SpuStreamsInstance> kSha256Alg = {
    "sha256", CELL_SHA256_DIGEST_SIZE, cellSha256Digest,
    cellSha256SpuCreateTask2, cellSha256SpuProcessData, cellSha256SpuCheckStatus, cellSha256SpuEndTask2,
    cellSha256SpuCreateStreamingTasks, cellSha256SpuProcessStreamData, cellSha256SpuCheckStreamStatus,
    cellSha256SpuGetStreamTaskStatus, cellSha256SpuGetStreamResult, cellSha256SpuTerminateStreamingTasks
};
static const HashAlgTraits<CellSha384SpuInstance, CellSha384SpuStreamsInstance> kSha384Alg = {
    "sha384", CELL_SHA384_DIGEST_SIZE, cellSha384Digest,
    cellSha384SpuCreateTask2, cellSha384SpuProcessData, cellSha384SpuCheckStatus, cellSha384SpuEndTask2,
    cellSha384SpuCreateStreamingTasks, cellSha384SpuProcessStreamData, cellSha384SpuCheckStreamStatus,
    cellSha384SpuGetStreamTaskStatus, cellSha384SpuGetStreamResult, cellSha384SpuTerminateStreamingTasks
};
static const HashAlgTraits<CellSha512SpuInstance, CellSha512SpuStreamsInstance> kSha512Alg = {
    "sha512", CELL_SHA512_DIGEST_SIZE, cellSha512Digest,
    cellSha512SpuCreateTask2, cellSha512SpuProcessData, cellSha512SpuCheckStatus, cellSha512SpuEndTask2,
    cellSha512SpuCreateStreamingTasks, cellSha512SpuProcessStreamData, cellSha512SpuCheckStreamStatus,
    cellSha512SpuGetStreamTaskStatus, cellSha512SpuGetStreamResult, cellSha512SpuTerminateStreamingTasks
};

/* 6 algorithms x 6 cases (5 single + 1 6-stream) + 64-stream stress + error_paths = 38 */
static const int kTotalCases = 6 * 6 + 2;

static SpursHashCaseStatus dispatch_sample_case(int idx, void *ctx)
{
    CellSpursTaskset2 *ts2 = static_cast<CellSpursTaskset2 *>(ctx);
    if (idx < 36) {
        int alg = idx / 6;
        int sub = idx % 6;
        switch (alg) {
        case 0: return dispatch_alg_subcase(kMd5Alg,    sub, ts2);
        case 1: return dispatch_alg_subcase(kSha1Alg,   sub, ts2);
        case 2: return dispatch_alg_subcase(kSha224Alg, sub, ts2);
        case 3: return dispatch_alg_subcase(kSha256Alg, sub, ts2);
        case 4: return dispatch_alg_subcase(kSha384Alg, sub, ts2);
        default: return dispatch_alg_subcase(kSha512Alg, sub, ts2);
        }
    }
    if (idx == 36)
        return run_64_stream_stress(ts2);
    return check_error_paths(ts2);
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
    std::printf("hello-spurs-hash: MD5 + SHA-1/224/256/384/512 SPURS Task2 check\n");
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

    spurs_hash_run_cases(&g_run, kTotalCases, dispatch_sample_case, td_ctx.ts2);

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

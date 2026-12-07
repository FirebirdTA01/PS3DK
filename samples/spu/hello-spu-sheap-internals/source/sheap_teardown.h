/*
 * Pure C SPU thread-group teardown and exit-status verification helper for
 * samples/spu/hello-spu-sheap-internals.
 *
 * Enforces strict stop/terminate/join/release order:
 *   1. Initial GroupJoin.
 *      - If Join succeeds, the group is quiescent: query EVERY thread's exit
 *        status (before GroupDestroy), then release (GroupDestroy, and
 *        ImageClose only if GroupDestroy succeeded).
 *      - If Join fails, call GroupTerminate.  If Terminate fails, quiescence
 *        cannot be established: keep the group and image (do not Destroy or
 *        Close).  If Terminate succeeds, call GroupJoin again (rejoin).  If
 *        rejoin fails, quiescence still cannot be established: keep the group
 *        and image.  Only if rejoin succeeds is the group quiescent and
 *        eligible for GroupDestroy -> ImageClose.
 *   2. Every cleanup error (initial join failure, terminate/rejoin failure,
 *      exit-status query error, non-zero per-thread exit status, GroupDestroy
 *      failure, ImageClose failure) is surfaced into the verdict.
 *
 * Compiled on both PPU target and host unit test runner.
 */
#ifndef PS3TC_SHEAP_TEARDOWN_H
#define PS3TC_SHEAP_TEARDOWN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHEAP_TD_JOIN_ALL_THREADS_EXIT 0x0002u
#define SHEAP_TD_EXIT_STATUS_SENTINEL  ((int32_t)0x5a5a5a5a)

typedef struct SheapSpuTeardownOps {
    int (*group_join)(void *ctx, uint32_t *cause, uint32_t *status);
    int (*group_terminate)(void *ctx, uint32_t value);
    int (*thread_get_exit_status)(void *ctx, unsigned int thread_idx,
                                  int32_t *exit_status);
    int (*group_destroy)(void *ctx);
    int (*image_close)(void *ctx);
} SheapSpuTeardownOps;

typedef struct SheapSpuTeardownResult {
    int      join_called;
    int      join_rc;
    uint32_t cause;
    uint32_t status;

    int      terminate_called;
    int      terminate_rc;
    int      rejoin_called;
    int      rejoin_rc;

    int      quiescent;

    unsigned int exit_status_queries;
    int          exit_status_rc;
    unsigned int thread_exit_nonzero;

    int      destroy_called;
    int      destroy_rc;
    int      close_called;
    int      close_rc;

    int      cleanup_failures;
} SheapSpuTeardownResult;

static inline void sheap_spu_stop_and_release(
    const SheapSpuTeardownOps *ops,
    void *ctx,
    unsigned int num_threads,
    int32_t *out_thread_exits,
    SheapSpuTeardownResult *out)
{
    unsigned int i;
    int rc;

    out->join_called         = 0;
    out->join_rc             = 0;
    out->cause               = 0;
    out->status              = 0;
    out->terminate_called    = 0;
    out->terminate_rc        = 0;
    out->rejoin_called       = 0;
    out->rejoin_rc           = 0;
    out->quiescent           = 0;
    out->exit_status_queries = 0;
    out->exit_status_rc      = 0;
    out->thread_exit_nonzero = 0;
    out->destroy_called      = 0;
    out->destroy_rc          = 0;
    out->close_called        = 0;
    out->close_rc            = 0;
    out->cleanup_failures    = 0;

    /* 1. Initial join */
    out->join_called = 1;
    rc = ops->group_join(ctx, &out->cause, &out->status);
    out->join_rc = rc;

    if (rc == 0) {
        out->quiescent = 1;

        /* Query every thread's exit status before destroying the group. */
        for (i = 0; i < num_threads; ++i) {
            int32_t es = SHEAP_TD_EXIT_STATUS_SENTINEL;
            int erc = ops->thread_get_exit_status(ctx, i, &es);
            ++out->exit_status_queries;
            if (out_thread_exits != NULL)
                out_thread_exits[i] = es;
            if (erc != 0) {
                if (out->exit_status_rc == 0)
                    out->exit_status_rc = erc;
                ++out->cleanup_failures;
            } else if (es != 0) {
                ++out->thread_exit_nonzero;
            }
        }
    } else {
        /* Initial join failed: attempt Terminate -> Rejoin to establish
         * quiescence before touching group/image resources. */
        ++out->cleanup_failures;
        out->terminate_called = 1;
        out->terminate_rc = ops->group_terminate(ctx, 0u);
        if (out->terminate_rc == 0) {
            uint32_t rcause = 0, rstatus = 0;
            out->rejoin_called = 1;
            out->rejoin_rc = ops->group_join(ctx, &rcause, &rstatus);
            if (out->rejoin_rc == 0) {
                out->quiescent = 1;
            } else {
                ++out->cleanup_failures;
            }
        } else {
            ++out->cleanup_failures;
        }
    }

    /* 2. Release ONLY if the group is proven quiescent. */
    if (!out->quiescent)
        return;

    out->destroy_called = 1;
    out->destroy_rc = ops->group_destroy(ctx);
    if (out->destroy_rc != 0) {
        ++out->cleanup_failures;
        /* Keep image live if the group could not be destroyed. */
        return;
    }

    out->close_called = 1;
    out->close_rc = ops->image_close(ctx);
    if (out->close_rc != 0)
        ++out->cleanup_failures;
}

/* Returns 1 if the SPU run + per-thread exits + teardown all succeeded. */
static inline int sheap_spu_teardown_ok(const SheapSpuTeardownResult *td,
                                        unsigned int expected_threads)
{
    return td->quiescent &&
           td->join_called && td->join_rc == 0 &&
           td->cause == SHEAP_TD_JOIN_ALL_THREADS_EXIT &&
           td->status == 0 &&
           td->exit_status_queries == expected_threads &&
           td->exit_status_rc == 0 &&
           td->thread_exit_nonzero == 0 &&
           td->destroy_called && td->destroy_rc == 0 &&
           td->close_called && td->close_rc == 0 &&
           td->cleanup_failures == 0;
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SHEAP_TEARDOWN_H */

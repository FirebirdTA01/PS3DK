/*
 * Host unit test for samples/spu/hello-spu-sheap-internals/source/sheap_teardown.h.
 *
 * Covers fault controls for every teardown and exit-status path:
 *   1. Happy path: Join -> GetExitStatus -> Destroy -> Close (order "JEDC")
 *   2. Join failure + Terminate failure: skips Rejoin, Destroy, Close (keeps resources)
 *   3. Join failure + Terminate OK + Rejoin failure: skips Destroy, Close (keeps resources)
 *   4. Join failure + Terminate OK + Rejoin OK: releases (Destroy -> Close), verdict FAIL
 *   5. Good Join + Destroy=-6: skips Close, cleanup_failures > 0, verdict FAIL
 *   6. Good Join + Destroy=0 + Close=-7: cleanup_failures > 0, verdict FAIL
 *   7. Good Join + GetExitStatus error: releases, cleanup_failures > 0, verdict FAIL
 *   8. Good Join (group status=0) + non-zero thread exit status: verdict FAIL
 *   9. Multi-thread exit-status check: queries every thread, catches thread 1 failure
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../samples/spu/hello-spu-sheap-internals/source/sheap_teardown.h"

static int g_fails = 0;

static void check(int cond, const char *label)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", label);
        ++g_fails;
    }
}

typedef struct MockSpuCtx {
    int      join_rcs[2];
    int      join_idx;
    uint32_t join_cause;
    uint32_t join_status;
    int      terminate_rc;
    int      exit_query_rc[4];
    int32_t  exit_statuses[4];
    int      destroy_rc;
    int      close_rc;
    char     order[16];
    int      order_len;
} MockSpuCtx;

static int mock_join(void *vctx, uint32_t *cause, uint32_t *status)
{
    MockSpuCtx *m = (MockSpuCtx *)vctx;
    int idx = (m->join_idx < 2) ? m->join_idx : 1;
    int rc = m->join_rcs[idx];
    m->order[m->order_len++] = (m->join_idx == 0) ? 'J' : 'R';
    ++m->join_idx;
    if (rc == 0) {
        *cause  = m->join_cause;
        *status = m->join_status;
    }
    return rc;
}

static int mock_terminate(void *vctx, uint32_t value)
{
    MockSpuCtx *m = (MockSpuCtx *)vctx;
    (void)value;
    m->order[m->order_len++] = 'T';
    return m->terminate_rc;
}

static int mock_exit_status(void *vctx, unsigned int idx, int32_t *out)
{
    MockSpuCtx *m = (MockSpuCtx *)vctx;
    m->order[m->order_len++] = 'E';
    if (m->exit_query_rc[idx] == 0)
        *out = m->exit_statuses[idx];
    return m->exit_query_rc[idx];
}

static int mock_destroy(void *vctx)
{
    MockSpuCtx *m = (MockSpuCtx *)vctx;
    m->order[m->order_len++] = 'D';
    return m->destroy_rc;
}

static int mock_close(void *vctx)
{
    MockSpuCtx *m = (MockSpuCtx *)vctx;
    m->order[m->order_len++] = 'C';
    return m->close_rc;
}

static const SheapSpuTeardownOps kMockOps = {
    mock_join,
    mock_terminate,
    mock_exit_status,
    mock_destroy,
    mock_close,
};

static void init_mock(MockSpuCtx *m)
{
    memset(m, 0, sizeof(*m));
    m->join_cause = SHEAP_TD_JOIN_ALL_THREADS_EXIT;
}

int main(void)
{
    MockSpuCtx m;
    SheapSpuTeardownResult td;
    int32_t exits[4];

    /* 1. Happy path: J -> E -> D -> C */
    init_mock(&m);
    exits[0] = SHEAP_TD_EXIT_STATUS_SENTINEL;
    sheap_spu_stop_and_release(&kMockOps, &m, 1u, exits, &td);
    m.order[m.order_len] = '\0';
    check(strcmp(m.order, "JEDC") == 0, "happy path order JEDC");
    check(sheap_spu_teardown_ok(&td, 1u) && exits[0] == 0, "happy path verdict OK");

    /* 2. Join fails + Terminate fails -> no Rejoin, no Destroy, no Close (resources kept) */
    init_mock(&m);
    m.join_rcs[0]  = -1;
    m.terminate_rc = -2;
    sheap_spu_stop_and_release(&kMockOps, &m, 1u, exits, &td);
    m.order[m.order_len] = '\0';
    check(strcmp(m.order, "JT") == 0, "join+terminate fail order JT");
    check(!td.quiescent && !td.rejoin_called && !td.destroy_called &&
          !td.close_called && td.cleanup_failures == 2 &&
          !sheap_spu_teardown_ok(&td, 1u),
          "join+terminate fail preserves resources and fails verdict");

    /* 3. Join fails + Terminate OK + Rejoin fails -> no Destroy, no Close (resources kept) */
    init_mock(&m);
    m.join_rcs[0]  = -1;
    m.terminate_rc = 0;
    m.join_rcs[1]  = -3;
    sheap_spu_stop_and_release(&kMockOps, &m, 1u, exits, &td);
    m.order[m.order_len] = '\0';
    check(strcmp(m.order, "JTR") == 0, "join+rejoin fail order JTR");
    check(!td.quiescent && td.rejoin_called && td.rejoin_rc == -3 &&
          !td.destroy_called && !td.close_called && td.cleanup_failures == 2 &&
          !sheap_spu_teardown_ok(&td, 1u),
          "join+rejoin fail preserves resources and fails verdict");

    /* 4. Join fails + Terminate OK + Rejoin OK -> releases (D->C), still fails verdict */
    init_mock(&m);
    m.join_rcs[0]  = -1;
    m.terminate_rc = 0;
    m.join_rcs[1]  = 0;
    sheap_spu_stop_and_release(&kMockOps, &m, 1u, exits, &td);
    m.order[m.order_len] = '\0';
    check(strcmp(m.order, "JTRDC") == 0, "join fail + terminate + rejoin OK order JTRDC");
    check(td.quiescent && td.destroy_called && td.close_called &&
          td.cleanup_failures == 1 && !sheap_spu_teardown_ok(&td, 1u),
          "join fail recovered to quiescent still fails verdict");

    /* 5. Good Join + Destroy=-6 (and Close=-7 configured): Close skipped, verdict FAIL */
    init_mock(&m);
    m.destroy_rc = -6;
    m.close_rc   = -7;
    sheap_spu_stop_and_release(&kMockOps, &m, 1u, exits, &td);
    m.order[m.order_len] = '\0';
    check(strcmp(m.order, "JED") == 0, "destroy=-6 skips close (order JED)");
    check(td.quiescent && td.destroy_rc == -6 && !td.close_called &&
          td.cleanup_failures == 1 && !sheap_spu_teardown_ok(&td, 1u),
          "destroy=-6 fails verdict");

    /* 6. Good Join + Destroy=0 + Close=-7: verdict FAIL */
    init_mock(&m);
    m.destroy_rc = 0;
    m.close_rc   = -7;
    sheap_spu_stop_and_release(&kMockOps, &m, 1u, exits, &td);
    m.order[m.order_len] = '\0';
    check(strcmp(m.order, "JEDC") == 0, "close=-7 order JEDC");
    check(td.quiescent && td.destroy_rc == 0 && td.close_called &&
          td.close_rc == -7 && td.cleanup_failures == 1 &&
          !sheap_spu_teardown_ok(&td, 1u),
          "close=-7 fails verdict");

    /* 7. Good Join + GetExitStatus error (-5): still releases quiescent group, verdict FAIL */
    init_mock(&m);
    m.exit_query_rc[0] = -5;
    sheap_spu_stop_and_release(&kMockOps, &m, 1u, exits, &td);
    m.order[m.order_len] = '\0';
    check(strcmp(m.order, "JEDC") == 0, "exit-status query error order JEDC");
    check(td.quiescent && td.exit_status_rc == -5 && td.cleanup_failures == 1 &&
          !sheap_spu_teardown_ok(&td, 1u),
          "exit-status query error fails verdict");

    /* 8. Good Join (group status=0) + non-zero thread exit status (42): verdict FAIL */
    init_mock(&m);
    m.exit_statuses[0] = 42;
    sheap_spu_stop_and_release(&kMockOps, &m, 1u, exits, &td);
    check(td.quiescent && td.status == 0 && td.thread_exit_nonzero == 1 &&
          exits[0] == 42 && !sheap_spu_teardown_ok(&td, 1u),
          "non-zero per-thread exit status fails verdict even when group status=0");

    /* 9. Multi-thread: thread 0 exits 0, thread 1 exits -9 -> queries both, fails verdict */
    init_mock(&m);
    m.exit_statuses[0] = 0;
    m.exit_statuses[1] = -9;
    sheap_spu_stop_and_release(&kMockOps, &m, 2u, exits, &td);
    m.order[m.order_len] = '\0';
    check(strcmp(m.order, "JEEDC") == 0 && td.exit_status_queries == 2u &&
          td.thread_exit_nonzero == 1u && exits[0] == 0 && exits[1] == -9 &&
          !sheap_spu_teardown_ok(&td, 2u),
          "multi-thread queries every thread and catches thread 1 non-zero exit");

    if (g_fails != 0) {
        fprintf(stderr, "spu-sheap-teardown-host: FAIL (%d)\n", g_fails);
        return 1;
    }
    printf("spu-sheap-teardown-host: PASS\n");
    return 0;
}

/*
 * Factored case-runner and Taskset2/Spurs2 teardown helpers for
 * hello-spurs-hash so every failure path (unjoined task abort, validation
 * cleanup EndTask2 failure, shutdown/join/finalize errors) can be unit-tested
 * on the host without SPURS hardware.
 *
 * Pure C/C++ header; no PS3 headers required.
 */

#ifndef PS3TC_HELLO_SPURS_HASH_TEARDOWN_H
#define PS3TC_HELLO_SPURS_HASH_TEARDOWN_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SpursHashCaseStatus {
	SPURS_HASH_CASE_OK       = 0,
	SPURS_HASH_CASE_FAIL     = 1, /* case failed cleanly; safe to continue */
	SPURS_HASH_CASE_UNJOINED = 2  /* EndTask2 failed; stop all later cases */
} SpursHashCaseStatus;

typedef struct SpursHashRunState {
	int cases;
	int fails;
	int unjoined_tasks;
	int stopped;
} SpursHashRunState;

typedef struct SpursHashTeardownOps {
	int  (*ts2_shutdown)(void *ctx);
	int  (*ts2_join)(void *ctx);
	void (*ts2_free)(void *ctx);
	int  (*spurs_finalize)(void *ctx);
	void (*spurs_delete)(void *ctx);
	void (*spu_printf_fin)(void *ctx);
} SpursHashTeardownOps;

typedef struct SpursHashTeardownResult {
	int         rc;
	const char *step;
	int         shutdown_called;
	int         join_called;
	int         ts2_freed;
	int         finalize_called;
	int         spurs_deleted;
	int         spu_printf_finalized;
} SpursHashTeardownResult;

/* Execute cases [0..count) in order.  If any case returns
 * SPURS_HASH_CASE_UNJOINED (EndTask2 failed), record the unjoined task,
 * set st->stopped = 1, and stop immediately so no later case reuses shared
 * DMA/queue/event buffers while an SPU task may still access them. */
static inline void spurs_hash_run_cases(
    SpursHashRunState *st,
    int count,
    SpursHashCaseStatus (*run_case)(int idx, void *ctx),
    void *ctx)
{
	int i;
	for (i = 0; i < count; ++i) {
		SpursHashCaseStatus s;
		if (st->stopped || st->unjoined_tasks != 0) {
			st->stopped = 1;
			break;
		}
		s = run_case(i, ctx);
		if (s == SPURS_HASH_CASE_UNJOINED) {
			++st->unjoined_tasks;
			st->stopped = 1;
			break;
		}
	}
}

/* Finish a task created by the validation-error case.  Always invokes end_fn
 * and checks its return code even when validation_failed is non-zero; if
 * end_fn fails, stores *out_end_rc and returns SPURS_HASH_CASE_UNJOINED so
 * the caller records the failure, counts the unjoined task, and stops. */
static inline SpursHashCaseStatus spurs_hash_end_validation_task(
    int validation_failed,
    int (*end_fn)(void *ctx),
    void *ctx,
    int *out_end_rc)
{
	int rc = end_fn(ctx);
	if (out_end_rc != NULL)
		*out_end_rc = rc;
	if (rc != 0)
		return SPURS_HASH_CASE_UNJOINED;
	return validation_failed ? SPURS_HASH_CASE_FAIL : SPURS_HASH_CASE_OK;
}

/* Handle a failed CreateTask2 / CreateStreamingTasks call whose internal
 * unwind may have left attached LV2 resources or unjoined tasks in CLEANUP
 * state.  Invokes cleanup_fn(ctx) up to max_retries times:
 *   - If cleanup_fn returns 0 (all remaining resources detached/freed) or
 *     invalid_state_rc (Create* had already completely unwound and zeroed
 *     the instance), cleanup is complete and the caller may safely continue
 *     (returns SPURS_HASH_CASE_FAIL).
 *   - Otherwise resources remain attached on the instance: store the last
 *     error in *out_cleanup_rc and return SPURS_HASH_CASE_UNJOINED so
 *     spurs_hash_run_cases stops immediately and the caller keeps the
 *     instance (static storage) plus its backing resources alive. */
static inline SpursHashCaseStatus spurs_hash_handle_create_failure(
    int (*cleanup_fn)(void *ctx),
    void *ctx,
    int invalid_state_rc,
    int max_retries,
    int *out_cleanup_rc)
{
	int attempts = (max_retries > 0) ? max_retries : 1;
	int rc = invalid_state_rc;
	int i;

	for (i = 0; i < attempts; ++i) {
		rc = cleanup_fn(ctx);
		if (rc == 0 || rc == invalid_state_rc) {
			if (out_cleanup_rc != NULL)
				*out_cleanup_rc = rc;
			return SPURS_HASH_CASE_FAIL;
		}
	}
	if (out_cleanup_rc != NULL)
		*out_cleanup_rc = rc;
	return SPURS_HASH_CASE_UNJOINED;
}

/* Finalize Spurs2 and delete the Spurs2 object ONLY if finalize() succeeded.
 * Used on early-exit error paths before a Taskset2 is created. */
static inline void spurs_hash_finalize_spurs_only(
    const SpursHashTeardownOps *ops,
    void *ctx,
    SpursHashTeardownResult *out)
{
	int rc;

	out->rc                   = 0;
	out->step                 = NULL;
	out->shutdown_called      = 0;
	out->join_called          = 0;
	out->ts2_freed            = 0;
	out->finalize_called      = 0;
	out->spurs_deleted        = 0;
	out->spu_printf_finalized = 0;

	if (ops->spurs_finalize != NULL) {
		out->finalize_called = 1;
		rc = ops->spurs_finalize(ctx);
		if (rc != 0) {
			out->rc   = rc;
			out->step = "spurs finalize";
		} else if (ops->spurs_delete != NULL) {
			ops->spurs_delete(ctx);
			out->spurs_deleted = 1;
		}
	}

	if (ops->spu_printf_fin != NULL) {
		ops->spu_printf_fin(ctx);
		out->spu_printf_finalized = 1;
	}
}

/* Strict ordered teardown of Taskset2 and Spurs2:
 *  - If unjoined_tasks != 0: do not shutdown/join/free ts2 or finalize/delete
 *    spurs (an unjoined task may still DMA or hang join).
 *  - Shutdown ts2; if shutdown fails, do NOT call join, free ts2, finalize
 *    spurs, or delete spurs.
 *  - Join ts2; free ts2 ONLY if join succeeded.
 *  - Finalize spurs ONLY after ts2 joined; delete spurs ONLY if finalize
 *    succeeded.
 *  - Always finalize spu_printf if provided. */
static inline void spurs_hash_teardown(
    const SpursHashTeardownOps *ops,
    void *ctx,
    int unjoined_tasks,
    SpursHashTeardownResult *out)
{
	int rc;

	out->rc                   = 0;
	out->step                 = NULL;
	out->shutdown_called      = 0;
	out->join_called          = 0;
	out->ts2_freed            = 0;
	out->finalize_called      = 0;
	out->spurs_deleted        = 0;
	out->spu_printf_finalized = 0;

	if (unjoined_tasks == 0) {
		out->shutdown_called = 1;
		rc = ops->ts2_shutdown(ctx);
		if (rc != 0) {
			out->rc   = rc;
			out->step = "taskset shutdown";
		} else {
			out->join_called = 1;
			rc = ops->ts2_join(ctx);
			if (rc != 0) {
				out->rc   = rc;
				out->step = "taskset join";
			} else {
				ops->ts2_free(ctx);
				out->ts2_freed = 1;

				out->finalize_called = 1;
				rc = ops->spurs_finalize(ctx);
				if (rc != 0) {
					out->rc   = rc;
					out->step = "spurs finalize";
				} else {
					ops->spurs_delete(ctx);
					out->spurs_deleted = 1;
				}
			}
		}
	}

	if (ops->spu_printf_fin != NULL) {
		ops->spu_printf_fin(ctx);
		out->spu_printf_finalized = 1;
	}
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_HELLO_SPURS_HASH_TEARDOWN_H */

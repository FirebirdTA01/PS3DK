/* Host driver for samples/vision/hello-spu-camera-convert/source/convert_core.c:
 * a mock SPU group (call log + injected faults) for cv_teardown, and verdict
 * cases for cv_verdict.  Run by spu-camera-convert-core-test.sh. */
#include "convert_core.h"
#include <stdio.h>
#include <string.h>

static struct {
	char log[256];
	int mb_fail_thread, no_exiting, terminate_fail, join_fail, destroy_fail, close_fail, status_bad;
	uint32_t join_cause;
} m;

static void note(const char *s) { strncat(m.log, s, sizeof m.log - strlen(m.log) - 1); }
static int write_mb(void *p, unsigned i, uint32_t v) { (void)p; (void)v; note("M"); return (int)i + 1 == m.mb_fail_thread ? -1 : 0; }
static int wait_exiting(void *p) { (void)p; note("W"); return m.no_exiting; }
static int terminate(void *p) { (void)p; note("T"); return m.terminate_fail ? -2 : 0; }
static int join(void *p, uint32_t *cause, uint32_t *status) { (void)p; note("J"); *cause = m.join_cause; *status = 0; return m.join_fail ? -3 : 0; }
static int exit_status(void *p, unsigned i, int32_t *s) { (void)p; note("S"); *s = (int)i + 1 == m.status_bad ? 7 : 0; return 0; }
static int destroy(void *p) { (void)p; note("D"); return m.destroy_fail ? -4 : 0; }
static int image_close(void *p) { (void)p; note("C"); return m.close_fail ? -5 : 0; }
static const CvOps ops = { NULL, write_mb, wait_exiting, terminate, join, exit_status, destroy, image_close };

static int failures;
static void reset(void) { memset(&m, 0, sizeof m); m.join_cause = CV_JOIN_ALL_THREADS_EXIT; }

/* want_rc: nonzero expected; quiesced/retained; exact call log. */
static void teardown(const char *name, unsigned want_failed, int want_quiesced, const char *want_log)
{
	const CvGroup g = { 1, 1, 1 };
	const CvTeardown t = cv_teardown(&ops, &g);
	const int ok = t.failed == want_failed && (t.rc != 0) == (want_failed != 0) && t.quiesced == want_quiesced && t.retained == !want_quiesced &&
	               strcmp(m.log, want_log) == 0;
	printf("%s %s: failed=0x%02x rc=%d (%s) quiesced=%d retained=%d calls=%s (want %s)\n", ok ? "PASS" : "FAIL", name, t.failed, t.rc,
	       t.why ? t.why : "-", t.quiesced, t.retained, m.log, want_log);
	failures += !ok;
}

static void verdict(const char *name, enum CvVerdict want, CvCapture cap, CvTotals cam, int td_rc)
{
	static const char *n[] = { "OK", "FAIL", "QUIT", "NO_CAMERA" };
	const CvTotals syn = { 16, 0, 0 };
	CvTeardown td = { td_rc ? CV_F_JOIN : 0u, td_rc, td_rc ? "teardown" : 0, !td_rc, 0, 2, 0 };
	const char *why = 0;
	const enum CvVerdict v = cv_verdict(0, &syn, 16, &cap, 1, &cam, 150, &td, 2 /* EYE_OPEN */, -77 /* not found */, &why);
	printf("%s verdict %s: %s (want %s)%s%s\n", v == want ? "PASS" : "FAIL", name, n[v], n[want], why ? " - " : "", why ? why : "");
	failures += v != want;
}

int main(void)
{
	/* Teardown order and quiescence.  M = exit mailbox, W = wait for EXITING,
	 * J = join, S = exit status, T = terminate, D = destroy, C = image close. */
	reset(); teardown("clean exit", 0, 1, "MMMMWJSSSSDC");
	reset(); m.mb_fail_thread = 2; teardown("exit mailbox fails", CV_F_MAILBOX, 1, "MMMMTJDC");
	reset(); m.no_exiting = 1; teardown("no EXITING posted", CV_F_EXITING, 1, "MMMMWTJDC");
	reset(); m.no_exiting = 1; m.terminate_fail = 1; teardown("terminate fails: no join, all retained", CV_F_EXITING | CV_F_TERMINATE, 0, "MMMMWT");
	reset(); m.join_fail = 1; teardown("join fails: nothing released", CV_F_JOIN, 0, "MMMMWJ");
	reset(); m.no_exiting = 1; m.join_fail = 1; teardown("join after terminate fails", CV_F_EXITING | CV_F_JOIN, 0, "MMMMWTJ");
	reset(); m.destroy_fail = 1; teardown("destroy fails after a join: still quiesced", CV_F_DESTROY, 1, "MMMMWJSSSSDC");
	reset(); m.close_fail = 1; teardown("image close fails", CV_F_IMAGE, 1, "MMMMWJSSSSDC");
	reset(); m.join_cause = 0x0004; teardown("join cause not all-threads-exit", CV_F_CAUSE, 1, "MMMMWJSSSSDC");
	reset(); m.status_bad = 3; teardown("a thread exit status nonzero", CV_F_STATUS, 1, "MMMMWJSSSSDC");
	{
		reset();
		const CvGroup g = { 1, 1, 0 };
		const CvTeardown t = cv_teardown(&ops, &g);
		const int ok = !t.rc && t.quiesced && !strcmp(m.log, "DC");
		printf("%s never started: calls=%s\n", ok ? "PASS" : "FAIL", m.log);
		failures += !ok;
	}

	/* Verdicts.  CvCapture = { rc, first_error, error_stage, cleanup_failures, displayed }. */
	const CvTotals none = { 0, 0, 0 }, full = { 150, 0, 0 }, bad = { 150, 1, 0 };
	verdict("clean run", CV_OK, (CvCapture){ 0, 0, 0, 0, 150 }, full, 0);
	verdict("no camera, clean camera teardown", CV_NO_CAMERA, (CvCapture){ -77, -77, 2, 0, 0 }, none, 0);
	verdict("no camera, camera End fails", CV_FAIL, (CvCapture){ -77, -77, 2, 1, 0 }, none, 0);
	verdict("no camera, camera Unload fails", CV_FAIL, (CvCapture){ -77, -77, 2, 1, 0 }, none, 0);
	verdict("no camera, SPU teardown fails", CV_FAIL, (CvCapture){ -77, -77, 2, 0, 0 }, none, -3);
	verdict("other open failure", CV_FAIL, (CvCapture){ -78, -78, 2, 0, 0 }, none, 0);
	verdict("camera frame mismatch", CV_FAIL, (CvCapture){ 0, 0, 0, 0, 150 }, bad, 0);
	verdict("clean quit", CV_QUIT, (CvCapture){ 1, 0, 0, 0, 40 }, (CvTotals){ 40, 0, 0 }, 0);
	verdict("quit with camera teardown failure", CV_FAIL, (CvCapture){ 1, 0, 0, 1, 40 }, (CvTotals){ 40, 0, 0 }, 0);
	verdict("quit with SPU teardown failure", CV_FAIL, (CvCapture){ 1, 0, 0, 0, 40 }, (CvTotals){ 40, 0, 0 }, -3);
	verdict("incomplete", CV_FAIL, (CvCapture){ 0, 0, 0, 0, 120 }, (CvTotals){ 120, 0, 0 }, 0);

	printf("spu-camera-convert-core: %s\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}

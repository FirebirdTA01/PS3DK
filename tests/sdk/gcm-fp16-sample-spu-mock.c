/* Host driver for samples/gcm/hello-ppu-gcm-fp16-helpers/source/spu_finish.h:
 * a mock lv2 SPU group (call log, injected results) and the outcome each case
 * must give.  Run by gcm-fp16-sample-spu-test.sh. */
#include "spu_finish.h"
#include <stdio.h>
#include <string.h>

static struct { char log[64]; int join_rc[2], joins, status_rc, terminate_rc, destroy_rc, close_rc; int32_t exit; uint32_t cause; } m;
static void note(const char *s) { strncat(m.log, s, sizeof m.log - strlen(m.log) - 1); }
static int join(void *p, uint32_t *c, uint32_t *s) { (void)p; note("J"); *c = m.cause; *s = 0; return m.join_rc[m.joins++ & 1]; }
static int exit_status(void *p, int32_t *s) { (void)p; note("S"); *s = m.exit; return m.status_rc; }
static int terminate(void *p) { (void)p; note("T"); return m.terminate_rc; }
static int destroy(void *p) { (void)p; note("D"); return m.destroy_rc; }
static int image_close(void *p) { (void)p; note("C"); return m.close_rc; }
static const SpuFinishOps ops = { NULL, join, exit_status, terminate, destroy, image_close };
static int failures;

static void reset(void) { memset(&m, 0, sizeof m); m.cause = SPU_FINISH_ALL_THREADS_EXIT; }
static int expect(const char *name, int want_ok, int want_released, const char *want_log)
{
	const SpuFinish f = spu_finish(&ops);
	const int ok = ((f.rc == 0) == want_ok) && f.released == want_released && !strcmp(m.log, want_log);
	printf("%s %s: rc=%d released=%d calls=%s (want %s)\n", ok ? "PASS" : "FAIL", name, f.rc, f.released, m.log, want_log);
	failures += !ok;
	return f.rc;
}

int main(void)
{
	/* J = join, S = exit status, T = terminate, D = destroy, C = image close */
	reset(); expect("clean exit (status 0)", 1, 1, "JSDC");
	reset(); m.exit = 42; expect("thread exit status 42", 0, 1, "JSDC");
	reset(); m.status_rc = -9; expect("exit status query fails", 0, 1, "JSDC");
	reset(); m.cause = 0x0004; expect("join cause is not all-threads-exit", 0, 1, "JSDC");
	reset(); m.join_rc[0] = -3; expect("join fails, terminate + second join succeed: released after quiescence", 0, 1, "JTJDC");
	reset(); m.join_rc[0] = -3; m.terminate_rc = -4; expect("join fails, terminate fails: nothing released", 0, 0, "JT");
	reset(); m.join_rc[0] = -3; m.join_rc[1] = -5; expect("join fails, second join fails: nothing released", 0, 0, "JTJ");
	reset(); m.destroy_rc = -6; expect("destroy fails after a clean join", 0, 1, "JSDC");
	reset(); m.close_rc = -7; expect("image close fails after a clean join", 0, 1, "JSDC");
	reset(); m.destroy_rc = -6; m.close_rc = -7;
	if (expect("destroy and close fail: both attempted, first kept", 0, 1, "JSDC") != -6) { puts("FAIL destroy and close fail: rc is not the destroy failure (-6)"); failures++; }
	printf("gcm-fp16-sample-spu: %s\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}

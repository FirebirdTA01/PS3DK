/* hello-spu-camera-convert: SPU group teardown and the verdict, independent
 * of the system calls (convert_core.h). */
#include "convert_core.h"

static void fail(CvTeardown *t, unsigned step, int rc, const char *why)
{
	t->failed |= step;
	if (t->rc) return;
	t->rc = rc ? rc : -1;
	t->why = why;
}

CvTeardown cv_teardown(const CvOps *o, const CvGroup *g)
{
	CvTeardown t = { 0, 0, 0, 0, 0, 0, 0 };
	int rc;
	if (!g->started) {
		t.quiesced = 1;                                  /* no thread ever ran */
	} else {
		int asked = 1;
		for (unsigned i = 0; i < CV_THREADS; i++)
			if ((rc = o->write_mb(o->ctx, i, 0))) { fail(&t, CV_F_MAILBOX, rc, "exit mailbox"); asked = 0; }
		if (asked && o->wait_exiting(o->ctx) == 0) {
			if ((rc = o->join(o->ctx, &t.cause, &t.status))) fail(&t, CV_F_JOIN, rc, "join");
			else {
				t.quiesced = 1;
				if (t.cause != CV_JOIN_ALL_THREADS_EXIT) fail(&t, CV_F_CAUSE, -1, "join cause is not all-threads-exit");
				for (unsigned i = 0; i < CV_THREADS; i++) {
					int32_t s = -1;
					if ((rc = o->exit_status(o->ctx, i, &s))) fail(&t, CV_F_STATUS, rc, "thread exit status");
					else if (s != 0) fail(&t, CV_F_STATUS, -1, "thread exit status nonzero");
				}
			}
		} else {
			if (asked) fail(&t, CV_F_EXITING, -1, "threads did not post EXITING");
			if ((rc = o->terminate(o->ctx))) fail(&t, CV_F_TERMINATE, rc, "terminate");   /* no join: it could block forever */
			else if ((rc = o->join(o->ctx, &t.cause, &t.status))) fail(&t, CV_F_JOIN, rc, "join after terminate");
			else t.quiesced = 1;
		}
	}
	if (!t.quiesced) { t.retained = 1; return t; }     /* the group, image and buffers stay */
	if (g->group_created && (rc = o->destroy(o->ctx))) fail(&t, CV_F_DESTROY, rc, "group destroy");
	if (g->image_open && (rc = o->image_close(o->ctx))) fail(&t, CV_F_IMAGE, rc, "image close");
	return t;
}

enum CvVerdict cv_verdict(int setup_rc, const CvTotals *synthetic, unsigned synthetic_want, const CvCapture *capture,
                          int capture_ran, const CvTotals *camera, unsigned camera_want, const CvTeardown *teardown,
                          int open_stage, int not_found, const char **why)
{
	*why = 0;
	if (setup_rc) { *why = "setup"; return CV_FAIL; }
	if (teardown->rc) { *why = teardown->why; return CV_FAIL; }
	if (synthetic->mismatched || synthetic->planar_mismatched || synthetic->frames != synthetic_want) {
		*why = "generated frames differ from the PPU conversion"; return CV_FAIL;
	}
	if (!capture_ran) { *why = "capture did not run"; return CV_FAIL; }
	if (capture->cleanup_failures) { *why = "camera teardown failed"; return CV_FAIL; }
	if (camera->mismatched || camera->planar_mismatched) { *why = "camera frames differ from the PPU conversion"; return CV_FAIL; }
	if (capture->rc < 0) {
		if (capture->error_stage == open_stage && capture->first_error == not_found && camera->frames == 0)
			return CV_NO_CAMERA;
		*why = "capture"; return CV_FAIL;
	}
	if (capture->rc == 1) return CV_QUIT;
	if (capture->displayed != camera_want || camera->frames != camera_want) { *why = "incomplete"; return CV_FAIL; }
	return CV_OK;
}

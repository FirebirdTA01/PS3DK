#ifndef CONVERT_CORE_H
#define CONVERT_CORE_H
/* SPU group teardown and the verdict of hello-spu-camera-convert, apart from
 * the system: they reach lv2 only through CvOps, which the sample maps to the
 * real calls and a host test maps to a mock with injected faults
 * (tests/sdk/spu-camera-convert-core-test.sh). */
#include <stdint.h>

enum { CV_THREADS = 4 };
enum { CV_JOIN_ALL_THREADS_EXIT = 0x0002 };   /* SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT */

typedef struct CvOps {
	void *ctx;
	int (*write_mb)(void *, unsigned thread, uint32_t value);   /* sysSpuThreadWriteMb */
	int (*wait_exiting)(void *);          /* 0 once every thread posted EXITING, else nonzero (bounded) */
	int (*terminate)(void *);             /* sysSpuThreadGroupTerminate */
	int (*join)(void *, uint32_t *cause, uint32_t *status);
	int (*exit_status)(void *, unsigned thread, int32_t *status);
	int (*destroy)(void *);               /* sysSpuThreadGroupDestroy */
	int (*image_close)(void *);
} CvOps;

typedef struct CvGroup {
	int image_open, group_created, started;   /* what spu_start acquired */
} CvGroup;

/* Every teardown step that failed, not only the first. */
enum { CV_F_MAILBOX = 1, CV_F_EXITING = 2, CV_F_TERMINATE = 4, CV_F_JOIN = 8, CV_F_CAUSE = 16, CV_F_STATUS = 32,
       CV_F_DESTROY = 64, CV_F_IMAGE = 128 };

typedef struct CvTeardown {
	unsigned failed;      /* CV_F_* of every failed step */
	int rc;               /* the first failure, 0 if clean */
	const char *why;
	int quiesced;         /* no SPU thread can run or DMA any more: worker buffers may be freed */
	int retained;         /* group and image left in place (shutdown not confirmed) */
	uint32_t cause, status;
} CvTeardown;

/* Ask every thread to exit (mailbox 0) and join only once all have posted
 * EXITING; otherwise terminate, and join only if the termination succeeded.
 * A join establishes quiescence even if a later destroy fails (recorded);
 * without a confirmed join nothing a worker can touch is released.  A normal
 * exit must join with ALL_THREADS_EXIT and every thread's exit status 0. */
CvTeardown cv_teardown(const CvOps *, const CvGroup *);

typedef struct CvCapture {
	int rc;                   /* eye_capture_run's result */
	int first_error;
	int error_stage;          /* EyeStage of the first error */
	unsigned cleanup_failures;
	unsigned displayed;
} CvCapture;

typedef struct CvTotals { unsigned frames, mismatched, planar_mismatched; } CvTotals;

enum CvVerdict { CV_OK, CV_FAIL, CV_QUIT, CV_NO_CAMERA };

/* The verdict, from setup (rc), the generated frames, the capture, the
 * camera frames and the teardown.  No camera counts only when the camera
 * was not found at open and its own teardown was clean. */
enum CvVerdict cv_verdict(int setup_rc, const CvTotals *synthetic, unsigned synthetic_want, const CvCapture *capture,
                          int capture_ran, const CvTotals *camera, unsigned camera_want, const CvTeardown *teardown,
                          int open_stage, int not_found, const char **why);

#endif

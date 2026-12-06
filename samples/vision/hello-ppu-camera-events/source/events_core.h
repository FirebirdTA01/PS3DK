#ifndef EVENTS_CORE_H
#define EVENTS_CORE_H
/* The capture logic of hello-ppu-camera-events, apart from the camera: it
 * reaches libcamera, the event queue, the display and the clock only through
 * CeOps, which the sample maps to the real calls and a host test maps to a
 * mock with injected faults (tests/sdk/camera-events-core-test.sh). */
#include <stdint.h>

/* libcamera's event codes (data1) and read modes, as in <cell/camera.h>. */
enum { CE_DETACH = 0, CE_ATTACH = 1, CE_FRAME_UPDATE = 2 };
enum { CE_FUNCCALL = 0, CE_DIRECT = 1 };
enum { CE_MAX_EVENTS = 32 };

typedef struct CeEvent { uint64_t data1, data2, data3; } CeEvent;

typedef struct CeOps {
	void *ctx;
	int (*attached)(void *);                     /* 1 when device 0 is attached */
	int (*open)(void *, int mode);               /* container + open; 0 or error (nothing left owned) */
	int (*start)(void *);
	int (*stop)(void *);
	int (*close)(void *);
	int (*release)(void *);                      /* the open's memory container */
	/* Events: wait up to timeout_us for the first (0 = do not wait), then take
	 * the rest pending; the number taken, or an error. */
	int (*receive)(void *, CeEvent *, int max, uint64_t timeout_us);
	int (*read_funccall)(void *, uint32_t *bytes, uint64_t *timestamp);   /* cellCameraReadEx */
	int (*read_complete)(void *, uint32_t buffer);                         /* direct mode hand-back */
	int (*convert)(void *, int mode, uint32_t buffer, uint32_t bytes);    /* frame to the picture */
	int (*present)(void *);
	int (*pump)(void *);                         /* 0, 1 exit requested, or an error */
	uint64_t (*now)(void *);
} CeOps;

typedef struct CePhase {
	const char *name;
	int mode;
	unsigned events, frames, shown, skipped, empty, bad, foreign, other, ts_backwards, complete_fail;
	unsigned buf_use[2];
	uint64_t first_ts, last_ts, start_us, end_us;
	int failed, quit;          /* failure and cancellation are kept apart */
	int rc;                    /* the first failure's code */
	const char *why;           /* the first failure */
	int cleanup_rc;            /* the first teardown failure: stop, close, drain, release */
	const char *cleanup_why;
} CePhase;

enum CeVerdict { CE_OK, CE_FAIL, CE_QUIT, CE_NO_CAMERA };

typedef struct CeConfig {
	unsigned frames;           /* frames to show per phase */
	uint32_t frame_bytes;
	uint64_t receive_us;       /* longest wait for an event before servicing callbacks */
	uint64_t progress_us;      /* a phase fails after this long without a frame shown */
	uint64_t attach_us;        /* how long to wait for an attach event */
	int drain_rounds;          /* bound on emptying the queue after a phase */
} CeConfig;

typedef struct CeRun {
	CePhase phase[2];
	int phases_run;
	int failed;                /* a failure outside the phases (attach wait) */
	int rc;
	const char *why;
} CeRun;

/* Wait for device 0 if needed, then run the function-call phase and, only if
 * it passed and was torn down cleanly, the direct phase.  A failure anywhere,
 * including in teardown, or a malformed frame, a backwards timestamp or a
 * failed hand-back, makes the verdict CE_FAIL even if an exit was requested
 * later; CE_QUIT only for a clean cancellation (a short frame count is not a
 * failure then). */
enum CeVerdict ce_run(const CeOps *, const CeConfig *, CeRun *);
/* Did this phase pass (shown everything, nothing malformed, clean teardown)? */
int ce_phase_ok(const CePhase *, const CeConfig *);

#endif

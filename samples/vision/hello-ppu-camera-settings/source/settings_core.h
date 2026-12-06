#ifndef SETTINGS_CORE_H
#define SETTINGS_CORE_H
/* The settings logic of hello-ppu-camera-settings, apart from the camera:
 * it reaches the camera only through sc_get / sc_set, which the sample maps
 * to cellCameraGetAttribute / cellCameraSetAttribute and a host test maps to
 * a mock with injectable faults (tests/sdk/camera-settings-core-test.sh). */
#include <stdint.h>

typedef struct ScSetting {
	const char *name;
	int attr;         /* the camera attribute */
	int arg;          /* which of its two values this row edits (0 or 1) */
	int toggle;       /* a switch */
	int accepted;     /* the last read succeeded */
	uint32_t v[2];    /* the last values read */
	uint32_t max;     /* largest value the camera keeps (1 for switches) */
} ScSetting;

/* Provided by the user of this file. */
int sc_get(int attr, uint32_t *arg1, uint32_t *arg2);
int sc_set(int attr, uint32_t arg1, uint32_t arg2);

/* Read s back: 0, or the failing rc (s->accepted 0). */
int sc_refresh(ScSetting *s);
/* Set both values and confirm by reading back that the camera kept both:
 * 0, or nonzero (set failed, read failed, or a value differs). */
int sc_restore(ScSetting *s, uint32_t arg1, uint32_t arg2);

typedef struct ScStartup {
	int errors;       /* auto-disable, read or restore failures: the run fails */
	int not_kept;     /* round-trip values the camera did not keep */
	int accepted;     /* settings the camera accepts */
} ScStartup;

/* At startup, with the auto modes (rows autos[0..2]) turned off and confirmed
 * off: measure each accepted numeric setting's range (largest value kept,
 * original restored and confirmed), then round-trip every accepted setting
 * (neighbouring value set, read back, original restored and confirmed); then
 * restore the auto modes and confirm.  A failure is counted and the rest is
 * still attempted, so every setting that was saved is restored. */
ScStartup sc_startup(ScSetting *set, int n, const int autos[3]);

#endif

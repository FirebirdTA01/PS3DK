/* Host driver for samples/vision/hello-ppu-camera-settings/source/settings_core.c:
 * a mock camera (sc_get / sc_set) with one injected fault per case, and the
 * verdict sc_startup must give.  Run by camera-settings-core-test.sh. */
#include "settings_core.h"
#include <stdio.h>
#include <string.h>

enum { GAIN, EXPOSURE, AEC, AGC, AWB, LED, NATTR };
static uint32_t cam[NATTR][2];
static uint32_t limit[NATTR] = { 255, 65535, 1, 1, 1, 1 };

/* Faults: the attribute it hits, and from which call on (0 = off). */
static int fault, fault_attr, sets_seen[NATTR], gets_seen[NATTR], fault_after;
enum { F_NONE, F_RESTORE_SET_FAILS, F_RESTORE_MISMATCH, F_READ_FAILS, F_AUTO_OFF_FAILS, F_AUTO_OFF_IGNORED };

int sc_get(int attr, uint32_t *a, uint32_t *b)
{
	++gets_seen[attr];
	if (fault == F_READ_FAILS && attr == fault_attr && gets_seen[attr] > fault_after) return 0x80140801;
	*a = cam[attr][0];
	*b = cam[attr][1];
	return 0;
}

int sc_set(int attr, uint32_t a, uint32_t b)
{
	++sets_seen[attr];
	const int late = sets_seen[attr] > fault_after;
	if (attr == fault_attr && late) {
		if (fault == F_RESTORE_SET_FAILS || fault == F_AUTO_OFF_FAILS) return 0x80140802;
		if (fault == F_RESTORE_MISMATCH) { cam[attr][0] = a + 1; cam[attr][1] = b; return 0; }  /* rc 0, wrong value */
		if (fault == F_AUTO_OFF_IGNORED) return 0;                                                /* rc 0, unchanged */
	}
	if (a > limit[attr]) return 0;          /* out of range: kept unchanged, rc 0 */
	cam[attr][0] = a;
	cam[attr][1] = b;
	return 0;
}

static ScSetting set[6];
static void reset(void)
{
	static const ScSetting init[6] = {
		{ "Gain", GAIN, 0, 0, 0, { 0, 0 }, 0 },     { "Exposure", EXPOSURE, 0, 0, 0, { 0, 0 }, 0 },
		{ "Auto exposure", AEC, 0, 1, 0, { 0, 0 }, 1 }, { "Auto gain", AGC, 0, 1, 0, { 0, 0 }, 1 },
		{ "Auto white", AWB, 0, 1, 0, { 0, 0 }, 1 }, { "LED", LED, 0, 1, 0, { 0, 0 }, 1 },
	};
	memcpy(set, init, sizeof set);
	const uint32_t start[NATTR][2] = { { 40, 0 }, { 500, 0 }, { 1, 0 }, { 1, 0 }, { 1, 0 }, { 1, 0 } };
	memcpy(cam, start, sizeof cam);
	memset(sets_seen, 0, sizeof sets_seen);
	memset(gets_seen, 0, sizeof gets_seen);
	fault = F_NONE; fault_attr = -1; fault_after = 0;
}

static int failures;
/* want_error: the fault itself must be counted as an error (not only show
 * up as a value not kept); probe_skipped: no range was measured. */
static void expect(const char *name, int want_error, int want_autos_back, int probe_skipped)
{
	static const int autos[3] = { 2, 3, 4 };
	const ScStartup r = sc_startup(set, 6, autos);
	const int failed = r.errors + r.not_kept != 0 || r.accepted == 0;
	const int autos_back = cam[AEC][0] == 1 && cam[AGC][0] == 1 && cam[AWB][0] == 1;
	const int ok = (want_error ? failed && r.errors > 0 : !failed) && (!want_autos_back || autos_back) &&
	               (!probe_skipped || (set[0].max == 0 && set[1].max == 0));
	printf("%s %s: errors=%d not_kept=%d accepted=%d autos_restored=%d gain_max=%u exposure_max=%u\n",
	       ok ? "PASS" : "FAIL", name, r.errors, r.not_kept, r.accepted, autos_back, set[0].max, set[1].max);
	failures += !ok;
}

int main(void)
{
	reset();
	expect("clean control (passes, ranges 255/65535, values and autos restored)", 0, 1, 0);
	if (cam[GAIN][0] != 40 || cam[EXPOSURE][0] != 500 || set[0].max != 255 || set[1].max != 65535) {
		puts("FAIL clean control: values or ranges wrong"); ++failures;
	}
	reset(); fault = F_RESTORE_SET_FAILS; fault_attr = GAIN; fault_after = 17;   /* probes pass, the restore set fails */
	expect("restore set fails (Gain)", 1, 1, 0);
	reset(); fault = F_RESTORE_MISMATCH; fault_attr = EXPOSURE; fault_after = 16;  /* restore rc 0, wrong value kept */
	expect("restore keeps the wrong value (Exposure)", 1, 1, 0);
	reset(); fault = F_READ_FAILS; fault_attr = GAIN; fault_after = 18;          /* read-back after a restore fails */
	expect("read-back after restore fails (Gain)", 1, 1, 0);
	reset(); fault = F_AUTO_OFF_FAILS; fault_attr = AGC;
	expect("auto gain disable fails (set rc)", 1, 0, 1);
	reset(); fault = F_AUTO_OFF_IGNORED; fault_attr = AWB;
	expect("auto white balance disable ignored (rc 0, still on)", 1, 0, 1);
	printf("camera-settings-core: %s\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}

/* hello-ppu-camera-settings: range measurement, startup round-trip and
 * restoration, independent of the camera API (settings_core.h). */
#include "settings_core.h"
#include <stdio.h>

int sc_refresh(ScSetting *s)
{
	uint32_t a = 0, b = 0;
	const int rc = sc_get(s->attr, &a, &b);
	s->accepted = rc == 0;
	if (rc == 0) { s->v[0] = a; s->v[1] = b; }
	return rc;
}

int sc_restore(ScSetting *s, uint32_t arg1, uint32_t arg2)
{
	const int set = sc_set(s->attr, arg1, arg2);
	const int get = sc_refresh(s);
	if (set || get || s->v[0] != arg1 || s->v[1] != arg2) {
		printf("SETTINGS_RESTORE %s: wanted %u/%u, set rc=0x%08x read rc=0x%08x read %u/%u - FAILED\n", s->name, arg1,
		       arg2, (unsigned)set, (unsigned)get, s->v[0], s->v[1]);
		return set ? set : get ? get : -1;
	}
	return 0;
}

/* The value s's row edits set to v, the other value unchanged (saved[]). */
static int set_row(const ScSetting *s, const uint32_t saved[2], uint32_t v)
{
	return sc_set(s->attr, s->arg ? saved[0] : v, s->arg ? v : saved[1]);
}

static int kept(ScSetting *s, int set_rc, uint32_t want)
{
	return set_rc == 0 && sc_refresh(s) == 0 && s->v[s->arg] == want;
}

/* Largest value kept: probe 2^k - 1 up to 65535, then bisect between the last
 * kept and the first not kept.  Returns the restore result. */
static int measure_max(ScSetting *s)
{
	const uint32_t saved[2] = { s->v[0], s->v[1] };
	uint32_t lo = 0, hi = 0;
	for (int k = 1; k <= 16; k++) {
		const uint32_t v = (1u << k) - 1u;
		if (kept(s, set_row(s, saved, v), v)) lo = v; else { hi = v; break; }
	}
	while (hi && hi - lo > 1) {
		const uint32_t mid = lo + (hi - lo) / 2;
		if (kept(s, set_row(s, saved, mid), mid)) lo = mid; else hi = mid;
	}
	s->max = lo;
	return sc_restore(s, saved[0], saved[1]);
}

ScStartup sc_startup(ScSetting *set, int n, const int autos[3])
{
	ScStartup r = { 0, 0, 0 };
	uint32_t auto_saved[3][2];
	int auto_ok[3] = { 0, 0, 0 }, autos_off = 1;

	/* The auto modes off, confirmed: they move the values they control. */
	for (int a = 0; a < 3; a++) {
		ScSetting *s = &set[autos[a]];
		if (sc_refresh(s)) { printf("SETTINGS_AUTO %s: read failed\n", s->name); ++r.errors; autos_off = 0; continue; }
		auto_saved[a][0] = s->v[0]; auto_saved[a][1] = s->v[1];
		auto_ok[a] = 1;
		if (sc_restore(s, 0, s->v[1])) { printf("SETTINGS_AUTO %s: could not turn it off\n", s->name); ++r.errors; autos_off = 0; }
	}

	/* Ranges, then the round-trip - only with the auto modes confirmed off. */
	for (int i = 0; i < n; i++) {
		ScSetting *s = &set[i];
		if (sc_refresh(s)) { printf("SETTINGS_CHECK %s: not accepted\n", s->name); continue; }
		++r.accepted;
		if (s->toggle) { s->max = 1; continue; }
		if (!autos_off) continue;
		if (measure_max(s)) ++r.errors;
		printf("SETTINGS_RANGE %s: 0..%u (now %u)\n", s->name, s->max, s->v[s->arg]);
	}
	for (int i = 0; i < n && autos_off; i++) {
		ScSetting *s = &set[i];
		if (!s->accepted) continue;
		const uint32_t saved[2] = { s->v[0], s->v[1] }, cur = s->v[s->arg];
		const uint32_t want = s->toggle ? !cur : (cur > 0 ? cur - 1 : cur + 1);
		const int ok = kept(s, set_row(s, saved, want), want);
		const int back = sc_restore(s, saved[0], saved[1]);
		printf("SETTINGS_CHECK %s: %u -> %u %s, %s\n", s->name, cur, want, ok ? "kept" : "NOT KEPT",
		       back ? "restore FAILED" : "restored");
		r.not_kept += !ok;
		r.errors += back != 0;
	}

	/* The auto modes back as they were, confirmed. */
	for (int a = 0; a < 3; a++)
		if (auto_ok[a] && sc_restore(&set[autos[a]], auto_saved[a][0], auto_saved[a][1])) ++r.errors;

	printf("SETTINGS_CHECK accepted %d of %d, %d not kept, %d error(s)%s\n", r.accepted, n, r.not_kept, r.errors,
	       autos_off ? "" : " (auto modes not confirmed off: ranges and round-trip skipped)");
	return r;
}

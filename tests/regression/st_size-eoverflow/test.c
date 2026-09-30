/* librt fstat EOVERFLOW regression test.
 *
 * Drives the *real* runtime/lv2/librt/fstat.c under a fixture (this dir on
 * the include path) that pins `off_t` to 32 bits (the PPU ABI) so the >2 GiB
 * overflow scenario is reproducible on any 64-bit host.  The LV2 syscall
 * boundary is stubbed here; the fstat logic (the EOVERFLOW check) is the
 * real production code pulled via -DST_size_SOURCE.
 *
 * On an unfixed fstat.c the 3 GiB case fails (silent truncation of the 64-bit
 * size into a 32-bit signed off_t); on a fixed one it passes
 * (r == -1, errno == EOVERFLOW).  The INT32_MAX boundary cases pin the exact
 * cutoff.  A 1 MiB file stays a positive control.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "eofix-host.h"

/* ---- mock LV2 boundary: a single "file size" the fake syscalls return. ---- */
static uint64_t g_file_size = 0;
static int g_lret = 0;   /* LV2 return: 0 = success */

int
sysLv2FsFStat(int fd, sysFSStat *sb)
{
	(void)fd;
	if (sb) {
		memset(sb, 0, sizeof(*sb));
		sb->st_mode = 0100000;
		sb->st_size = g_file_size;
	}
	return g_lret;
}

int
sysLv2FsStat(const char *path, sysFSStat *sb)
{
	(void)path;
	if (sb) {
		memset(sb, 0, sizeof(*sb));
		sb->st_mode = 0100000;
		sb->st_size = g_file_size;
	}
	return g_lret;
}

int
lv2errno_r(struct _reent *r, s32 error)
{
	if (error >= 0)
		return error;
	/* This test only exercises the EOVERFLOW path; map any negative LV2
	   return to EOVERFLOW so the caller sees it. */
	r->_errno = EOVERFLOW;
	return -1;
}

/* Pull in the *real* fstat.c source (path selected via -DST_size_SOURCE).
   Neutralize the PS3 constructor attribute and any PPC inline-asm that might
   leak into the host build, per the librt test convention. */
#define constructor(priority)
#define asm(...)
#include ST_size_SOURCE
#undef asm
#undef constructor

/* ---- driver ---- */
static int failures;

static int
run_one(uint64_t size_in, struct stat *st_out, int *errno_out)
{
	static struct _reent re = {0};
	int r;

	g_file_size = size_in;
	g_lret = 0;
	re._errno = 0;
	memset(st_out, 0, sizeof(*st_out));

	r = __librt_fstat_r(&re, 3, st_out);
	*errno_out = re._errno ? re._errno : 0;
	return r;
}

static void
check_rc(const char *label, int got, int want, int errno_actual)
{
	if (got == want && errno_actual == (want < 0 ? EOVERFLOW : 0))
		printf("PASS %s (rc=%d errno=%d)\n", label, got, errno_actual);
	else
	{
		printf("FAIL %s: rc=%d want=%d errno=%d want=EOVERFLOW-if-<0\n",
		       label, got, want, errno_actual);
		failures++;
	}
}

static void
check_size(const char *label, long long got, long long want)
{
	if (got == want) printf("PASS %s (=%lld)\n", label, got);
	else {
		printf("FAIL %s: got %lld want %lld\n", label, got, want);
		failures++;
	}
}

int
main(void)
{
	struct stat st;
	int rc, err;

	/* Case 1: a 3 GiB file — above the 2 GiB - 1 ceiling of a 32-bit signed
	 * off_t.  POSIX requires fstat to fail with EOVERFLOW, not truncate. */
	rc = run_one(UINT64_C(3) * UINT64_C(1024) * UINT64_C(1024) * UINT64_C(1024),
	              &st, &err);
	check_rc("3 GiB -> -1", rc, -1, err);

	/* Case 2: a 1 MiB file — positive control; must copy st_size verbatim. */
	rc = run_one(UINT64_C(1024) * UINT64_C(1024), &st, &err);
	check_rc("1 MiB -> success", rc, 0, err);
	check_size("1 MiB st_size", (long long)st.st_size,
	             (long long)(UINT64_C(1024) * 1024));

	/* Case 3: the boundary.  INT32_MAX is the largest representable off_t —
	 * must succeed and copy verbatim. */
	rc = run_one(INT32_MAX, &st, &err);
	check_rc("INT32_MAX -> success", rc, 0, err);
	check_size("INT32_MAX st_size", (long long)st.st_size,
	             (long long)INT32_MAX);

	/* Case 4: just above INT32_MAX — must fail with EOVERFLOW. */
	rc = run_one((uint64_t)INT32_MAX + 1, &st, &err);
	check_rc("INT32_MAX+1 -> -1", rc, -1, err);

	return failures;
}

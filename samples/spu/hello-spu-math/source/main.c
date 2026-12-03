/*
 * hello-spu-math - PPU side.
 *
 * Runs one SPU thread that computes vector math with only <math.h>
 * included (see spu/source/main.c), waits for it to exit, and checks
 * every lane against the PPU's scalar libm.  Ends with
 * SPUMATH PASS or SPUMATH FAIL, then SPUMATH EXIT.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#include <ppu-types.h>
#include <sys/spu.h>

#include "hello_spu_math_bin.h"

#define ptr2ea(x) ((u64)(uintptr_t)(x))

typedef struct {
	float angle[4];
	float sin4[4];
	float cos4[4];
	float tan4[4];
	float atan2_4[4];
	float root_in[4];
	float sqrt4[4];
	float sinf_lane1;
	float pad[3];
} results_t;

static results_t g_r __attribute__((aligned(128)));
static int g_fail;

static void check(const char *what, int lane, float got, float want)
{
	float tol = 2e-6f + 2e-6f * fabsf(want);
	int ok = fabsf(got - want) <= tol;
	if (!ok)
		g_fail = 1;
	printf("SPUMATH %-6s[%d] got=% .7f want=% .7f %s\n", what, lane, got, want, ok ? "ok" : "MISMATCH");
}

int main(void)
{
	sysSpuImage image;
	u32 group, thread, cause = 0, status = 0;

	memset(&g_r, 0, sizeof(g_r));
	if (sysSpuInitialize(6, 0) != 0 || sysSpuImageImport(&image, hello_spu_math_bin, 0) != 0) {
		printf("SPUMATH EXIT error (SPU image)\n");
		return 1;
	}
	sysSpuThreadGroupAttribute gattr = { .nsize = 8, .name = (const char *)ptr2ea("mathgrp"),
	                                     .type = 0, .option.ct = 0 };
	sysSpuThreadAttribute tattr = { .name = (const char *)ptr2ea("mathspu"), .nsize = 8,
	                                .option = SPU_THREAD_ATTR_NONE };
	sysSpuThreadArgument arg = { .arg0 = ptr2ea(&g_r), .arg1 = 0, .arg2 = 0, .arg3 = 0 };
	if (sysSpuThreadGroupCreate(&group, 1, 100, &gattr) != 0 ||
	    sysSpuThreadInitialize(&thread, group, 0, &image, &tattr, &arg) != 0 ||
	    sysSpuThreadGroupStart(group) != 0) {
		printf("SPUMATH EXIT error (SPU thread)\n");
		return 1;
	}
	/* The SPU's DMA completes before it exits, so the join is the only wait. */
	int jrc = sysSpuThreadGroupJoin(group, &cause, &status);
	sysSpuImageClose(&image);
	printf("SPUMATH join rc=%d cause=%u status=%u\n", jrc, (unsigned)cause, (unsigned)status);
	if (jrc != 0) {
		printf("SPUMATH EXIT error (join)\n");
		return 1;
	}

	for (int i = 0; i < 4; ++i) {
		float a = g_r.angle[i];
		check("sin", i, g_r.sin4[i], sinf(a));
		check("cos", i, g_r.cos4[i], cosf(a));
		check("tan", i, g_r.tan4[i], tanf(a));
		check("atan2", i, g_r.atan2_4[i], atan2f(sinf(a), cosf(a)));
		check("sqrt", i, g_r.sqrt4[i], sqrtf(g_r.root_in[i]));
	}
	check("sinf", 1, g_r.sinf_lane1, sinf(g_r.angle[1]));

	printf("SPUMATH %s\n", g_fail ? "FAIL" : "PASS");
	printf("SPUMATH EXIT clean\n");
	return g_fail;
}

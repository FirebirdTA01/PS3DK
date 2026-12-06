#ifndef FP16_CHECKS_H
#define FP16_CHECKS_H
/* The checks of hello-ppu-gcm-fp16-helpers, run identically on the PPU
 * (<cell/gcm.h>) and on an SPU (<cell/gcm_spu.h>); the caller includes the
 * header that declares cellGcmGetFloatToHalf / GetHalfToFloat /
 * Swap16Float32 for its processor. */
#include <stdint.h>

typedef struct Fp16Result {
	uint32_t examples_bad;      /* documented example conversions that differ */
	uint32_t roundtrip_checked; /* finite halves converted to float and back */
	uint32_t roundtrip_bad;
	uint32_t swap_bad;          /* Swap16Float32 patterns that differ */
	uint32_t first_bad;         /* first failing value, for the report */
	uint32_t digest;            /* FNV-1a over every half->float result: PPU and SPU must agree */
	uint32_t pad[2];
} __attribute__((aligned(16))) Fp16Result;

static inline uint32_t fp16_bits(float f) { union { float f; uint32_t u; } v; v.f = f; return v.u; }
static inline float fp16_float(uint32_t u) { union { float f; uint32_t u; } v; v.u = u; return v.f; }

static inline void fp16_run(Fp16Result *r)
{
	/* Documented behaviour: truncation toward zero, an unsigned zero below
	 * 2^-14, a clamp beyond +-65504. */
	static const struct { uint32_t in; uint16_t out; } ex[] = {
		{ 0x3f800000u, 0x3c00 },   /*  1.0                                    */
		{ 0xc0000000u, 0xc000 },   /* -2.0                                    */
		{ 0x3f000000u, 0x3800 },   /*  0.5                                    */
		{ 0x3eaaaaabu, 0x3555 },   /*  1/3, truncated (nearest would be 3555)  */
		{ 0x3f7fffffu, 0x3bff },   /*  just below 1.0: truncated, not 1.0     */
		{ 0x477fe000u, 0x7bff },   /*  65504                                  */
		{ 0x477fff00u, 0x7bff },   /*  65535: clamp                           */
		{ 0x49742400u, 0x7bff },   /*  1e6: clamp                             */
		{ 0xc788b800u, 0xfbff },   /* -70000: clamp                           */
		{ 0x38800000u, 0x0400 },   /*  2^-14, the smallest normal half         */
		{ 0x387fffffu, 0x0000 },   /*  just below it: zero                    */
		{ 0xb3000000u, 0x0000 },   /* -2^-25: zero, unsigned                  */
		{ 0x80000000u, 0x0000 },   /* -0.0: zero, unsigned                    */
	};
	r->examples_bad = r->roundtrip_checked = r->roundtrip_bad = r->swap_bad = r->first_bad = 0;
	r->digest = 2166136261u;
	for (unsigned i = 0; i < sizeof ex / sizeof ex[0]; i++)
		if (cellGcmGetFloatToHalf(fp16_float(ex[i].in)) != ex[i].out) {
			if (!r->examples_bad) r->first_bad = ex[i].in;
			r->examples_bad++;
		}
	/* Every finite half survives half -> float -> half, except -0 and the
	 * subnormals, which float -> half flushes to 0x0000 by design. */
	for (uint32_t h = 0; h < 65536; h++) {
		if (((h >> 10) & 0x1f) == 0x1f) continue;
		const float f = cellGcmGetHalfToFloat((uint16_t)h);
		const uint32_t fb = fp16_bits(f);
		for (int k = 0; k < 4; k++) r->digest = (r->digest ^ ((fb >> (8 * k)) & 0xff)) * 16777619u;
		const uint16_t back = cellGcmGetFloatToHalf(f);
		const uint16_t want = (((h >> 10) & 0x1f) == 0) ? 0 : (uint16_t)h;
		r->roundtrip_checked++;
		if (back != want) {
			if (!r->roundtrip_bad && !r->examples_bad) r->first_bad = h;
			r->roundtrip_bad++;
		}
	}
	for (uint32_t i = 0; i < 4096; i++) {
		const uint32_t u = i * 0x9e3779b1u;
		if (fp16_bits(cellGcmSwap16Float32(fp16_float(u))) != ((u << 16) | (u >> 16))) r->swap_bad++;
	}
}

#endif

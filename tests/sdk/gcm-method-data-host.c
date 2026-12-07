/*
 * gcm-method-data-host.c - every CELL_GCM_METHOD_HEADER_* / DATA_* macro in
 * <cell/gcm/gcm_method_data.h> equals the word the matching cellGcmSet*
 * emitter writes for the same arguments.
 *
 * Each emitter runs on a ring local to emit(); its words are compared with
 * the macros, word by word, for several argument sets: zero, typical values
 * and field-maximum values.  VERTEX_PROGRAM_START has no emitter in this SDK:
 * its header is checked against the method offset 0x1ea0 instead.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <cell/gcm.h>
#include <cell/gcm/gcm_method_data.h>

#define RING_WORDS 4096u
static uint32_t ring[RING_WORDS] __attribute__((aligned(16)));
static unsigned used;
static int failures, checks;

static CellGcmContextData ctx;
/* The global the cellGcm functions without a context argument write to
 * (normally defined by libgcm_sys). */
gcmContextData *gGcmContext;
static void ring_reset(void)
{
	memset(ring, 0xcc, sizeof(ring));
	ctx.begin = ring;
	ctx.current = ring;
	ctx.end = ring + RING_WORDS;
	ctx.callback = NULL;
}
static void ring_done(void) { used = (unsigned)(ctx.current - ring); }

static void check(const char *what, unsigned at, uint32_t want)
{
	++checks;
	if (at >= used) {
		printf("FAIL %s: word %u not written (%u words)\n", what, at, used);
		++failures;
	} else if (ring[at] != want) {
		printf("FAIL %s: word %u = 0x%08x, macro 0x%08x\n", what, at, ring[at], want);
		++failures;
	}
}
static void check_used(const char *what, unsigned want)
{
	++checks;
	if (used != want) {
		printf("FAIL %s: %u words written, expected %u\n", what, used, want);
		++failures;
	}
}

static void textures(void)
{
	static const struct { uint8_t idx, loc, cube, dim, fmt, mip; uint16_t w, h; uint32_t off, pitch, depth; uint32_t remap; } T[] = {
		{0, 0, 0, 1, 0x00, 1, 1, 1, 0, 0, 0, 0},
		{3, 1, 1, 2, 0x85, 9, 256, 128, 0x00123400u, 1024, 1, 0x00011be4u},
		{15, 1, 0, 3, 0x9f, 13, 4096, 4096, 0x0ffffff0u, 0xfffffu, 0x3ffu, 0x0001ffffu},
	};
	for (unsigned k = 0; k < sizeof T / sizeof T[0]; ++k) {
		CellGcmTexture t;
		memset(&t, 0, sizeof t);
		t.format = T[k].fmt; t.mipmap = T[k].mip; t.dimension = T[k].dim; t.cubemap = T[k].cube;
		t.remap = T[k].remap; t.width = T[k].w; t.height = T[k].h; t.depth = (uint16_t)T[k].depth;
		t.location = T[k].loc; t.pitch = T[k].pitch; t.offset = T[k].off;
		for (unsigned border = 0; border < 2; ++border) {
			ring_reset();
			if (border) cellGcmSetTexture(&ctx, T[k].idx, &t);
			else cellGcmSetTextureBorder(&ctx, T[k].idx, &t, 0);
			ring_done();
			char n[64];
			snprintf(n, sizeof n, "SetTexture%s set %u", border ? "" : "Border(0)", k);
			check_used(n, 9);
			check(n, 0, CELL_GCM_METHOD_HEADER_TEXTURE_OFFSET(T[k].idx, 2));
			check(n, 1, CELL_GCM_METHOD_DATA_TEXTURE_OFFSET(T[k].off));
			check(n, 2, border ? CELL_GCM_METHOD_DATA_TEXTURE_FORMAT(T[k].loc, T[k].cube, T[k].dim, T[k].fmt, T[k].mip)
			                   : CELL_GCM_METHOD_DATA_TEXTURE_BORDER_FORMAT(T[k].loc, T[k].cube, T[k].dim, T[k].fmt, T[k].mip, 0));
			check(n, 3, CELL_GCM_METHOD_HEADER_TEXTURE_CONTROL1(T[k].idx, 1));
			check(n, 4, CELL_GCM_METHOD_DATA_TEXTURE_CONTROL1((T[k].remap >> 16) & 1u,
			             (T[k].remap >> 14) & 3u, (T[k].remap >> 12) & 3u, (T[k].remap >> 10) & 3u, (T[k].remap >> 8) & 3u,
			             (T[k].remap >> 6) & 3u, (T[k].remap >> 4) & 3u, (T[k].remap >> 2) & 3u, T[k].remap & 3u));
			check(n, 5, CELL_GCM_METHOD_HEADER_TEXTURE_IMAGE_RECT(T[k].idx, 1));
			check(n, 6, CELL_GCM_METHOD_DATA_TEXTURE_IMAGE_RECT(T[k].h, T[k].w));
			check(n, 7, CELL_GCM_METHOD_HEADER_TEXTURE_CONTROL3(T[k].idx, 1));
			check(n, 8, CELL_GCM_METHOD_DATA_TEXTURE_CONTROL3(T[k].pitch, T[k].depth));
		}
	}

	static const uint8_t U8[] = {0, 1, 7, 15};
	for (unsigned k = 0; k < 4; ++k) {
		const uint8_t idx = (uint8_t)(k * 5u), v = U8[k];
		char n[64];

		ring_reset();
		cellGcmSetTextureAddressAnisoBias(&ctx, idx, v, (uint8_t)(v ^ 1u), (uint8_t)(v ^ 2u), (uint8_t)(v & 1u),
		                                  (uint8_t)(v & 7u), (uint8_t)(v & 15u), (uint8_t)(15u - v));
		ring_done();
		snprintf(n, sizeof n, "SetTextureAddressAnisoBias set %u", k);
		check_used(n, 2);
		check(n, 0, CELL_GCM_METHOD_HEADER_TEXTURE_ADDRESS(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_TEXTURE_ADDRESS(v, v ^ 1u, v ^ 2u, v & 1u, v & 7u, v & 15u, 15u - v));

		const uint16_t lo = (uint16_t)(k * 0x155u), hi = (uint16_t)(0xfffu - k);
		ring_reset();
		cellGcmSetTextureControlAlphaKill(&ctx, idx, k & 1u, lo, hi, (uint8_t)(v & 7u), (uint8_t)(k & 3u));
		ring_done();
		snprintf(n, sizeof n, "SetTextureControlAlphaKill set %u", k);
		check(n, 0, CELL_GCM_METHOD_HEADER_TEXTURE_CONTROL0(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_TEXTURE_CONTROL0_ALPHA_KILL(k & 1u, lo, hi, v & 7u, k & 3u));
		ring_reset();
		cellGcmSetTextureControl(&ctx, idx, k & 1u, lo, hi, (uint8_t)(v & 7u));
		ring_done();
		snprintf(n, sizeof n, "SetTextureControl set %u", k);
		check(n, 1, CELL_GCM_METHOD_DATA_TEXTURE_CONTROL0(k & 1u, lo, hi, v & 7u));

		const uint16_t bias = (uint16_t)(k == 3 ? 0xffffu : k * 0x0abcu);
		ring_reset();
		cellGcmSetTextureFilterSigned(&ctx, idx, bias, (uint8_t)(v & 7u), (uint8_t)(v & 3u), (uint8_t)(k + 1u),
		                              (uint8_t)(k & 1u), (uint8_t)(k >> 1 & 1u), 1, (uint8_t)(k == 3));
		ring_done();
		snprintf(n, sizeof n, "SetTextureFilterSigned set %u", k);
		check(n, 0, CELL_GCM_METHOD_HEADER_TEXTURE_FILTER(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_TEXTURE_FILTER_SIGNED(bias, v & 7u, v & 3u, k + 1u, k & 1u, k >> 1 & 1u, 1, k == 3));
		ring_reset();
		cellGcmSetTextureFilter(&ctx, idx, bias, (uint8_t)(v & 7u), (uint8_t)(v & 3u), (uint8_t)(k + 1u));
		ring_done();
		snprintf(n, sizeof n, "SetTextureFilter set %u", k);
		check(n, 1, CELL_GCM_METHOD_DATA_TEXTURE_FILTER(bias, v & 7u, v & 3u, k + 1u));

		const uint32_t color = k == 3 ? 0xffffffffu : 0x01234567u * k;
		ring_reset();
		cellGcmSetTextureBorderColor(&ctx, idx, color);
		ring_done();
		snprintf(n, sizeof n, "SetTextureBorderColor set %u", k);
		check(n, 0, CELL_GCM_METHOD_HEADER_TEXTURE_BORDER_COLOR(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_TEXTURE_BORDER_COLOR(color));

		ring_reset();
		cellGcmSetTextureOptimization(&ctx, idx, (uint8_t)(k == 3 ? 63u : k * 9u), (uint8_t)(k & 1u), (uint8_t)(k >> 1 & 1u));
		ring_done();
		snprintf(n, sizeof n, "SetTextureOptimization set %u", k);
		check(n, 0, CELL_GCM_METHOD_HEADER_TEXTURE_CONTROL2(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_TEXTURE_CONTROL2(k == 3 ? 63u : k * 9u, k & 1u, k >> 1 & 1u));
	}
}

static void vertex_textures(void)
{
	for (unsigned k = 0; k < 4; ++k) {
		const uint8_t idx = (uint8_t)k;
		char n[64];
		CellGcmTexture t;
		memset(&t, 0, sizeof t);
		t.format = (uint8_t)(k == 3 ? 0x9bu : 0x81u + k); t.mipmap = (uint8_t)(k + 1u); t.dimension = 2;
		t.location = (uint8_t)(k & 1u); t.width = (uint16_t)(k == 3 ? 4096u : 64u * (k + 1u));
		t.height = (uint16_t)(k == 3 ? 4096u : 32u * (k + 1u)); t.pitch = k == 3 ? 0xfffffu : 256u * k;
		t.offset = k == 3 ? 0x0ffffff0u : 0x1000u * k;
		ring_reset();
		cellGcmSetVertexTexture(&ctx, idx, &t);
		ring_done();
		snprintf(n, sizeof n, "SetVertexTexture set %u", k);
		check_used(n, 7);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_OFFSET(idx, 2));
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_OFFSET(t.offset));
		check(n, 2, CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_FORMAT(t.location, t.dimension, t.format, t.mipmap));
		check(n, 3, CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_CONTROL3(idx, 1));
		check(n, 4, CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_CONTROL3(t.pitch));
		check(n, 5, CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_IMAGE_RECT(idx, 1));
		check(n, 6, CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_IMAGE_RECT(t.height, t.width));

		ring_reset();
		cellGcmSetVertexTextureAddress(&ctx, idx, (uint8_t)(k + 1u), (uint8_t)(k == 3 ? 15u : k));
		ring_done();
		snprintf(n, sizeof n, "SetVertexTextureAddress set %u", k);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_ADDRESS(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_ADDRESS(k + 1u, k == 3 ? 15u : k));

		const uint16_t bias = (uint16_t)(k == 3 ? 0xffffu : 0x111u * k);
		ring_reset();
		cellGcmSetVertexTextureFilter(&ctx, idx, bias);
		ring_done();
		snprintf(n, sizeof n, "SetVertexTextureFilter set %u", k);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_FILTER(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_FILTER(bias));

		const uint16_t lo = (uint16_t)(k == 3 ? 0xffffu : 0x100u * k), hi = (uint16_t)(k == 3 ? 0xffffu : 0xc00u);
		ring_reset();
		cellGcmSetVertexTextureControl(&ctx, idx, k & 1u, lo, hi);
		ring_done();
		snprintf(n, sizeof n, "SetVertexTextureControl set %u", k);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_CONTROL0(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_CONTROL0(k & 1u, lo, hi));

		ring_reset();
		cellGcmSetVertexTextureBorderColor(&ctx, idx, 0x89abcdefu ^ k);
		ring_done();
		snprintf(n, sizeof n, "SetVertexTextureBorderColor set %u", k);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_BORDER_COLOR(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_BORDER_COLOR(0x89abcdefu ^ k));
	}
}

static void vertex_arrays_and_draws(void)
{
	for (unsigned k = 0; k < 4; ++k) {
		const uint8_t idx = (uint8_t)(k == 3 ? 15u : k * 4u);
		const uint16_t freq = (uint16_t)(k == 3 ? 0xffffu : k);
		const uint8_t stride = (uint8_t)(k == 3 ? 255u : 16u * k), size = (uint8_t)(k + 1u), type = (uint8_t)(k + 1u);
		const uint8_t loc = (uint8_t)(k & 1u);
		const uint32_t off = k == 3 ? 0x7fffffffu : 0x40u * k;
		char n[64];
		ring_reset();
		cellGcmSetVertexDataArray(&ctx, idx, freq, stride, size, type, loc, off);
		ring_done();
		snprintf(n, sizeof n, "SetVertexDataArray set %u", k);
		check_used(n, 4);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_DATA_ARRAY_FORMAT(idx, 1));
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_DATA_ARRAY_FORMAT(freq, stride, size, type));
		check(n, 2, CELL_GCM_METHOD_HEADER_VERTEX_DATA_ARRAY_OFFSET(idx, 1));
		check(n, 3, CELL_GCM_METHOD_DATA_VERTEX_DATA_ARRAY_OFFSET(loc, off));
	}

	/* Indexed draws from a 128-byte aligned offset (no leading misaligned
	 * batch): invalidate, index offset + format, begin, NI draw batches of
	 * at most 256 indices, end. */
	static const uint32_t counts[] = {1, 256, 300, 1000};
	for (unsigned k = 0; k < 4; ++k) {
		const uint32_t count = counts[k], off = 0x1000u * (k + 1u);
		const uint8_t mode = (uint8_t)(k + 1u), itype = (uint8_t)(k & 1u), loc = (uint8_t)(k >> 1 & 1u);
		char n[64];
		ring_reset();
		cellGcmSetDrawIndexArray(&ctx, mode, count, itype, loc, off);
		ring_done();
		const uint32_t batches = (count + 255u) / 256u;
		snprintf(n, sizeof n, "SetDrawIndexArray count %u", (unsigned)count);
		check_used(n, 7u + 1u + batches + 2u);
		check(n, 0, CELL_GCM_METHOD_HEADER_INVALIDATE_VERTEX_FILE(1));
		check(n, 2, CELL_GCM_METHOD_HEADER_INDEX_ARRAY_OFFSET(2));
		check(n, 3, CELL_GCM_METHOD_DATA_INDEX_ARRAY_OFFSET(off));
		check(n, 4, CELL_GCM_METHOD_DATA_INDEX_ARRAY_FORMAT(loc, itype));
		check(n, 5, CELL_GCM_METHOD_HEADER_BEGIN_END(1));
		check(n, 6, CELL_GCM_METHOD_DATA_BEGIN_END(mode));
		check(n, 7, CELL_GCM_METHOD_HEADER_DRAW_INDEX_ARRAY_NI(batches));
		uint32_t first = 0, left = count;
		for (uint32_t b = 0; b < batches; ++b) {
			const uint32_t take = left > 256u ? 256u : left;
			check(n, 8u + b, CELL_GCM_METHOD_DATA_DRAW_INDEX_ARRAY(first, take));
			first += take;
			left -= take;
		}
		check(n, 8u + batches, CELL_GCM_METHOD_HEADER_BEGIN_END(1));
		check(n, 9u + batches, CELL_GCM_METHOD_DATA_BEGIN_END(0));
	}
	/* The incrementing draw header differs from the NI one only in bit 30. */
	++checks;
	if ((CELL_GCM_METHOD_HEADER_DRAW_INDEX_ARRAY(3) | 0x40000000u) != CELL_GCM_METHOD_HEADER_DRAW_INDEX_ARRAY_NI(3) ||
	    (CELL_GCM_METHOD_HEADER_DRAW_INDEX_ARRAY(3) & 0x40000000u)) {
		printf("FAIL DRAW_INDEX_ARRAY header: NI bit\n");
		++failures;
	}
}

static void vertex_programs(void)
{
	static uint32_t ucode[4 * 9];
	for (unsigned i = 0; i < 4 * 9; ++i) ucode[i] = 0xa5000000u + i;
	static const struct { uint32_t slot, count, mask, regs; } P[] = {
		{0, 1, 0x0001u, 0}, {17, 7, 0x00ffu, 32}, {511, 9, 0xffffu, 33},
	};
	for (unsigned k = 0; k < 3; ++k) {
		CellCgbVertexProgramConfiguration conf;
		memset(&conf, 0, sizeof conf);
		conf.instructionSlot = (uint16_t)P[k].slot;
		conf.instructionCount = (uint16_t)P[k].count;
		conf.attributeInputMask = (uint16_t)P[k].mask;
		conf.registerCount = (uint8_t)P[k].regs;
		char n[64];
		ring_reset();
		gGcmContext = (gcmContextData *)&ctx;
		cellGcmSetVertexProgramLoad(&ctx, &conf, ucode);
		ring_done();
		snprintf(n, sizeof n, "SetVertexProgramLoad set %u", k);
		const uint32_t packets = (P[k].count + 6u) / 7u;
		check_used(n, 3u + packets + 4u * P[k].count + 4u);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_PROGRAM_LOAD(2));
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_PROGRAM_LOAD(P[k].slot));
		check(n, 2, CELL_GCM_METHOD_DATA_VERTEX_PROGRAM_LOAD(P[k].slot));
		unsigned at = 3, done = 0;
		while (done < P[k].count) {
			const uint32_t batch = P[k].count - done > 7u ? 7u : P[k].count - done;
			check(n, at, CELL_GCM_METHOD_HEADER_VERTEX_PROGRAM(batch * 4u));
			check(n, at + 1, CELL_GCM_METHOD_DATA_VERTEX_PROGRAM(ucode[done * 4u]));
			at += 1u + batch * 4u;
			done += batch;
		}
		check(n, at, CELL_GCM_METHOD_HEADER_VERTEX_ATTRIB_INPUT_MASK());
		check(n, at + 1, CELL_GCM_METHOD_DATA_VERTEX_ATTRIB_INPUT_MASK(P[k].mask));
		check(n, at + 2, CELL_GCM_METHOD_HEADER_VERTEX_TIMEOUT(1));
		check(n, at + 3, CELL_GCM_METHOD_DATA_VERTEX_TIMEOUT(0xffffu, P[k].regs <= 32u ? 0x20u : 0x30u));
	}
	/* The input mask on its own: cellGcmSetVertexAttribInputMask writes the
	 * same two words as the program load's mask (bit 15 set: no sign
	 * extension). */
	static const uint16_t masks[] = { 0x0000u, 0x0001u, 0x8a53u, 0xffffu };
	for (unsigned k = 0; k < 4; ++k) {
		char n[64];
		snprintf(n, sizeof n, "SetVertexAttribInputMask 0x%04x", masks[k]);
		ring_reset();
		cellGcmSetVertexAttribInputMask(&ctx, masks[k]);
		ring_done();
		check_used(n, 2);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_ATTRIB_INPUT_MASK());
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_ATTRIB_INPUT_MASK(masks[k]));
	}
	/* No emitter for the start slot: its header is checked against the
	 * method offset. */
	++checks;
	if (CELL_GCM_METHOD_HEADER_VERTEX_PROGRAM_START(1) != ((1u << 18) | 0x1ea0u) ||
	    CELL_GCM_METHOD_DATA_VERTEX_PROGRAM_START(511) != 511u ||
	    CELL_GCM_METHOD_DATA_VERTEX_PROGRAM_TIMEOUT(0xffffu, 0x30u) != 0x0030ffffu) {
		printf("FAIL VERTEX_PROGRAM_START / PROGRAM_TIMEOUT values\n");
		++failures;
	}

	static const float vals[8] = {0.0f, 1.0f, -2.5f, 3.0e38f, 1.0e-38f, -0.0f, 0.5f, 42.0f};
	for (unsigned k = 0; k < 2; ++k) {
		const uint32_t start = k ? 467u : 0u, count = k ? 8u : 4u;
		char n[64];
		ring_reset();
		cellGcmSetVertexProgramConstants(&ctx, start, count, vals);
		ring_done();
		snprintf(n, sizeof n, "SetVertexProgramConstants count %u", (unsigned)count);
		check(n, 0, CELL_GCM_METHOD_HEADER_VERTEX_CONSTANT_LOAD(count + 1u));
		check(n, 1, CELL_GCM_METHOD_DATA_VERTEX_CONSTANT_LOAD(start));
		for (unsigned i = 0; i < count; ++i)
			check(n, 2 + i, CELL_GCM_METHOD_DATA_VERTEX_CONSTANT(vals[i]));
	}
}

static void evaluation(void)
{
	/* Each argument is evaluated exactly once. */
	unsigned a = 1, b = 2, c = 3, d = 4, e = 5;
	uint32_t w = CELL_GCM_METHOD_DATA_VERTEX_DATA_ARRAY_FORMAT(a++, b++, c++, d++);
	w ^= CELL_GCM_METHOD_DATA_TEXTURE_FORMAT(a++, b++, c++, d++, e++);
	++checks;
	if (a != 3 || b != 4 || c != 5 || d != 6 || e != 6) {
		printf("FAIL argument evaluation: a=%u b=%u c=%u d=%u e=%u\n", a, b, c, d, e);
		++failures;
	}
	/* Expressions as arguments keep their meaning (parenthesised). */
	++checks;
	if (CELL_GCM_METHOD_DATA_TEXTURE_IMAGE_RECT(1 | 2, 4 | 8) != ((12u << 16) | 3u) ||
	    CELL_GCM_METHOD_HEADER_TEXTURE_OFFSET(1 + 1, 1 + 1) != CELL_GCM_METHOD_HEADER_TEXTURE_OFFSET(2, 2)) {
		printf("FAIL argument parenthesisation\n");
		++failures;
	}
	(void)w;
}

int main(void)
{
	textures();
	vertex_textures();
	vertex_arrays_and_draws();
	vertex_programs();
	evaluation();
	if (failures) {
		printf("gcm-method-data: FAIL (%d of %d checks)\n", failures, checks);
		return 1;
	}
	printf("gcm-method-data: PASS (%d checks)\n", checks);
	return 0;
}

/*
 * dlfcn.c - dlopen/dlsym/dlclose/dlerror over lv2 PRX modules (dlfcn.h).
 *
 * dlopen loads and starts a PRX; dlsym hashes the name to its NID (SHA-1 of the name and the
 * platform suffix, first four bytes little-endian, as the stub libraries do) and looks it up in the
 * module's export libraries, read from the version-2 module info.  Handles are counted per path.
 * A function comes back as the module's own descriptor: both this toolchain's ABIs (ILP32 and
 * -mlp64) call through 8-byte descriptors (32-bit entry, 32-bit TOC), the layout a PRX exports.
 * See docs/sdk/posix-dlfcn.md.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 PS3 Custom Toolchain Contributors
 */

#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* The installed TTY header still imports legacy ppu-lv2 macros. Import it
 * first so sys/lv2_syscall.h's first-include-wins guard avoids redefinitions. */
#include <sys/tty.h>
#include <sys/prx.h>

#define DL_MAGIC 0x444c4f50u   /* "DLOP" */

/* ---- SHA-1, just enough for NIDs ---- */
typedef struct { uint32_t h[5]; uint8_t buf[64]; uint32_t n; uint64_t len; } sha1_ctx;

static uint32_t rol(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }

static void sha1_block(sha1_ctx *c, const uint8_t *p)
{
	uint32_t w[80];
	for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
	for (int i = 0; i < 80; i++) {
		uint32_t f, k;
		if (i < 20) { f = (b & cc) | (~b & d); k = 0x5a827999u; }
		else if (i < 40) { f = b ^ cc ^ d; k = 0x6ed9eba1u; }
		else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8f1bbcdcu; }
		else { f = b ^ cc ^ d; k = 0xca62c1d6u; }
		const uint32_t t = rol(a, 5) + f + e + k + w[i];
		e = d; d = cc; cc = rol(b, 30); b = a; a = t;
	}
	c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

static void sha1_update(sha1_ctx *c, const void *data, size_t len)
{
	const uint8_t *p = data;
	c->len += len;
	while (len--) {
		c->buf[c->n++] = *p++;
		if (c->n == 64) { sha1_block(c, c->buf); c->n = 0; }
	}
}

/* The NID of a name: SHA-1(name || suffix), its first four bytes read little-endian. */
static uint32_t name_nid(const char *name)
{
	static const uint8_t suffix[16] = { 0x67, 0x59, 0x65, 0x99, 0x04, 0x25, 0x04, 0x90,
	                                    0x56, 0x64, 0x27, 0x49, 0x94, 0x89, 0x74, 0x1a };
	sha1_ctx c = { { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u }, { 0 }, 0, 0 };
	sha1_update(&c, name, strlen(name));
	sha1_update(&c, suffix, sizeof suffix);
	const uint64_t bits = c.len * 8u;
	const uint8_t one = 0x80, zero = 0;
	sha1_update(&c, &one, 1);
	while (c.n != 56) sha1_update(&c, &zero, 1);
	for (int i = 7; i >= 0; i--) { const uint8_t b = (uint8_t)(bits >> (8 * i)); sha1_update(&c, &b, 1); }
	const uint32_t h0 = c.h[0];   /* digest bytes 0..3 = h0 big-endian; read them little-endian */
	return (h0 >> 24) | ((h0 >> 8) & 0xff00u) | ((h0 << 8) & 0xff0000u) | (h0 << 24);
}

/* ---- handles ---- */
typedef struct dl_handle {
	uint32_t magic;
	sys_prx_id_t id;
	int refs;
	char *path;
	struct dl_handle *next;
} dl_handle;

static dl_handle *dl_open_list;
static dl_handle dl_all = { DL_MAGIC, -1, 1, NULL, NULL };   /* dlopen(NULL) */
static volatile int dl_lock_word;
static __thread char dl_msg[192];
static __thread int dl_msg_set;

static void dl_lock(void)
{
	while (__atomic_exchange_n(&dl_lock_word, 1, __ATOMIC_ACQUIRE))
		while (__atomic_load_n(&dl_lock_word, __ATOMIC_RELAXED))
			;
}
static void dl_unlock(void) { __atomic_store_n(&dl_lock_word, 0, __ATOMIC_RELEASE); }

static void dl_error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void dl_error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(dl_msg, sizeof dl_msg, fmt, ap);
	va_end(ap);
	dl_msg_set = 1;
}

char *dlerror(void)
{
	if (!dl_msg_set) return NULL;
	dl_msg_set = 0;
	return dl_msg;
}

void *dlopen(const char *file, int mode)
{
	(void)mode;   /* binding is always immediate, symbols always local */
	if (!file) return &dl_all;
	dl_lock();
	for (dl_handle *h = dl_open_list; h; h = h->next)
		if (!strcmp(h->path, file)) { h->refs++; dl_unlock(); return h; }
	dl_unlock();

	dl_handle *h = calloc(1, sizeof *h);
	char *path = h ? malloc(strlen(file) + 1) : NULL;
	if (!h || !path) { free(h); dl_error("dlopen %s: out of memory", file); return NULL; }
	strcpy(path, file);
	const sys_prx_id_t id = sys_prx_load_module(file, 0, NULL);
	if (id < 0) { free(path); free(h); dl_error("dlopen %s: cannot load the module (%#x)", file, (unsigned)id); return NULL; }
	int res = 0;
	const int rc = sys_prx_start_module(id, 0, NULL, &res, 0, NULL);
	if (rc < 0) {
		sys_prx_unload_module(id, 0, NULL);
		free(path); free(h);
		dl_error("dlopen %s: module_start failed (%#x)", file, (unsigned)rc);
		return NULL;
	}
	if (res != 0) {   /* the module asked not to stay resident: nothing to look up in it */
		sys_prx_unload_module(id, 0, NULL);
		free(path); free(h);
		dl_error("dlopen %s: module_start returned %d (not resident)", file, res);
		return NULL;
	}
	h->magic = DL_MAGIC;
	h->id = id;
	h->refs = 1;
	h->path = path;
	dl_lock();
	h->next = dl_open_list;
	dl_open_list = h;
	dl_unlock();
	return h;
}

/* With the lock held: the export with this NID in module h, or NULL. */
static void *lookup(dl_handle *h, uint32_t nid)
{
	sys_prx_module_info_v2_t info;
	char filename[256];
	sys_prx_segment_info_t segs[8];
	memset(&info, 0, sizeof info);
	info.size = sizeof info;
	info.filename = (sys_prx_user_pchar_t)(uintptr_t)filename;
	info.filename_size = sizeof filename;
	info.segments = (sys_prx_user_segment_vector_t)(uintptr_t)segs;
	info.segments_num = sizeof segs / sizeof segs[0];
	if (sys_prx_get_module_info(h->id, 0, (sys_prx_module_info_t *)&info) < 0 || !info.libent_addr) return NULL;
	const uint8_t *p = (const uint8_t *)(uintptr_t)info.libent_addr;
	const uint8_t *end = p + info.libent_size;
	while (p + sizeof(sys_prx_libent32_t) <= end) {
		const sys_prx_libent32_t *e = (const sys_prx_libent32_t *)p;
		if (e->structsize < sizeof(sys_prx_libent32_t)) break;
		const unsigned total = (unsigned)e->nfunc + e->nvar;   /* functions first, then variables */
		const uint32_t *nids = (const uint32_t *)(uintptr_t)e->nidtable;
		const uint32_t *adds = (const uint32_t *)(uintptr_t)e->addtable;
		for (unsigned i = 0; nids && adds && i < total; i++) {
			if (nids[i] == nid) return (void *)(uintptr_t)adds[i];   /* a function's descriptor, or a variable */
		}
		p += e->structsize;
	}
	return NULL;
}

void *dlsym(void *handle, const char *name)
{
	dl_handle *h = handle;
	if (!name) { dl_error("dlsym: no name"); return NULL; }
	const uint32_t nid = name_nid(name);
	void *r = NULL;
	dl_lock();
	if (!h || h == &dl_all) {
		for (dl_handle *m = dl_open_list; m && !r; m = m->next) r = lookup(m, nid);
	} else {
		int known = 0;
		for (dl_handle *m = dl_open_list; m; m = m->next) known |= m == h;
		if (!known || h->magic != DL_MAGIC) { dl_unlock(); dl_error("dlsym %s: not an open handle", name); return NULL; }
		r = lookup(h, nid);
	}
	dl_unlock();
	if (!r) dl_error("dlsym %s: not exported (NID %#010x)", name, (unsigned)nid);
	return r;
}

int dlclose(void *handle)
{
	dl_handle *h = handle;
	if (h == &dl_all) return 0;
	dl_lock();
	dl_handle **pp = &dl_open_list;
	while (*pp && *pp != h) pp = &(*pp)->next;
	if (!*pp) { dl_unlock(); dl_error("dlclose: not an open handle"); return -1; }
	if (--h->refs > 0) { dl_unlock(); return 0; }
	*pp = h->next;
	dl_unlock();
	int res = 0;
	int rc = sys_prx_stop_module(h->id, 0, NULL, &res, 0, NULL);
	const int urc = sys_prx_unload_module(h->id, 0, NULL);
	if (rc >= 0) rc = urc;
	h->magic = 0;
	free(h->path);
	free(h);
	if (rc < 0) { dl_error("dlclose: stop/unload failed (%#x)", (unsigned)rc); return -1; }
	return 0;
}

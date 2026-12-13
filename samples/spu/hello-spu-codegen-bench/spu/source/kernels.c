/* hello-spu-codegen-bench - the eleven kernels.
 *
 * Plain C with no SPU intrinsics, so the same file also builds on the host
 * (tests/host/spu-codegen-bench-kernels-test.sh), which is where the
 * expected checksums of the integer kernels come from.  Each kernel has a
 * setup step (not timed) and a run step (timed) that returns a checksum.
 * The shapes are the ones the SPU size work touches: short fixed-trip copy
 * loops, switch-heavy state machines, table lookups, data-dependent
 * branches and float loops with early exits.
 */
#include <stdint.h>
#include "kernels.h"

/* Every timed run is its own function, never inlined, starting on a
   128-byte boundary: a compiler change to one kernel then cannot move the
   code of another, so it cannot change another kernel's timing through
   instruction alignment. */
#define KERNEL_RUN static __attribute__((noinline, aligned(128))) uint32_t

static uint32_t rng;
static uint32_t rnd(void)
{
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;
}

static uint32_t mix(uint32_t h, uint32_t v)
{
    h ^= v;
    h *= 16777619u;
    return h ^ (h >> 15);
}

/* 1. copy_words: a 10-word copy inlined in several places, the loop shape
      that the -O2 vectorizer split into a vector body plus a scalar tail. */
#define CW_N 2048
static uint32_t cw_src[CW_N], cw_dst[CW_N];

static inline void copy10(uint32_t *d, const uint32_t *s, uint32_t key)
{
    for (int i = 0; i < 10; i++)
        d[i] = s[i] ^ key;
}

static void k_copy_words_setup(void)
{
    rng = 1;
    for (int i = 0; i < CW_N; i++) {
        cw_src[i] = rnd();
        cw_dst[i] = 0;
    }
}

KERNEL_RUN k_copy_words_run(void)
{
    for (uint32_t rep = 0; rep < 32; rep++)
        for (uint32_t i = 0; i + 10 <= CW_N; i += 13) {
            uint32_t j = (i * 7 + rep * 3) % (CW_N - 10);
            if (cw_src[i] & 1)
                copy10(&cw_dst[j], &cw_src[i], rep);
            else if (cw_src[i] & 2)
                copy10(&cw_dst[j], &cw_src[CW_N - 10 - i], rep + 1);
            else
                copy10(&cw_dst[(j + 5) % (CW_N - 10)], &cw_src[i / 2], rep + 2);
        }
    uint32_t h = 2166136261u;
    for (int i = 0; i < CW_N; i++)
        h = mix(h, cw_dst[i]);
    return h;
}

/* 2. state_machine: a byte tokenizer, the switch-in-a-loop shape that the
      jump threaders duplicate. */
#define SM_N 16384
static uint8_t sm_text[SM_N];

static void k_state_machine_setup(void)
{
    static const char alphabet[] = "abc 019_\"\\\n+-*(),;#xyz";
    rng = 2;
    for (int i = 0; i < SM_N; i++)
        sm_text[i] = (uint8_t)alphabet[rnd() % (sizeof(alphabet) - 1)];
}

enum { S_SPACE, S_IDENT, S_NUMBER, S_STRING, S_ESCAPE, S_COMMENT };

KERNEL_RUN k_state_machine_run(void)
{
    uint32_t state = S_SPACE, idents = 0, numbers = 0, strings = 0;
    uint32_t comments = 0, punct = 0, value = 0, h = 0;
    for (int i = 0; i < SM_N; i++) {
        uint32_t c = sm_text[i];
        int alpha = (c >= 'a' && c <= 'z') || c == '_';
        int digit = c >= '0' && c <= '9';
        switch (state) {
        case S_SPACE:
            if (alpha) { state = S_IDENT; idents++; h = mix(h, c); }
            else if (digit) { state = S_NUMBER; numbers++; value = c - '0'; }
            else if (c == '"') { state = S_STRING; strings++; }
            else if (c == '#') { state = S_COMMENT; comments++; }
            else if (c != ' ' && c != '\n') punct++;
            break;
        case S_IDENT:
            if (alpha || digit) h = mix(h, c);
            else { state = S_SPACE; i--; }
            break;
        case S_NUMBER:
            if (digit) value = value * 10 + (c - '0');
            else { h = mix(h, value); state = S_SPACE; i--; }
            break;
        case S_STRING:
            if (c == '\\') state = S_ESCAPE;
            else if (c == '"') state = S_SPACE;
            else if (c == '\n') { state = S_SPACE; punct++; }
            break;
        case S_ESCAPE:
            state = S_STRING;
            break;
        case S_COMMENT:
            if (c == '\n') state = S_SPACE;
            break;
        }
    }
    return mix(mix(mix(h, idents), mix(numbers, strings)), mix(comments, punct));
}

/* 3. crc32: table-driven, the load-and-xor loop. */
#define CRC_N 16384
static uint8_t crc_buf[CRC_N];
static uint32_t crc_table[256];

static void k_crc32_setup(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
    rng = 3;
    for (int i = 0; i < CRC_N; i++)
        crc_buf[i] = (uint8_t)rnd();
}

KERNEL_RUN k_crc32_run(void)
{
    uint32_t crc = 0xffffffffu;
    for (int rep = 0; rep < 4; rep++)
        for (int i = 0; i < CRC_N; i++)
            crc = crc_table[(crc ^ crc_buf[i]) & 0xff] ^ (crc >> 8);
    return crc ^ 0xffffffffu;
}

/* 4. sort: insertion sort, data-dependent branches and short loops. */
#define SORT_N 768
static int32_t sort_buf[SORT_N];

static void k_sort_setup(void)
{
    rng = 4;
    for (int i = 0; i < SORT_N; i++)
        sort_buf[i] = (int32_t)(rnd() % 100000u) - 50000;
}

KERNEL_RUN k_sort_run(void)
{
    for (int i = 1; i < SORT_N; i++) {
        int32_t v = sort_buf[i];
        int j = i - 1;
        while (j >= 0 && sort_buf[j] > v) {
            sort_buf[j + 1] = sort_buf[j];
            j--;
        }
        sort_buf[j + 1] = v;
    }
    uint32_t h = 0;
    for (int i = 0; i < SORT_N; i++)
        h = mix(h, (uint32_t)sort_buf[i] + (uint32_t)i);
    return h;
}

/* 5. ray_box: slab tests with early exits; float. */
#define RB_RAYS 512
#define RB_BOXES 48
static float rb_org[RB_RAYS][3], rb_inv[RB_RAYS][3];
static float rb_min[RB_BOXES][3], rb_max[RB_BOXES][3];

static float frnd(float lo, float hi)
{
    return lo + (hi - lo) * (float)(rnd() & 0xffff) * (1.0f / 65536.0f);
}

static void k_ray_box_setup(void)
{
    rng = 5;
    for (int r = 0; r < RB_RAYS; r++)
        for (int a = 0; a < 3; a++) {
            float d = frnd(0.25f, 1.0f);
            rb_org[r][a] = frnd(-40.0f, 40.0f);
            rb_inv[r][a] = (rnd() & 1) ? 1.0f / d : -1.0f / d;
        }
    for (int b = 0; b < RB_BOXES; b++)
        for (int a = 0; a < 3; a++) {
            float c = frnd(-30.0f, 30.0f), e = frnd(1.0f, 6.0f);
            rb_min[b][a] = c - e;
            rb_max[b][a] = c + e;
        }
}

KERNEL_RUN k_ray_box_run(void)
{
    uint32_t hits = 0, nearest_sum = 0;
    for (int r = 0; r < RB_RAYS; r++) {
        float best = 1.0e30f;
        int best_box = -1;
        for (int b = 0; b < RB_BOXES; b++) {
            float tmin = 0.0f, tmax = best;
            int a;
            for (a = 0; a < 3; a++) {
                float t0 = (rb_min[b][a] - rb_org[r][a]) * rb_inv[r][a];
                float t1 = (rb_max[b][a] - rb_org[r][a]) * rb_inv[r][a];
                if (t0 > t1) { float t = t0; t0 = t1; t1 = t; }
                if (t0 > tmin) tmin = t0;
                if (t1 < tmax) tmax = t1;
                if (tmin > tmax)
                    break;
            }
            if (a == 3) {
                best = tmin;
                best_box = b;
            }
        }
        if (best_box >= 0) {
            hits++;
            nearest_sum += (uint32_t)best_box * (uint32_t)(r + 1);
        }
    }
    return mix(hits, nearest_sum);
}

/* 6. particles: integrate with wall bounces; float with branches. */
#define PT_N 1024
static float pt_p[PT_N][3], pt_v[PT_N][3];

static void k_particles_setup(void)
{
    rng = 6;
    for (int i = 0; i < PT_N; i++)
        for (int a = 0; a < 3; a++) {
            pt_p[i][a] = frnd(-9.0f, 9.0f);
            pt_v[i][a] = frnd(-2.0f, 2.0f);
        }
}

KERNEL_RUN k_particles_run(void)
{
    uint32_t bounces = 0;
    for (int step = 0; step < 32; step++)
        for (int i = 0; i < PT_N; i++) {
            pt_v[i][1] -= 0.0625f;
            for (int a = 0; a < 3; a++) {
                float p = pt_p[i][a] + pt_v[i][a] * 0.125f;
                if (p > 10.0f) { p = 10.0f; pt_v[i][a] = -pt_v[i][a] * 0.75f; bounces++; }
                else if (p < -10.0f) { p = -10.0f; pt_v[i][a] = -pt_v[i][a] * 0.75f; bounces++; }
                pt_p[i][a] = p;
            }
        }
    uint32_t h = bounces;
    for (int i = 0; i < PT_N; i++)
        h = mix(h, (uint32_t)(int32_t)(pt_p[i][0] * 4.0f + 64.0f));
    return h;
}

/* 7. lz_decode: literal runs and back-references, byte copies with
      variable lengths and a token switch. */
#define LZ_OUT 16384
#define LZ_TOK 4096
static uint16_t lz_tok[LZ_TOK][2]; /* kind/length, offset or literal seed */
static int lz_ntok;
static uint8_t lz_out[LZ_OUT];

static void k_lz_decode_setup(void)
{
    int produced = 0;
    rng = 7;
    lz_ntok = 0;
    while (lz_ntok < LZ_TOK) {
        uint32_t r = rnd();
        uint32_t len = 3 + (r % 18);
        if (produced < 64 || (r & 0x300) == 0) {
            lz_tok[lz_ntok][0] = (uint16_t)len;            /* literal run */
            lz_tok[lz_ntok][1] = (uint16_t)(rnd() & 0xffff);
        } else {
            uint32_t off = 1 + rnd() % (uint32_t)(produced < 4000 ? produced : 4000);
            lz_tok[lz_ntok][0] = (uint16_t)(len | 0x8000u); /* match */
            lz_tok[lz_ntok][1] = (uint16_t)off;
        }
        produced += (int)len;
        lz_ntok++;
        if (produced > LZ_OUT - 32)
            break;
    }
}

KERNEL_RUN k_lz_decode_run(void)
{
    int o = 0;
    for (int t = 0; t < lz_ntok; t++) {
        uint32_t len = lz_tok[t][0] & 0x7fffu;
        uint32_t arg = lz_tok[t][1];
        switch (lz_tok[t][0] >> 15) {
        case 0:
            for (uint32_t i = 0; i < len; i++) {
                arg = arg * 75u + 74u;
                lz_out[o++] = (uint8_t)(arg >> 3);
            }
            break;
        default:
            for (uint32_t i = 0; i < len; i++, o++)
                lz_out[o] = lz_out[o - (int)arg];
            break;
        }
    }
    uint32_t h = (uint32_t)o;
    for (int i = 0; i < o; i++)
        h = mix(h, lz_out[i]);
    return h;
}

/* 8. mat4_transform: straight-line float math, the vector-friendly case. */
#define MT_N 1024
static float mt_m[16];
static float mt_in[MT_N][4], mt_out[MT_N][4];

static void k_mat4_transform_setup(void)
{
    rng = 8;
    for (int i = 0; i < 16; i++)
        mt_m[i] = frnd(-1.0f, 1.0f);
    for (int i = 0; i < MT_N; i++)
        for (int a = 0; a < 4; a++)
            mt_in[i][a] = frnd(-8.0f, 8.0f);
}

KERNEL_RUN k_mat4_transform_run(void)
{
    for (int rep = 0; rep < 8; rep++)
        for (int i = 0; i < MT_N; i++)
            for (int r = 0; r < 4; r++)
                mt_out[i][r] = mt_m[r * 4 + 0] * mt_in[i][0] + mt_m[r * 4 + 1] * mt_in[i][1]
                             + mt_m[r * 4 + 2] * mt_in[i][2] + mt_m[r * 4 + 3] * mt_in[i][3];
    uint32_t h = 0;
    for (int i = 0; i < MT_N; i++)
        h = mix(h, (uint32_t)(int32_t)(mt_out[i][0] * 8.0f + mt_out[i][3]));
    return h;
}

/* 9. record_gather: a copy of a run-time number of words into a local
      record (4 to 64 bytes), the loop the -O2 vectorizer turned into a
      vector body plus a scalar tail.  The closed experiment in PR #443
      changed this kernel. */
#define RG_WORDS 4096
static uint32_t rg_store[RG_WORDS];
static uint32_t rg_query[1024];
typedef struct { uint32_t w[16]; } record;
static inline void fetch(record *out, uint32_t at, uint32_t bytes)
{
    const uint32_t *from = &rg_store[at % (RG_WORDS - 16)];
    uint32_t *to = out->w;
    for (uint32_t i = 0; i < bytes / 4; i++)
        to[i] = from[i];
}
static void k_record_gather_setup(void)
{
    rng = 9;
    for (int i = 0; i < RG_WORDS; i++)
        rg_store[i] = rnd();
    for (int i = 0; i < 1024; i++)
        rg_query[i] = rnd();
}
KERNEL_RUN k_record_gather_run(void)
{
    uint32_t h = 0;
    for (int rep = 0; rep < 8; rep++)
        for (int q = 0; q < 1024; q++) {
            uint32_t k = rg_query[q] + (uint32_t)rep;
            record a, b, c;
            fetch(&a, k, 4 + 4 * (k & 15));
            fetch(&b, k >> 4, 16);
            fetch(&c, k >> 8, 12 + 4 * ((k >> 4) & 7));
            h = mix(h, a.w[0] + b.w[3] + c.w[2]);
            if (k & 0x100) h = mix(h, a.w[(k & 15)] ^ c.w[1]);
        }
    return h;
}

/* 10. entity_flags: entity updates with early returns, helpers that set
       result flags, and later tests of the same flags; the shape that jump
       threading duplicates.  The closed experiment in PR #444
       changed this kernel. */
#define EF_N 512
typedef struct { int32_t pos[2], vel[2]; uint32_t flags, kind, age, life; } entity;
static entity ef[EF_N];
enum {
    F_ALIVE = 1, F_REST = 2, F_HIT_WALL = 4, F_HIT_WATER = 8, F_IN_AIR = 16,
    F_IN_WATER = 32, F_DIES_AIR = 64, F_DIES_WATER = 128, F_ATTACHED = 256
};
static void k_entity_flags_setup(void)
{
    rng = 10;
    for (int i = 0; i < EF_N; i++) {
        entity *e = &ef[i];
        e->pos[0] = (int32_t)(rnd() % 4096) - 2048;
        e->pos[1] = (int32_t)(rnd() % 4096);
        e->vel[0] = (int32_t)(rnd() % 64) - 32;
        e->vel[1] = (int32_t)(rnd() % 64) - 32;
        e->flags = F_ALIVE | (rnd() & (F_DIES_AIR | F_DIES_WATER | F_ATTACHED));
        e->kind = rnd() % 5;
        e->age = 0;
        e->life = 40 + rnd() % 200;
    }
}
static int step_forces(entity *e, uint32_t *result)
{
    if (e->kind == 4) return 0;
    e->vel[1] -= 2;
    if (e->pos[1] < 600) {
        *result |= F_IN_WATER;
        e->vel[0] -= e->vel[0] >> 3;
        e->vel[1] -= e->vel[1] >> 3;
    } else {
        *result |= F_IN_AIR;
    }
    return 1;
}
static void step_move(entity *e, uint32_t *result)
{
    for (int a = 0; a < 2; a++) {
        int32_t p = e->pos[a] + e->vel[a];
        if (p > 2047) {
            p = 2047;
            e->vel[a] = -e->vel[a] / 2;
            *result |= F_HIT_WALL;
        }
        else if (p < (a ? 0 : -2048)) {
            p = a ? 0 : -2048;
            e->vel[a] = -e->vel[a] / 2;
            *result |= a ? F_HIT_WATER : F_HIT_WALL;
        }
        e->pos[a] = p;
    }
}
enum { R_FREE, R_EVENT, R_UPDATED };
static int entity_update(entity *e, uint32_t *events)
{
    uint32_t result = 0;
    entity saved;
    if (!(e->flags & F_ALIVE)) return R_FREE;
    if (e->flags & F_ATTACHED) {
        if (++e->age > e->life)
            e->flags &= ~F_ALIVE;
        return R_EVENT;
    }
    saved = *e;
    e->age++;
    if (e->age >= e->life && e->kind != 3) {
        *e = saved;
        e->flags &= ~F_ALIVE;
        return R_EVENT;
    }
    if (e->flags & F_REST) return R_UPDATED;
    if (!step_forces(e, &result)) {
        *e = saved;
        e->kind = 0;
        return R_EVENT;
    }
    step_move(e, &result);
    if ((result & (F_HIT_WALL | F_HIT_WATER)) ||
        ((result & F_IN_AIR) && (e->flags & F_DIES_AIR)) ||
        ((result & F_IN_WATER) && (e->flags & F_DIES_WATER))) {
        *events = mix(*events, result ^ (uint32_t)e->kind);
        if (result & F_HIT_WATER) e->flags &= ~F_ALIVE;
        return R_EVENT;
    }
    if (e->vel[0] * e->vel[0] + e->vel[1] * e->vel[1] < 4) e->flags |= F_REST;
    return R_UPDATED;
}
KERNEL_RUN k_entity_flags_run(void)
{
    uint32_t events = 0, counts[3] = { 0, 0, 0 };
    for (int step = 0; step < 48; step++)
        for (int i = 0; i < EF_N; i++)
            counts[entity_update(&ef[i], &events)]++;
    uint32_t h = mix(mix(events, counts[0]), mix(counts[1], counts[2]));
    for (int i = 0; i < EF_N; i++)
        h = mix(h, (uint32_t)ef[i].pos[0] ^ ef[i].flags);
    return h;
}

/* Dispatch by index.  A switch, not a table of function pointers: SPU
   images are position-independent, and a pointer table would need run-time
   relocations. */
/* 11. bulk_copy: copy and clear loops over run-time lengths from 1 KB to
       8 KB; at -O3 GCC may turn them into memcpy and memset calls.  The
       destination starts full of nonzero words and every word of it is
       summed after each copy and clear, so a missed copy or clear changes
       the checksum (the sum loop is the same with every compiler). */
#define BC_WORDS 2048
static uint32_t bc_src[BC_WORDS], bc_dst[BC_WORDS];
static void k_bulk_copy_setup(void)
{
    rng = 11;
    for (int i = 0; i < BC_WORDS; i++)
        bc_src[i] = rnd();
    for (int i = 0; i < BC_WORDS; i++)
        bc_dst[i] = rnd() | 1;
}
KERNEL_RUN k_bulk_copy_run(void)
{
    uint32_t h = 0;
    for (int rep = 0; rep < 16; rep++) {
        uint32_t n = 256 + bc_src[rep] % (BC_WORDS - 256);
        for (uint32_t i = 0; i < n; i++)
            bc_dst[i] = bc_src[i];
        for (uint32_t i = n; i < BC_WORDS; i++)
            bc_dst[i] = 0;
        uint32_t sum = 0;
        for (uint32_t i = 0; i < BC_WORDS; i++)
            sum += bc_dst[i] ^ (i * 0x9e3779b9u);
        h = mix(h, sum ^ n);
    }
    return h;
}

void bench_setup(int k)
{
    switch (k) {
    case 0: k_copy_words_setup(); break;
    case 1: k_state_machine_setup(); break;
    case 2: k_crc32_setup(); break;
    case 3: k_sort_setup(); break;
    case 4: k_ray_box_setup(); break;
    case 5: k_particles_setup(); break;
    case 6: k_lz_decode_setup(); break;
    case 7: k_mat4_transform_setup(); break;
    case 8: k_record_gather_setup(); break;
    case 9: k_entity_flags_setup(); break;
    default: k_bulk_copy_setup(); break;
    }
}

uint32_t bench_run(int k)
{
    switch (k) {
    case 0: return k_copy_words_run();
    case 1: return k_state_machine_run();
    case 2: return k_crc32_run();
    case 3: return k_sort_run();
    case 4: return k_ray_box_run();
    case 5: return k_particles_run();
    case 6: return k_lz_decode_run();
    case 7: return k_mat4_transform_run();
    case 8: return k_record_gather_run();
    case 9: return k_entity_flags_run();
    default: return k_bulk_copy_run();
    }
}

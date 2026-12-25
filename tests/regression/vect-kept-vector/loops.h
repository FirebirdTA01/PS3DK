/* Six loops that GCC 16.1 vectorised wrongly at -O3, and checks of their
   results.  The checks read through volatile pointers, so that they are not
   vectorised themselves. */
#ifndef VECT_KEPT_VECTOR_LOOPS_H
#define VECT_KEPT_VECTOR_LOOPS_H

enum { TURNS = 12, STORE_TURNS = 44, ROWS = 16, SIZE = 528 };

static int out[SIZE] __attribute__((aligned(16)));
static int in[SIZE] __attribute__((aligned(16)));
static int want[SIZE];
static short samples[2 * SIZE] __attribute__((aligned(16)));

/* A load group with a gap: 4 elements of every 16, not aligned. */
__attribute__((noinline, noclone))
static void gap(int *restrict a, const int *restrict b, int n)
{
    for (int i = 0; i < n; i++) {
        a[4 * i] = b[16 * i + 1];
        a[4 * i + 1] = b[16 * i + 2];
        a[4 * i + 2] = b[16 * i + 3];
        a[4 * i + 3] = b[16 * i + 4];
    }
}

static int gap_is_wrong(const volatile int *a, const volatile int *b)
{
    for (int i = 0; i < 4 * TURNS; i++)
        if (a[i] != b[i / 4 * 16 + i % 4 + 1])
            return 1;
    return 0;
}

/* One element for four: the load moves by less than a vector. */
__attribute__((noinline, noclone))
static void splat(int *restrict a, const int *restrict b, int n)
{
    for (int i = 0; i < n; i++) {
        a[4 * i] = b[i];
        a[4 * i + 1] = b[i];
        a[4 * i + 2] = b[i];
        a[4 * i + 3] = b[i];
    }
}

static int splat_is_wrong(const volatile int *a, const volatile int *b)
{
    for (int i = 0; i < 4 * TURNS; i++)
        if (a[i] != b[i / 4])
            return 1;
    return 0;
}

/* Loads of what earlier turns stored (GCC PR127407).  Every element is stored
   once, so the statements still hold after the loop. */
__attribute__((noinline, noclone))
static void order(int *restrict a, const int *restrict b, int n)
{
    for (int i = 0; i < n; i++) {
        a[4 * i + 8] = b[4 * i + 4] - a[4 * i + 3];
        a[4 * i + 9] = b[4 * i + 5] - a[4 * i + 4];
        a[4 * i + 10] = b[4 * i + 6] - a[4 * i + 5];
    }
}

static int order_is_wrong(const volatile int *a, const volatile int *b)
{
    for (int i = 0; i < TURNS; i++)
        for (int k = 0; k < 3; k++)
            if (a[4 * i + 8 + k] != b[4 * i + 4 + k] - a[4 * i + 3 + k])
                return 1;
    return 0;
}

/* Stores to what the next turn loads. */
__attribute__((noinline, noclone))
static void store(int *restrict a, int *restrict b)
{
    for (int i = 0; i < STORE_TURNS; i++) {
        b[3 * i + 5] += b[3 * i];
        a[3 * i] = b[3 * i];
        b[3 * i] = b[3 * i + 5];
        b[3 * i + 1] = b[3 * i + 5];
    }
}

/* The same loop on w, which has the old values of b, one element at a time. */
static int store_is_wrong(const volatile int *b, volatile int *w)
{
    for (int i = 0; i < STORE_TURNS; i++) {
        w[3 * i + 5] += w[3 * i];
        w[3 * i] = w[3 * i + 5];
        w[3 * i + 1] = w[3 * i + 5];
    }
    for (int i = 0; i < 3 * STORE_TURNS + 3; i++)
        if (b[i] != w[i])
            return 1;
    return 0;
}

/* Blocks out of a picture: the difference of two with 16 bytes of every 128,
   and the sum of one with 8 shorts of every 64.  One vector is one row. */
__attribute__((noinline, noclone))
static int rows(const unsigned char *a, const unsigned char *b)
{
    int sum = 0;
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < 16; x++)
            sum += __builtin_abs(a[128 * y + x] - b[128 * y + x]);
    return sum;
}

__attribute__((noinline, noclone))
static int halves(const short *a)
{
    int sum = 0;
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < 8; x++)
            sum += a[64 * y + x];
    return sum;
}

static int rows_are_wrong(int o)
{
    const unsigned char *a = (const unsigned char *)in + o, *b = (const unsigned char *)out + o / 2;
    const volatile unsigned char *va = a, *vb = b;
    int sum = 0;
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < 16; x++) {
            int d = va[128 * y + x] - vb[128 * y + x];
            sum += d < 0 ? -d : d;
        }
    return rows(a, b) != sum;
}

static int halves_are_wrong(int o)
{
    const short *a = samples + o;
    const volatile short *va = a;
    int sum = 0;
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < 8; x++)
            sum += va[64 * y + x];
    return halves(a) != sum;
}

static void fill(void)
{
    volatile int *a = out, *b = in, *w = want;
    for (int i = 0; i < SIZE; i++) {
        a[i] = i * 7;
        b[i] = w[i] = i * i + 3;
    }
}

/* A bit for each loop that is wrong: 1 gap, 2 splat, 4 store, 8 order, 16 rows,
   32 halves. */
static unsigned vect_kept_run(void)
{
    unsigned bad = 0;
    for (int o = 0; o < 4; o++) {   /* every alignment of the loads */
        int *b = in + o;
        fill();
        gap(out, b, TURNS);
        bad |= gap_is_wrong(out, b);
        fill();
        splat(out, b, TURNS);
        bad |= splat_is_wrong(out, b) << 1;
        fill();
        store(out, b);
        bad |= store_is_wrong(b, want + o) << 2;
        fill();
        order(out, b, TURNS);
        bad |= order_is_wrong(out, b) << 3;
    }
    fill();
    for (int o = 0; o < 16; o++)
        bad |= rows_are_wrong(o) << 4;
    __builtin_memcpy(samples, in, sizeof samples);
    for (int o = 0; o < 8; o++)
        bad |= halves_are_wrong(o) << 5;
    return bad;
}

#endif

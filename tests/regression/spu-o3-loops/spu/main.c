/* Loops that the SPU compiler got wrong at -O3.  Each one is also run through
   volatile pointers, which keeps the compiler from combining anything.  The
   exit status is the mask of the wrong ones: 1 copy, 2 add, 4 loop, 8 vector. */
#define NOIPA __attribute__((noipa))

enum { BYTES = 32, TURNS = 8, LONGS = 16 };

typedef long long v2di __attribute__((vector_size(16)));

static unsigned char out[BYTES], want[BYTES];
static long long numbers[LONGS] __attribute__((aligned(16)));

/* The bytes around the start of a local array, which is the start of the
   frame as well: patch 0062. */
#define COPY(l) do { \
        for (int i = 0; i < n / 2; i++) l[i + 1] += l[i + 5]; \
        for (int i = 0; i < n; i++) { l[i + 1] = l[i] & 4 ? l[i] : 0; l[i + 7] = l[i]; } \
    } while (0)
#define ADD(l) do { \
        for (int i = 0; i < n / 2; i++) l[i + 2] += l[i + 5] - l[i + 3]; \
        for (int i = 0; i < n; i++) { l[i + 2] = l[i + 1] + 1; l[i + 7] = l[i + 1]; } \
    } while (0)
#define FUNCTION(name, type, LOOPS) \
    NOIPA static void name(int n, unsigned char *q) \
    { \
        type l[BYTES] __attribute__((aligned(16))); \
        for (int i = 0; i < BYTES; i++) l[i] = (unsigned char)(i * 26 + 81); \
        LOOPS(l); \
        for (int i = 0; i < BYTES; i++) q[i] = l[i]; \
    }
FUNCTION(copy, unsigned char, COPY)
FUNCTION(copy_plain, volatile unsigned char, COPY)
FUNCTION(add, unsigned char, ADD)
FUNCTION(add_plain, volatile unsigned char, ADD)

static int differ(void)
{
    const volatile unsigned char *a = out, *b = want;
    for (int i = 0; i < BYTES; i++)
        if (a[i] != b[i])
            return 1;
    return 0;
}

/* -x for two 64-bit integers at a time: patches 0063 and 0064. */
NOIPA static void negate(long long *a, int n)
{
    a = __builtin_assume_aligned(a, 16);
    for (int i = 0; i < n; i++)
        a[i] = -a[i];
}

NOIPA static v2di negate_vector(v2di a)
{
    return -a;
}

static long long number(int i)
{
    static const volatile long long some[LONGS] = {
        0, 1, -1, 0, 1LL << 32, 5, -(1LL << 32), 0x7fffffffffffffffLL,
        -0x7fffffffffffffffLL - 1, 0, 0xffffffffLL, -5, 0, 0, 7, -0x100000001LL
    };
    return some[i];
}

static long long minus(long long x)
{
    volatile unsigned long long zero = 0;
    return (long long)(zero - (unsigned long long)x);
}

int main(void)
{
    int bad = 0;
    for (int n = 1; n <= TURNS; n++) {
        copy(n, out);
        copy_plain(n, want);
        bad |= differ();
        add(n, out);
        add_plain(n, want);
        bad |= differ() << 1;
    }
    volatile long long *p = numbers;
    for (int i = 0; i < LONGS; i++)
        p[i] = number(i);
    negate(numbers, LONGS);
    for (int i = 0; i < LONGS; i++)
        bad |= (p[i] != minus(number(i))) << 2;
    for (int i = 0; i < LONGS; i += 2) {
        v2di r = negate_vector((v2di){ number(i), number(i + 1) });
        bad |= (r[0] != minus(number(i)) || r[1] != minus(number(i + 1))) << 3;
    }
    return bad;
}

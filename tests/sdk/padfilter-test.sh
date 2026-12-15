#!/usr/bin/env bash
# libpadfilter on the host: coefficients against the Butterworth formula,
# outputs against an exact integer model, limits, and error returns.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cc=${HOST_CC:-cc}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
python=$(command -v python3 || command -v python) || { echo "padfilter: FAIL: no python"; exit 1; }

mkdir -p "$work/inc/cell"
cp "$root/sdk/include/cell/padfilter.h" "$work/inc/cell/"
printf '#define CELL_OK 0\n' > "$work/inc/cell/error.h"
cat > "$work/host.c" <<'C'
#include <stdio.h>
#include <string.h>
#include <cell/padfilter.h>
static const unsigned edge[] = {0, 1, 511, 512, 513, 1022, 1023};
int main(void)
{
    CellPadFilterIIRSos s, t;
    memset(&t, 0x55, sizeof t);
    for (int c = -1; c <= 3; c++) {
        memset(&s, 0x55, sizeof s);
        int r = cellPadFilterIIRInit(&s, c);
        printf("init %d %08x %d", c, (unsigned)r, memcmp(&s, &t, sizeof s) == 0);
        printf(" %d %d %d %d %d %d %d %d\n", (int)s.u[0], (int)s.u[1], (int)s.u[2],
               (int)s.a1, (int)s.a2, (int)s.b0, (int)s.b1, (int)s.b2);
    }
    printf("null %08x\n", (unsigned)cellPadFilterIIRInit(0, 0));
    for (int c = 0; c < 3; c++) {
        for (unsigned k = 0; k < sizeof edge / sizeof edge[0]; k++) {
            cellPadFilterIIRInit(&s, c);
            for (int i = 0; i < 300; i++)
                printf("out %d %u %u\n", c, edge[k], (unsigned)cellPadFilterIIRFilter(&s, edge[k]));
        }
        unsigned x = 12345;
        cellPadFilterIIRInit(&s, c);
        for (int i = 0; i < 5000; i++) {
            x = x * 1103515245u + 12345u;
            /* runs of full-scale values reach both limits */
            unsigned in = (i / 40) % 3 == 0 ? (x >> 16) & 1023 : (i / 40) % 3 == 1 ? 1023 : 0;
            printf("run %d %u %u\n", c, in, (unsigned)cellPadFilterIIRFilter(&s, in));
        }
    }
    return 0;
}
C
"$cc" -std=c11 -O1 -Wall -Wextra -Werror -I"$work/inc" "$work/host.c" \
    "$root/sdk/libpadfilter/padfilter.c" -o "$work/host"
"$work/host" | tr -d '\r' > "$work/out.txt"

"$python" - "$work/out.txt" <<'PY'
import math, sys

def design(fc):
    k = math.tan(math.pi * fc / 2)
    d = 1 + math.sqrt(2) * k + k * k
    return [int(v * 16384) for v in (2 * (1 - k * k) / d, -(1 - math.sqrt(2) * k + k * k) / d,
                                     k * k / d, 2 * k * k / d, k * k / d)]

coef = [design(fc) for fc in (0.5, 0.2, 0.1)]
bad, rows, low, high = [], {'init': 0, 'out': 0, 'run': 0, 'null': 0}, 0, 0

def expect(what, got, want):
    if got != want:
        bad.append('%s: got %s, want %s' % (what, got, want))

state = key = None
for line in open(sys.argv[1]):
    f = line.split()
    rows[f[0]] += 1
    if f[0] == 'null':
        expect('null', f[1], '80121401')
    elif f[0] == 'init':
        c = int(f[1])
        if 0 <= c < 3:
            expect('init %d' % c, f[2:3] + f[4:], ['00000000', '0', '0', '0'] + [str(v) for v in coef[c]])
        else:
            expect('init %d' % c, f[2:4], ['80121401', '1'])
    else:
        c, x, got = int(f[1]), int(f[2]), int(f[3])
        now = (f[0], c, x if f[0] == 'out' else None)
        if now != key:
            key, state = now, (0, 0)
        a1, a2, b0, b1, b2 = coef[c]
        w = (x - 512) * 16 + ((a1 * state[0] + a2 * state[1] + 8192) >> 14)
        y = (b0 * w + b1 * state[0] + b2 * state[1] + 8192) >> 14
        raw = (y >> 4) + 512
        low += raw < 0
        high += raw > 1023
        state = (w, state[0])
        expect('%s row %d' % (' '.join(f[:3]), rows[f[0]]), got, min(1023, max(0, raw)))

expect('row counts', rows, {'init': 5, 'out': 6300, 'run': 15000, 'null': 1})
if not low or not high:
    bad.append('the inputs never reached both output limits (%d low, %d high)' % (low, high))
for b in bad[:10]:
    print('padfilter: FAIL:', b)
if bad:
    sys.exit('padfilter: %d failure(s)' % len(bad))
print('padfilter: PASS (%d outputs, %d limited low, %d limited high)' % (rows['out'] + rows['run'], low, high))
PY

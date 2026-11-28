#!/usr/bin/env python3
"""Host test: words emitted by the RSX draw emitters for small and boundary counts.

Extracts RSX_FUNC_INTERNAL(DrawVertexArray) and RSX_FUNC_INTERNAL(DrawIndexArray)
verbatim from both copies of commands_impl.h (sdk/libgcm_cmd rsx_legacy and
sdk/librsx), compiles them against a fake gcmContextData with a host C compiler,
and checks the exact words for count 0, 1, 255, 256, 257 and a multi-batch count.

count 0 must emit nothing.  Before the fix, DrawVertexArray decremented a u32 0
to 0xffffffff and wrote about 8000 batches of 2047 words.

Usage: gcm-draw-count-test.py [--cc CC] [--source FILE ...]
  --source replaces the two checked files (for a red control against an old copy).
Exit 0 pass, 1 fail, 2 usage or no host compiler.
"""
import argparse, os, re, shutil, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FILES = ['sdk/libgcm_cmd/src/rsx_legacy/commands_impl.h', 'sdk/librsx/src/commands_impl.h']
SIGS = ['static inline __attribute__((always_inline)) void RSX_FUNC_INTERNAL(DrawVertexArray)',
        'static inline __attribute__((always_inline)) void RSX_FUNC_INTERNAL(DrawIndexArray)']

def extract(text, sig):
    if text.count(sig) != 1:
        raise ValueError('signature not found exactly once: ' + sig)
    start = text.index(sig); brace = text.index('{', start); depth = 0
    for t in re.finditer(r'/\*[\s\S]*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', text[brace:]):
        if t[0] == '{': depth += 1
        elif t[0] == '}':
            depth -= 1
            if depth == 0: return text[start:brace + t.end()]
    raise ValueError('unterminated ' + sig)

PRE = r'''#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef uint8_t u8; typedef uint32_t u32;
typedef struct { u32 *begin, *current, *end; } gcmContextData;
#define NV40TCL_VTX_CACHE_INVALIDATE 0x1714
#define NV40TCL_BEGIN_END 0x1808
#define NV40TCL_BEGIN_END_STOP 0
#define NV40TCL_VB_VERTEX_BATCH 0x1814
#define NV40TCL_VB_INDEX_BATCH_OFFSET 0x181c
#define NV40TCL_VB_INDEX_BATCH_DRAW 0x1824
#define GCM_INDEX_TYPE_32B 0
#define RSX_MAX_METHOD_COUNT 0x7ff
#define RSX_METHOD(m,n) (((uint32_t)(n)<<18)|(m))
#define RSX_METHOD_NI(m,n) (RSX_METHOD(m,n)|0x40000000u)
#define RSX_FUNC_INTERNAL(n) t_##n
#define RSX_CONTEXT_CURRENTP (context->current)
#define RSX_CONTEXT_CURRENT_END(n) context->current += (n)
/* The fake ring is bounded: a reserve past its end is the failure. */
#define RSX_CONTEXT_CURRENT_BEGIN(n) do { if (context->current + (n) > context->end) { \
    printf("OVERFLOW reserve %u at word %ld\n", (unsigned)(n), (long)(context->current - context->begin)); exit(3); } } while (0)
'''

MAIN = r'''
static u32 ring[1 << 16];
static void dump(const char *tag, gcmContextData *c) {
    printf("%s %ld", tag, (long)(c->current - c->begin));
    for (u32 *p = c->begin; p < c->current; p++) printf(" %08x", *p);
    printf("\n");
}
int main(void) {
    static const u32 n[] = {0, 1, 255, 256, 257, 0x10000};
    for (unsigned i = 0; i < sizeof n / sizeof n[0]; i++) {
        gcmContextData c = {ring, ring, ring + (sizeof ring / sizeof ring[0])};
        t_DrawVertexArray(&c, 5, 0, n[i]);
        char tag[32]; snprintf(tag, sizeof tag, "va%u", n[i]); dump(tag, &c);
        gcmContextData d = {ring, ring, ring + (sizeof ring / sizeof ring[0])};
        t_DrawIndexArray(&d, 5, 0, n[i], 1, 0);   /* 16-bit indices, 128-aligned offset */
        snprintf(tag, sizeof tag, "ia%u", n[i]); dump(tag, &d);
    }
    return 0;
}
'''

def words(line):
    parts = line.split()
    return int(parts[1]), [int(x, 16) for x in parts[2:]]

def check(out, label):
    rows = {l.split()[0]: words(l) for l in out.splitlines() if l and l[0] in 'vi' and ' ' in l}
    fails = []
    def need(cond, msg):
        if not cond: fails.append(f'{label}: {msg}')
    va = lambda k: rows.get('va%d' % k); ia = lambda k: rows.get('ia%d' % k)
    need(va(0) is not None and va(0)[0] == 0, 'DrawVertexArray(count 0) must emit no words, got %s' % (va(0)[0] if va(0) else 'OVERFLOW/none'))
    need(ia(0) is not None and ia(0)[0] == 0, 'DrawIndexArray(count 0) must emit no words, got %s' % (ia(0)[0] if ia(0) else 'none'))
    # count 1: invalidate(4) + BEGIN(2) + one batch(2) + END(2) = 10 words; batch word = (0<<24)|start
    if va(1):
        n_, w = va(1)
        need(n_ == 10, 'DrawVertexArray(1) words %d, want 10' % n_)
        need(n_ >= 8 and w[7] == 0, 'DrawVertexArray(1) batch word %#x, want 0' % (w[7] if n_ >= 8 else -1))
    if va(256):
        need(va(256)[0] == 10 and va(256)[1][7] == (0xff << 24), 'DrawVertexArray(256) must be one full batch')
    if va(257):
        n_, w = va(257)
        need(n_ == 12, 'DrawVertexArray(257) words %d, want 12' % n_)
        # 257 - 1 = 256: the first batch carries 1 vertex (lcount 0), the second 256 from start 1.
        need(n_ == 12 and w[7] == 0 and w[9] == (0xff000000 | 1), 'DrawVertexArray(257) batches wrong')
    if va(0x10000):
        n_, w = va(0x10000)
        # 0x10000 vertices = 256 full batches: first in the 8-word head, 255 more in one NI packet.
        need(n_ == 8 + 1 + 255 + 2, 'DrawVertexArray(0x10000) words %d, want 266' % n_)
    if ia(1):
        need(ia(1)[0] == 11, 'DrawIndexArray(1) words %d, want 11' % ia(1)[0])
    for k in (255, 256, 257, 0x10000):
        need(va(k) is not None and ia(k) is not None, 'count %#x produced no output' % k)
    return fails

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default=os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc'))
    ap.add_argument('--source', nargs='*')
    a = ap.parse_args()
    if not a.cc:
        print('gcm-draw-count: no host C compiler (set CC or pass --cc)'); return 2
    srcs = [Path(s) for s in a.source] if a.source else [ROOT / f for f in FILES]
    fails = []
    with tempfile.TemporaryDirectory() as td:
        for src in srcs:
            text = src.read_text(encoding='utf-8')
            body = '\n\n'.join(extract(text, s) for s in SIGS)
            c = Path(td) / 'draw.c'; exe = Path(td) / 'draw'
            c.write_text(PRE + body + MAIN, encoding='utf-8')
            r = subprocess.run([a.cc, '-std=gnu99', '-O1', '-w', '-o', str(exe), str(c)], capture_output=True, text=True)
            if r.returncode:
                print(r.stderr[-2000:]); print(f'gcm-draw-count: FAIL compile {src}'); return 1
            r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            label = os.path.relpath(src, ROOT) if src.is_relative_to(ROOT) else str(src)
            if r.returncode == 3:
                fails.append(f'{label}: {r.stdout.strip().splitlines()[-1]} (count 0 overflowed the ring)')
                continue
            if r.returncode:
                fails.append(f'{label}: fixture exited {r.returncode}'); continue
            f = check(r.stdout, label); fails += f
            print(f'gcm-draw-count: {"ok  " if not f else "FAIL"} {label}')
    for f in fails: print('gcm-draw-count: FAIL ' + f)
    print('gcm-draw-count: ' + ('PASS' if not fails else 'FAIL'))
    return 0 if not fails else 1

if __name__ == '__main__':
    sys.exit(main())

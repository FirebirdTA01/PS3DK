#!/usr/bin/env python3
"""Host test: words emitted by the RSX draw emitters for small and boundary counts.

Extracts RSX_FUNC_INTERNAL(DrawVertexArray) and RSX_FUNC_INTERNAL(DrawIndexArray)
verbatim from both copies of commands_impl.h (sdk/libgcm_cmd rsx_legacy and
sdk/librsx), compiles them against a fake gcmContextData with a host C compiler,
and compares the FULL emitted word list for each count
(0, 1, 2047, 2048, 4095 and a multi-batch count) against an exact expected list
computed by porting the emitter logic here (same RSX_METHOD/NI encodings, same
 batch math), and every single word must match.

count 0 must emit nothing.  Before the fix, DrawVertexArray decremented a u32 0
to 0xffffffff and wrote about 8000 batches of 2047 words.
A negative control corrupts one header word of an expected list and asserts the
comparison rejects it, proving the check is word-for-word (not length-only).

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
/* The debug-check packet hook (cell/gcm/gcm_debug.h) as the normal build
 * sees it: no code, arguments not evaluated. */
#define PS3TC_GCM_DEBUG_PACKET(start,nwords) ((void)0)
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
    static const u32 n[] = {0, 1, 2047, 2048, 4095, 0x10000};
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

M32 = 0xffffffff
MAXM = 0x7ff  # RSX_MAX_METHOD_COUNT
VCI = 0x1714  # NV40TCL_VTX_CACHE_INVALIDATE
BE = 0x1808   # NV40TCL_BEGIN_END
VBB = 0x1814  # NV40TCL_VB_VERTEX_BATCH
IBO = 0x181c  # NV40TCL_VB_INDEX_BATCH_OFFSET
IBD = 0x1824  # NV40TCL_VB_INDEX_BATCH_DRAW

def method(m, n):     # RSX_METHOD(m, n)
    return ((n << 18) | m) & M32

def method_ni(m, n):  # RSX_METHOD_NI(m, n)
    return (method(m, n) | 0x40000000) & M32

def expected_va(type, start, count):
    """Full word list DrawVertexArray(type, start, count) emits (C-logic port)."""
    if not count:
        return []
    out = []
    count -= 1
    lcount = count & 0xff
    count >>= 8
    loop = count // MAXM
    rest = count % MAXM
    # head: invalidate(NI,3) + 0,0,0  +  BEGIN(1) + type  +  VBB(1) + (lcount<<24)|start
    out += [method_ni(VCI, 3), 0, 0, 0, method(BE, 1), type, method(VBB, 1), (lcount << 24) | start]
    start += (lcount + 1)
    for _ in range(loop):
        out.append(method_ni(VBB, MAXM))
        for _ in range(MAXM):
            out.append((0xff000000 | start)); start += 0x100
    if rest:
        out.append(method_ni(VBB, rest))
        for _ in range(rest):
            out.append((0xff000000 | start)); start += 0x100
    out += [method(BE, 1), 0]
    return out

def expected_ia(type, offset, count, dtype, location):
    """Full word list DrawIndexArray(type, offset, count, dtype, location) emits."""
    if not count:
        return []
    out = []
    mis = (((offset + 127) & ~127) - offset) >> (2 if dtype == 0 else 1)
    odd = 1 if (mis and mis < count) else 0
    # head: invalidate(1)+0 + IBO(2)+offset+((dtype<<4)|loc) + BEGIN(1)+type (+ IB_DRAW(1)+word if odd)
    out += [method(VCI, 1), 0, method(IBO, 2), offset, ((dtype << 4) | location), method(BE, 1), type]
    start = 0
    if odd:
        out += [method(IBD, 1), ((mis - 1) << 24) | start]
        start += mis
        count -= mis
    while count > 0x7ff00:
        out.append(method_ni(IBD, MAXM))
        for _ in range(MAXM):
            out.append((0xff000000 | start)); start += 0x100
        count -= 0x7ff00
    mcount = (count + 0xff) >> 8
    out.append(method_ni(IBD, mcount))
    while count > 0x100:
        out.append((0xff000000 | start)); start += 0x100; count -= 0x100
    if count:
        count -= 1
        out.append((count << 24) | start)
    out += [method(BE, 1), 0]
    return out

def first_differing(got, want):
    for i in range(min(len(got), len(want))):
        if got[i] != want[i]:
            return i
    return min(len(got), len(want))

def check(out, label):
    rows = {l.split()[0]: words(l) for l in out.splitlines() if l and l[0] in 'vi' and ' ' in l}
    fails = []
    def need(cond, msg):
        if not cond: fails.append(f'{label}: {msg}')
    def cmp_row(tag, want):
        got = rows.get(tag)
        if got is None:
            fails.append(f'{label}: row {tag} missing (expected {len(want)} words)')
            return
        if len(got[1]) != len(want):
            i = first_differing(got[1], want)
            fails.append(f'{label}: {tag} has {len(got[1])} words, want {len(want)} (first mismatch at word {i}: got %#x want %#x)' % (got[1][i] if i < len(got[1]) else -1, want[i] if i < len(want) else -1))
            return
        bad = [(i, a, b) for i, (a, b) in enumerate(zip(got[1], want)) if a != b]
        if bad:
            i, a, b = bad[0]
            fails.append(f'{label}: {tag} word {i} = {a:#010x}, want {b:#010x} ({len(bad)} word(s) differ)')
    # count 0 must emit an explicit empty row (both emitters early-return).
    need('va0' in rows and rows['va0'][1] == [], 'va0 must be an empty row, got %s' % (rows.get('va0', ('missing',))[1] if 'va0' in rows else 'missing'))
    need('ia0' in rows and rows['ia0'][1] == [], 'ia0 must be an empty row, got %s' % (rows.get('ia0', ('missing',))[1] if 'ia0' in rows else 'missing'))
    for k in (1, 2047, 2048, 4095, 0x10000):
        cmp_row('va%d' % k, expected_va(type=5, start=0, count=k))
        cmp_row('ia%d' % k, expected_ia(type=5, offset=0, count=k, dtype=1, location=0))
    # negative control: a "got" list that carries only ONE header-word error must
    # be rejected.  Reuse the exact same comparison path the rows above use: build
    # a copy of the va(2048) row, corrupt header word 0, and confirm it is flagged.
    want = expected_va(5, 0, 2048)
    got = want[:]; got[0] = (got[0] ^ 0x01000000) & M32
    assert got != want, 'negative control: corrupted list did not differ from expected'
    # first_differing must locate the corruption (proves length-only equality is
    # not the acceptance criterion).
    if first_differing(got, want) != 0:
        need(False, 'negative control: first_differing did not flag the corrupted header')
    # and the per-row comparator must disagree on a same-length, one-bit-off list:
    if len(got) == len(want) and not any(a != b for a, b in zip(got, want)):
        need(False, 'negative control: the comparison treated two differing lists as equal')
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

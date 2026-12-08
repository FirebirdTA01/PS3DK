#!/usr/bin/env python3
"""Static checks for the variable-size GCM Measure forms.

sdk/include/cell/gcm/gcm_measure_variable.h declares cellGcm<X>Measure /
cellGcm<X>MeasureSize for the commands the fixed-size generator
(scripts/gen-gcm-measure.py) does not admit; sdk/libgcm_cmd/src/
gcm_measure_variable.c defines them by running cellGcm<X> against a private
counting context.  This test checks, without a compiler:

  a. every Measure name in tests/sdk/gcm-measure-rejected.txt is declared in
     gcm_measure_variable.h (the rejected list is the generator's own output);
  b. no name is declared in both gcm_measure.h and gcm_measure_variable.h;
  c. every *AlignedPointer base has a Measure and no MeasureSize; every other
     base has both;
  d. every declaration has exactly one definition with the same signature, and
     no definition is undeclared;
  e. each definition either calls its own writer cellGcm<X>(&ms.c, ...) once,
     between ms_open and ms_close, or computes the three DrawInline
     AlignedPointer counts with ms_inline_aligned_words, or is one of the
     fixed-count commands
     (Finish 2, Flush 0, SetFlip 19, SetWaitFlip 4 words);
  f. a *Pointer Measure never stores through its pointer argument;
  g. the header is in sdk/Makefile HEADERS and is included by cell/gcm.h;
  h. the source allocates nothing (a Measure cannot fail);
  i. nothing can reenter a Measure while it holds the scratch: ms_open stops
     the profiler hooks and the debug checker (whose callback could measure)
     before it takes the scratch, and ms_close restores them after releasing
     it; src/debug/gcm_debug.c defines the checker side on its depth.
Exit 0 on PASS, 1 on any failure.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HDR = ROOT / 'sdk/include/cell/gcm/gcm_measure_variable.h'
SRC = ROOT / 'sdk/libgcm_cmd/src/gcm_measure_variable.c'
FIXED_HDR = ROOT / 'sdk/include/cell/gcm/gcm_measure.h'
REJECTED = ROOT / 'tests/sdk/gcm-measure-rejected.txt'
FIXED = {'Finish': 2, 'Flush': 0, 'SetFlip': 19, 'SetWaitFlip': 4}
# Writers that reserve more than they write: the Measure computes their words.
FORMULA = {'SetDrawInlineArrayAlignedPointer', 'SetDrawInlineIndexArray16AlignedPointer',
           'SetDrawInlineIndexArray32AlignedPointer'}
FORMULA_BODY = 'thisContext->current += ms_inline_aligned_words((uint32_t)thisContext->current, count);'

failures = []


def fail(msg):
    failures.append(msg)
    print('  FAIL', msg)


def norm(s):
    return re.sub(r'\s+', ' ', s).strip()


DECL = re.compile(r'^((?:void|uint32_t) (cellGcm(\w+?)(Measure|MeasureSize))\(([^)]*)\));$', re.M)
DEF = re.compile(r'^((?:void|uint32_t) (cellGcm(\w+?)(Measure|MeasureSize))\(([^)]*)\))\n\{\n(.*?)\n\}$', re.M | re.S)

hdr = HDR.read_text(encoding='utf-8')
src = SRC.read_text(encoding='utf-8')
decls = {m.group(2): norm(m.group(1)) for m in DECL.finditer(hdr)}
defs = {}
for m in DEF.finditer(src):
    if m.group(2) in defs:
        fail(f'd: {m.group(2)} defined twice')
    defs[m.group(2)] = (norm(m.group(1)), m.group(3), m.group(4), m.group(5), m.group(6))
print(f'gcm-measure-variable: {len(decls)} declarations, {len(defs)} definitions')

# a
rej = set()
for line in REJECTED.read_text(encoding='utf-8').splitlines():
    if line.startswith('#') or '|' not in line:
        continue
    rej.add(line.split('|')[0].strip())
missing = sorted(n + 'Measure' for n in rej if n + 'Measure' not in decls)
if missing:
    fail(f'a: rejected names without a Measure declaration: {missing}')

# b
fixed_names = set(re.findall(r'\b(cellGcm\w+Measure(?:Size)?)\(', FIXED_HDR.read_text(encoding='utf-8')))
both = sorted(fixed_names & set(decls))
if both:
    fail(f'b: declared in both headers: {both}')

# c
bases = {}
for name in decls:
    m = re.match(r'cellGcm(\w+?)(Measure|MeasureSize)$', name)
    bases.setdefault(m.group(1), set()).add(m.group(2))
for b, kinds in sorted(bases.items()):
    want = {'Measure'} if b.endswith('AlignedPointer') else {'Measure', 'MeasureSize'}
    if kinds != want:
        fail(f'c: {b} has {sorted(kinds)}, expected {sorted(want)}')

# d
for name, sig in decls.items():
    if name not in defs:
        fail(f'd: {name} declared, not defined')
    elif defs[name][0] != sig:
        fail(f'd: {name} definition signature differs: {defs[name][0]!r} vs {sig!r}')
for name in defs:
    if name not in decls:
        fail(f'd: {name} defined, not declared')

# e, f
for name, (sig, base, kind, params, body) in sorted(defs.items()):
    if base in FIXED:
        n = FIXED[base]
        want = f'thisContext->current += {n}u;' if kind == 'Measure' else f'return thisContext + {n}u;'
        if want not in body or 'ms_open' in body:
            fail(f'e: {name} is a fixed-count command and must be exactly {want!r}')
        continue
    if base in FORMULA:
        if FORMULA_BODY not in body or 'ms_open' in body or 'cellGcm' + base + '(' in body:
            fail(f'e: {name} must be exactly {FORMULA_BODY!r}')
        continue
    calls = re.findall(r'\bcellGcm' + base + r'\(&ms\.c\b', body)
    if len(calls) != 1:
        fail(f'e: {name} calls its writer {len(calls)} times (want 1)')
        continue
    i_open, i_call, i_close = body.find('ms_open('), body.find('cellGcm' + base + '(&ms.c'), body.find('ms_close(')
    if not (0 <= i_open < i_call < i_close):
        fail(f'e: {name} must call ms_open, then the writer, then ms_close')
    want_open = 'ms_open(&ms, thisContext);' if kind == 'Measure' else 'ms_open(&ms, 0);'
    if want_open not in body:
        fail(f'e: {name} must open the shadow with {want_open!r}')
    if base.endswith('Pointer'):
        pname = params.split(',')[-1].split('*')[-1].strip()
        if re.search(r'\*\s*' + pname + r'\s*=', body) or ', ' + pname + ')' in body:
            fail(f'f: {name} writes or forwards its pointer argument {pname!r}')

# g
mk = (ROOT / 'sdk/Makefile').read_text(encoding='utf-8')
if 'include/cell/gcm/gcm_measure_variable.h' not in mk:
    fail('g: gcm_measure_variable.h is not in sdk/Makefile HEADERS')
if '#include <cell/gcm/gcm_measure_variable.h>' not in (ROOT / 'sdk/include/cell/gcm.h').read_text(encoding='utf-8'):
    fail('g: cell/gcm.h does not include gcm_measure_variable.h')

# h
if re.search(r'\b(malloc|calloc|realloc|free|memalign)\s*\(', src):
    fail('h: gcm_measure_variable.c allocates memory; a Measure must not be able to fail')

# i
def body_of(fn):
    m = re.search(r'^static \w+ ' + fn + r'\([^)]*\)\n\{\n(.*?)\n\}$', src, re.M | re.S)
    return m.group(1) if m else ''
op, cl = body_of('ms_open'), body_of('ms_close')
order_open = [op.find('ps3dk_prof__measure_enter()'), op.find('MS_DEBUG_ENTER()'), op.find('ms_lock()')]
order_close = [cl.find('__atomic_store_n(&ms_scratch_busy, 0'), cl.find('MS_DEBUG_LEAVE()'), cl.find('ps3dk_prof__measure_leave()')]
if min(order_open) < 0 or order_open != sorted(order_open):
    fail('i: ms_open must call the profiler enter, then MS_DEBUG_ENTER, then ms_lock')
if min(order_close) < 0 or order_close != sorted(order_close):
    fail('i: ms_close must release the scratch, then MS_DEBUG_LEAVE, then the profiler leave')
dbg = (ROOT / 'sdk/libgcm_cmd/src/debug/gcm_debug.c').read_text(encoding='utf-8')
if 'void ps3tc_gcm_debug_measure_enter(void) { ++t_depth; }' not in dbg or \
   'void ps3tc_gcm_debug_measure_leave(void) { if (t_depth) --t_depth; }' not in dbg:
    fail('i: gcm_debug.c must define ps3tc_gcm_debug_measure_enter/leave on t_depth')
if '#define MS_DEBUG_ENTER() ps3tc_gcm_debug_measure_enter()' not in src:
    fail('i: MS_DEBUG_ENTER must call ps3tc_gcm_debug_measure_enter under CELL_GCM_DEBUG')

if failures:
    print(f'gcm-measure-variable-test: FAIL ({len(failures)})')
    sys.exit(1)
print('gcm-measure-variable-test: PASS')

#!/usr/bin/env python3
"""gen-gcm-measure.py admits a command only when its size is provably constant.

Copies the generator's inputs into a scratch tree, then for each mutation of
one supported command's native writer (ps3tc_gcm_state_alpha_func behind
cellGcmSetAlphaFunc) regenerates and requires cellGcmSetAlphaFunc to move to
tests/sdk/gcm-measure-rejected.txt with the expected reason, never to stay
supported.  Also checks the unmutated copy keeps it supported at 3 words, and
that an uncovered supported command (a battery main.c without the hand
checks) stops the generator.

usage: gcm-measure-gen-test.py
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
FILES = ['scripts/gen-gcm-measure.py', 'tests/sdk/gcm-measure-bases.txt', 'sdk/include/cell/gcm/gcm_command_c.h',
         'sdk/include/cell/gcm/gcm_state_native.h', 'tests/regression/gcm-measure-battery/main.c',
         'sdk/include/cell/gcm/gcm_cg_bridge.h', 'sdk/include/cell/gcm/gcm_debug.h', 'sdk/include/rsx/nv40.h',
         'sdk/include/rsx/gcm_sys.h']
ORIG = '    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);\n    if (!w) return;\n'
RES = '    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);\n    if (!w) return;\n'
TAIL = '    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);\n}'
MUTANTS = [
    # (name, replacement for ORIG, replacement for the writer's closing debug line or None, expected reason)
    ('second reservation', '    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);\n    (void)ps3tc_gcm_reserve(ctx, 1);\n    if (!w) return;\n',
     None, 'is not followed by if (!w) return'),
    ('non-literal count', '    uint32_t *w = ps3tc_gcm_reserve(ctx, 2 + (func & 1));\n    if (!w) return;\n',
     None, 'statement before the reservation: uint32_t *w = ps3tc_gcm_reserve(ctx, 2 + (func & 1))'),
    ('loop', '    for (uint32_t i = 0; i < 1; i++) (void)i;\n' + RES, None, 'statement before the reservation: for ('),
    ('early return', '    if (func == 0) return;\n' + RES, None, 'statement before the reservation: if (func == 0) return'),
    ('function call', RES + '    ps3tc_gcm_measure_probe_call(ctx);\n', None,
     'statement outside the admitted forms: ps3tc_gcm_measure_probe_call(ctx)'),
    ('conditional body', '    if (func != 0) {\n' + RES, '    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);\n    }\n}',
     'statement before the reservation: if (func != 0) {'),
    ('cursor change', None, TAIL.replace('\n}', '\n    ctx->current -= 3;\n}'),
     'statement outside the admitted forms: ctx->current -= 3'),
    ('undefined macro', None, TAIL.replace('\n}', '\n    REVIEW_EXTRA_PACKET(ctx);\n}'),
     'statement outside the admitted forms: REVIEW_EXTRA_PACKET(ctx)'),
    ('side-effect macro in an expression', None, TAIL.replace('\n}', '\n    w[0] = REVIEW_SIDE(ref);\n}'),
     'statement outside the admitted forms: w[0] = REVIEW_SIDE(ref)'),
    ('store through another pointer', None, TAIL.replace('\n}', '\n    *ctx->begin = 0;\n}'),
     'statement outside the admitted forms: *ctx->begin = 0'),
]
SIDE_MACRO = '#define REVIEW_SIDE(x) ((x) = 0)\n'
fails = 0


def tree(native_edit=None, tail_edit=None, drop_hand=False):
    d = Path(tempfile.mkdtemp(prefix='gcm-measure-gen-'))
    for f in FILES:
        (d / f).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / f, d / f)
    p = d / 'sdk/include/cell/gcm/gcm_state_native.h'
    t = p.read_text(encoding='utf-8')
    i = t.index('static inline void ps3tc_gcm_state_alpha_func(')
    j = t.index(TAIL, i)
    assert t.index(ORIG, i) < j, 'alpha_func shape changed: update the test'
    if tail_edit is not None:
        t = t[:j] + tail_edit + t[j + len(TAIL):]
    if native_edit is not None:
        j = t.index(ORIG, i)
        t = t[:j] + native_edit + t[j + len(ORIG):]
    if tail_edit is not None and 'REVIEW_SIDE' in tail_edit:
        t = SIDE_MACRO + t
    p.write_text(t, encoding='utf-8', newline='\n')
    if drop_hand:
        p = d / 'tests/regression/gcm-measure-battery/main.c'
        p.write_text(p.read_text(encoding='utf-8').replace('check("cellGcmSetLineStipplePattern"', 'check("x"'),
                     encoding='utf-8', newline='\n')
    r = subprocess.run([sys.executable, '-I', str(d / 'scripts/gen-gcm-measure.py'), '--root', str(d)],
                       capture_output=True, text=True)
    return d, r


def result(name, ok, detail=''):
    global fails
    print(('  PASS ' if ok else '  FAIL ') + name + (f' ({detail})' if detail else ''))
    fails += not ok


d, r = tree()
sup = (d / 'tests/sdk/gcm-measure-supported.txt').read_text() if r.returncode == 0 else ''
result('unmutated tree keeps cellGcmSetAlphaFunc supported at 3 words', 'cellGcmSetAlphaFunc 3\n' in sup, r.stderr.strip())
shutil.rmtree(d)
for name, edit, tail, reason in MUTANTS:
    d, r = tree(edit, tail)
    rej = (d / 'tests/sdk/gcm-measure-rejected.txt').read_text() if r.returncode == 0 else ''
    sup = (d / 'tests/sdk/gcm-measure-supported.txt').read_text() if r.returncode == 0 else ''
    line = next((l for l in rej.splitlines() if l.startswith('cellGcmSetAlphaFunc |')), '')
    result(f'mutant {name} is rejected', reason in line and 'cellGcmSetAlphaFunc ' not in sup, line or r.stderr.strip())
    shutil.rmtree(d)
def nv40_tree(old, new):
    """A tree whose rsx/nv40.h has `old` replaced by `new`; returns (dir, generate result, --check result
    run in a second copy generated before the edit)."""
    d = Path(tempfile.mkdtemp(prefix='gcm-measure-gen-'))
    for f in FILES:
        (d / f).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / f, d / f)
    gen = [sys.executable, '-I', str(d / 'scripts/gen-gcm-measure.py'), '--root', str(d)]
    subprocess.run(gen, capture_output=True, text=True)          # outputs for the unedited tree
    p = d / 'sdk/include/rsx/nv40.h'
    t = p.read_text(encoding='utf-8')
    assert t.count(old) == 1, f'nv40.h no longer has {old!r}: update the test'
    p.write_text(t.replace(old, new), encoding='utf-8', newline='\n')
    chk = subprocess.run(gen + ['--check'], capture_output=True, text=True)
    r = subprocess.run(gen, capture_output=True, text=True)
    return d, r, chk


ALPHA = '#define NV40TCL_ALPHA_TEST_FUNC'
alpha_line = next(l for l in (root / 'sdk/include/rsx/nv40.h').read_text(encoding='utf-8').splitlines()
                  if re.match(r'\s*#\s*define\s+NV40TCL_ALPHA_TEST_FUNC\s', l))
for name, new in [
    ('object-like macro with a cursor side effect', ALPHA + '\t(ctx->current += (func == 0), 0x00000308u)'),
    ('transitive object-like alias to a side effect',
     ALPHA + '\tREVIEW_ALIAS_A\n#define REVIEW_ALIAS_A\tREVIEW_ALIAS_B\n#define REVIEW_ALIAS_B\t(ctx->current += 1, 0x00000308u)'),
]:
    d, r, chk = nv40_tree(alpha_line, new)
    rej = (d / 'tests/sdk/gcm-measure-rejected.txt').read_text() if r.returncode == 0 else ''
    line = next((l for l in rej.splitlines() if l.startswith('cellGcmSetAlphaFunc |')), '')
    result(f'{name}: --check fails before regeneration', chk.returncode != 0)
    result(f'{name}: cellGcmSetAlphaFunc is rejected', 'statement outside the admitted forms' in line, line or r.stderr.strip())
    shutil.rmtree(d)
d, r, chk = nv40_tree(alpha_line, ALPHA + '\t0x00000309')
sup = (d / 'tests/sdk/gcm-measure-supported.txt').read_text() if r.returncode == 0 else ''
result('a pure value change to a pinned macro fails --check until regenerated', chk.returncode != 0 and 'gcm-measure-macros.txt' in chk.stdout,
       chk.stdout.strip()[:120])
result('a pure value change keeps the command supported', 'cellGcmSetAlphaFunc 3\n' in sup)
shutil.rmtree(d)

d, r = tree(drop_hand=True)
result('an unchecked supported command stops the generator', r.returncode != 0 and 'not checked by the battery' in r.stderr,
       r.stderr.strip()[:120])
shutil.rmtree(d)
print('gcm-measure-gen-test: ' + ('PASS' if not fails else f'FAIL ({fails})'))
sys.exit(1 if fails else 0)

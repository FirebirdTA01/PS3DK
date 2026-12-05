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
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
FILES = ['scripts/gen-gcm-measure.py', 'tests/sdk/gcm-measure-bases.txt', 'sdk/include/cell/gcm/gcm_command_c.h',
         'sdk/include/cell/gcm/gcm_state_native.h', 'tests/regression/gcm-measure-battery/main.c']
ORIG = '    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);\n    if (!w) return;\n'
MUTANTS = [
    ('second reservation', '    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);\n    (void)ps3tc_gcm_reserve(ctx, 1);\n    if (!w) return;\n',
     'reserves 2 times'),
    ('non-literal count', '    uint32_t *w = ps3tc_gcm_reserve(ctx, 2 + (func & 1));\n    if (!w) return;\n',
     'reserves a non-literal count'),
    ('loop', '    for (uint32_t i = 0; i < 1; i++) (void)i;\n    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);\n    if (!w) return;\n',
     'has a loop'),
    ('early return', '    if (func == 0) return;\n    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);\n    if (!w) return;\n',
     'can return before its reservation'),
    ('function call', '    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);\n    ps3tc_gcm_measure_probe_call(ctx);\n    if (!w) return;\n',
     'calls ps3tc_gcm_measure_probe_call'),
]
fails = 0


def tree(native_edit=None, drop_hand=False):
    d = Path(tempfile.mkdtemp(prefix='gcm-measure-gen-'))
    for f in FILES:
        (d / f).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / f, d / f)
    if native_edit is not None:
        p = d / 'sdk/include/cell/gcm/gcm_state_native.h'
        t = p.read_text(encoding='utf-8')
        i = t.index('static inline void ps3tc_gcm_state_alpha_func(')
        j = t.index(ORIG, i)
        p.write_text(t[:j] + native_edit + t[j + len(ORIG):], encoding='utf-8', newline='\n')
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
for name, edit, reason in MUTANTS:
    d, r = tree(edit)
    rej = (d / 'tests/sdk/gcm-measure-rejected.txt').read_text() if r.returncode == 0 else ''
    sup = (d / 'tests/sdk/gcm-measure-supported.txt').read_text() if r.returncode == 0 else ''
    line = next((l for l in rej.splitlines() if l.startswith('cellGcmSetAlphaFunc |')), '')
    result(f'mutant {name} is rejected', reason in line and 'cellGcmSetAlphaFunc ' not in sup, line or r.stderr.strip())
    shutil.rmtree(d)
d, r = tree(drop_hand=True)
result('an unchecked supported command stops the generator', r.returncode != 0 and 'not checked by the battery' in r.stderr,
       r.stderr.strip()[:120])
shutil.rmtree(d)
print('gcm-measure-gen-test: ' + ('PASS' if not fails else f'FAIL ({fails})'))
sys.exit(1 if fails else 0)

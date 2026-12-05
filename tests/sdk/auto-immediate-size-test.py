#!/usr/bin/env python3
"""The profiler's immediate-draw admission size equals what SetDrawBegin writes.

The RSX frame capture admits an immediate draw (shape 9) with
auto_shape_words(call, 9) words of room before the application's
rsxDrawVertexBegin runs.  If the two disagree, the capture reserves the wrong
room.  This test reads the writer's reservation from
sdk/libgcm_cmd/src/rsx_legacy/commands_impl.h (RSX_CONTEXT_CURRENT_BEGIN(n),
the matching END(n) and the word indices it assigns, first word the
vertex-file invalidate), compiles sdk/libps3dkprof/src/auto_rsx/auto_commands.c
and asks auto_shape_words for shape 9 in every primitive mode, and requires
the same number.  Two mutant copies must fail: the profiler size reverted to 2,
and the writer without its invalidate packet.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess

root = Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('--out', type=Path, required=True)
a = ap.parse_args()
a.out.mkdir(parents=True, exist_ok=False)
impl_path = root / 'sdk/libgcm_cmd/src/rsx_legacy/commands_impl.h'
src = root / 'sdk/libps3dkprof/src/auto_rsx'
SHAPE9_LINE = 'if(shape==9) return 6;'


def writer_words(impl):
    """Words rsxDrawVertexBegin reserves and writes, or a reason it is malformed."""
    i = impl.index('void RSX_FUNC(DrawVertexBegin)(gcmContextData *context,u32 type)')
    body = impl[i:impl.index('\n}\n', i)]
    begin = re.findall(r'RSX_CONTEXT_CURRENT_BEGIN\((\d+)\)', body)
    end = re.findall(r'RSX_CONTEXT_CURRENT_END\((\d+)\)', body)
    idx = [int(k) for k in re.findall(r'RSX_CONTEXT_CURRENTP\[(\d+)\]\s*=', body)]
    if len(begin) != 1 or len(end) != 1 or begin != end:
        return None, f'reservation BEGIN {begin} / END {end}'
    n = int(begin[0])
    if sorted(idx) != list(range(n)):
        return None, f'reservation {n} but assigns words {sorted(idx)}'
    if not re.search(r'RSX_CONTEXT_CURRENTP\[0\]\s*=\s*RSX_METHOD_NI\(NV40TCL_VTX_CACHE_INVALIDATE,\s*3\)', body):
        return None, 'first word is not the vertex-file invalidate'
    return n, ''


def shape9_words(auto_c, tag):
    """auto_shape_words(call, 9) for modes 1..10, compiled from auto_c."""
    d = a.out / tag
    d.mkdir()
    (d / 'auto_commands.c').write_text(auto_c)
    (d / 'test.c').write_text(
        '#include <stdio.h>\n#include "auto_commands.h"\n'
        'int main(void) {\n'
        '    for (uint32_t mode = 1; mode <= 10; ++mode) {\n'
        '        ps3tc_auto_call c = {9, mode, 0, 1, 0, 0, 0, 0};\n'
        '        printf("%u\\n", (unsigned)auto_shape_words(&c, 9));\n'
        '    }\n'
        '    return 0;\n'
        '}\n')
    cmd = [os.environ.get('CC', 'cc'), '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
           '-I' + str(root / 'sdk/include'), '-I' + str(root / 'sdk/libgcm_cmd/src'), '-I' + str(src),
           str(d / 'test.c'), str(d / 'auto_commands.c'), '-o', str(d / 'test')]
    r = subprocess.run(cmd, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    r = subprocess.run([str(d / 'test')], capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
    return sorted({int(x) for x in r.stdout.split()})


def agree(impl, auto_c, tag):
    n, why = writer_words(impl)
    if n is None:
        return False, why
    sizes = shape9_words(auto_c, tag)
    if sizes != [n]:
        return False, f'writer reserves {n} words, auto_shape_words(9) gives {sizes}'
    return True, f'{n} words'


impl = impl_path.read_text()
auto_c = (src / 'auto_commands.c').read_text()
assert auto_c.count(SHAPE9_LINE) == 1, 'shape 9 line not found in auto_commands.c'

ok, why = agree(impl, auto_c, 'real')
assert ok, f'FAIL immediate-draw size: {why}'
print(f'PASS immediate draw: rsxDrawVertexBegin and auto_shape_words(9) agree ({why})')

ok, why = agree(impl, auto_c.replace(SHAPE9_LINE, 'if(shape==9) return 2;'), 'mutant-profiler')
assert not ok, 'FAIL mutant (profiler size 2) was accepted'
print(f'PASS mutant profiler size 2 rejected ({why})')

i = impl.index('void RSX_FUNC(DrawVertexBegin)(gcmContextData *context,u32 type)')
j = impl.index('\n}\n', i)
old = impl[i:j]
new = re.sub(r'\tRSX_CONTEXT_CURRENTP\[[0-3]\] = [^;]*;\n', '', old)
new = new.replace('RSX_CONTEXT_CURRENT_BEGIN(6)', 'RSX_CONTEXT_CURRENT_BEGIN(2)').replace(
    'RSX_CONTEXT_CURRENT_END(6)', 'RSX_CONTEXT_CURRENT_END(2)')
new = new.replace('RSX_CONTEXT_CURRENTP[4]', 'RSX_CONTEXT_CURRENTP[0]').replace(
    'RSX_CONTEXT_CURRENTP[5]', 'RSX_CONTEXT_CURRENTP[1]')
assert new != old, 'writer mutant changed nothing'
ok, why = agree(impl[:i] + new + impl[j:], auto_c, 'mutant-writer')
assert not ok, 'FAIL mutant (writer without the invalidate) was accepted'
print(f'PASS mutant writer without the invalidate rejected ({why})')
print('auto-immediate-size-test: PASS')

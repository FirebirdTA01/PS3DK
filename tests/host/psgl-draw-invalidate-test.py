#!/usr/bin/env python3
"""Every draw command of libPSGL follows the command that drops the RSX's fetched vertices.

Compiles the two draw functions of psgl_context.c as they are, with stand-ins that record the order
of the commands.  Then each of the two invalidate lines is taken out once: the test must fail, and
name the function that lost it."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument('--source', type=Path, default=ROOT / 'sdk/libPSGL/src/psgl_context.c')
args = parser.parse_args()
source = args.source.read_text(encoding='utf-8')


def function(text, head):
    start = text.index(head)
    end = text.index('{', start) + 1
    depth = 1
    while depth:
        depth += {'{': 1, '}': -1}.get(text[end], 0)
        end += 1
    return start, end


def run(text, folder):
    folder.mkdir()
    body = ''
    for head in ('void psgl_context_draw_arrays(', 'void psgl_context_draw_elements('):
        start, end = function(text, head)
        body += text[start:end] + '\n'
    (folder / 'draw.h').write_text(body, encoding='utf-8')
    exe = folder / ('draw.exe' if os.name == 'nt' else 'draw')
    subprocess.run(shlex.split(os.environ.get('CC', 'cc')) +
                   ['-std=c11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                    '-I' + str(folder), str(ROOT / 'tests/host/fixtures/psgl-draw-invalidate.c'),
                    '-o', str(exe)], check=True)
    done = subprocess.run([str(exe)], capture_output=True, text=True)
    return done.returncode, done.stdout


LINE = 'cellGcmSetInvalidateVertexCache(context->gcm);'
with tempfile.TemporaryDirectory(prefix='psgl-draw-invalidate-') as temporary:
    tmp = Path(temporary)
    rc, out = run(source, tmp / 'good')
    sys.stdout.write(out)
    if rc != 0:
        raise SystemExit('psgl-draw-invalidate-test: FAIL')
    controls = 0
    for head, case in (('void psgl_context_draw_arrays(', 'FAIL arrays:'),
                       ('void psgl_context_draw_elements(', 'FAIL elements, buffer objects only:')):
        start, end = function(source, head)
        if source[start:end].count(LINE) != 1:
            raise SystemExit('psgl-draw-invalidate-test: FAIL, %s has not exactly one invalidate' % head)
        broken = source[:start] + source[start:end].replace(LINE, '') + source[end:]
        rc, out = run(broken, tmp / ('control%d' % controls))
        other = 'elements' if 'arrays' in case else 'arrays'
        if rc != 1 or case not in out or ('FAIL ' + other) in out:
            sys.stdout.write(out)
            raise SystemExit('psgl-draw-invalidate-test: FAIL, control not caught: ' + head)
        print('control caught: without the line in %s -> %s' % (head[5:-1], [l for l in out.splitlines() if l.startswith(case)][0]))
        controls += 1
    print('psgl-draw-invalidate-test: PASS (%d controls)' % controls)

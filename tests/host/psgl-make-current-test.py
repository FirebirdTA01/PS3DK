#!/usr/bin/env python3
"""Check per-context rectangles at the GCM command boundary."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = root / 'sdk/libPSGL/src'


def production(file, *names):
    text = (src / file).read_text(encoding='utf8')
    for name in names:
        match = re.search(r'(?m)^[\w *]+\b' + re.escape(name) + r'\([^;{}]*\)\s*\n\{', text)
        assert match, name
        depth, end = 1, match.end()
        while depth:
            depth += {'{': 1, '}': -1}.get(text[end], 0)
            end += 1
        yield text[match.start():end]


h = (src / 'psgl_context.h').read_text()
parts = [h[h.index('typedef enum PSGLdirtyBits'):h.index('} PSGLdirtyBits;')+len('} PSGLdirtyBits;')]]
parts.extend(production('psgl_context.c',
    'psgl_current_target_dims', 'psgl_emit_viewport', 'psgl_emit_scissor',
    'psgl_context_set_viewport', 'psgl_context_set_scissor',
    'psgl_context_unbind_current', 'psgl_device_destroy', 'psgl_context_make_current'))
parts.extend(production('psgl_bootstrap.c', 'psglMakeCurrent', 'psglInit'))
parts.extend(production('core_gl.c', 'glViewport', 'glScissor'))
source = Path(__file__).with_suffix('.c')
with tempfile.TemporaryDirectory(prefix='psgl-current-') as tmp:
    out = Path(tmp)
    (out / 'production.h').write_text('\n'.join(parts), encoding='utf8')
    if os.name == 'nt':
        command = ['cl', '/nologo', '/std:c11', '/utf-8', '/O2', '/I' + tmp, str(source)]
        exe = out / (source.stem + '.exe')
    else:
        exe = out / 'current'
        command = shlex.split(os.environ.get('CC', 'cc')) + [
            '-std=c11', '-O2', '-I' + tmp, str(source), '-o', str(exe)]
    subprocess.run(command, cwd=out, check=True)
    raise SystemExit(subprocess.run([str(exe)]).returncode)

#!/usr/bin/env python3
"""Exercise PSGL program selection with a bounded host FIFO."""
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
        match = re.search(r'(?m)^[\w *]+\b'+name+r'\([^;{}]*\)\s*\n\{', text)
        assert match, name
        yield text[match.start():text.index('\n}',match.end())+2]

h = (src / 'psgl_context.h').read_text()
parts = [h[h.index('typedef enum PSGLdirtyBits'):h.index('} PSGLdirtyBits;')+len('} PSGLdirtyBits;')]]
parts.extend(l for l in (src/'ffp_emit.h').read_text().splitlines() if l.startswith('#define PSGL_FFP_'))
parts.extend(l for l in (root / 'sdk/include/PSGL/psgl.h').read_text().splitlines()
             if l.startswith('#define PSGL_VALIDATE_'))
parts.extend(production('psgl_context.c', 'psgl_context_select_raw_program'))
parts.extend(production('psgl_bootstrap.c','psglSetVertexProgramConfiguration',
    'psglSetFragmentProgramConfigurationMemoryLocation','psglInvalidateStates'))
parts.extend(production('psgl_context.c','psgl_ffp_state_mask','psgl_ffp_state_mask_to_programs',
    'psgl_context_set_gl_attrib_routing', 'psgl_use_gl_attrib_routing', 'psgl_emit_vertex_arrays',
    'psgl_emit_blend', 'psgl_emit_depth', 'psgl_emit_stencil', 'psgl_emit_alpha', 'psgl_emit_raster',
    'psgl_validate_draw_state','psgl_context_swap','psgl_context_bind_cg_program','psgl_context_draw_arrays',
    'psgl_context_draw_elements','psgl_context_unbind_current','psgl_context_make_current',
    'psgl_context_reset_current'))
source = Path(__file__).with_suffix('.c')
with tempfile.TemporaryDirectory(prefix='psgl-raw-') as tmp:
    out = Path(tmp)
    (out / 'production.h').write_text('\n'.join(parts), encoding='utf8')
    if os.name == 'nt':
        command = ['cl', '/nologo', '/std:c11', '/utf-8', '/O2', '/I' + tmp, str(source)]
        exe = out / (source.stem + '.exe')
    else:
        exe = out / 'raw'
        command = shlex.split(os.environ.get('CC', 'cc')) + [
            '-std=c11', '-O2', '-I' + tmp, str(source), '-o', str(exe)]
    subprocess.run(command, cwd=out, check=True)
    raise SystemExit(subprocess.run([str(exe)]).returncode)

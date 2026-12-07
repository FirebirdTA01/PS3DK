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
FILES = ['scripts/gen-gcm-measure.py', 'tests/sdk/gcm-measure-bases.txt', 'tests/regression/gcm-measure-battery/main.c',
         'sdk/libgcm_cmd/src/gcm_rsx_wrappers.c']
DIRS = ['sdk/include/cell/gcm', 'sdk/include/rsx', 'sdk/libgcm_cmd/src/rsx_legacy']   # every helper, macro and rsx body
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


def copy_inputs(d):
    for f in FILES:
        (d / f).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / f, d / f)
    for x in DIRS:
        shutil.copytree(root / x, d / x, ignore=shutil.ignore_patterns('*.c', 'gcm_measure.h'))


def edited(edits):
    """A copied tree with (path, old, new) text edits applied; returns (dir, generate result)."""
    d = Path(tempfile.mkdtemp(prefix='gcm-measure-gen-'))
    copy_inputs(d)
    for path, old, new in edits:
        p = d / path
        t = p.read_text(encoding='utf-8')
        assert t.count(old) == 1, f'{path} no longer has {old!r}: update the test'
        p.write_text(t.replace(old, new), encoding='utf-8', newline='\n')
    r = subprocess.run([sys.executable, '-I', str(d / 'scripts/gen-gcm-measure.py'), '--root', str(d)],
                       capture_output=True, text=True)
    return d, r


def lists(d, r, name):
    rej = (d / 'tests/sdk/gcm-measure-rejected.txt').read_text() if r.returncode == 0 else ''
    sup = (d / 'tests/sdk/gcm-measure-supported.txt').read_text() if r.returncode == 0 else ''
    line = next((l for l in rej.splitlines() if l.startswith(name + ' |')), '')
    sline = next((l for l in sup.splitlines() if l.startswith(name + ' ')), '')
    return line, sline


def tree(native_edit=None, tail_edit=None, drop_hand=False):
    d = Path(tempfile.mkdtemp(prefix='gcm-measure-gen-'))
    copy_inputs(d)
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
    copy_inputs(d)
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

# rsx_legacy grammar (cellGcmSetCallCommand -> RSX_FUNC(SetCallCommand)).
IMPL = 'sdk/libgcm_cmd/src/rsx_legacy/commands_impl.h'
CALL = 'RSX_CONTEXT_CURRENT_BEGIN(1);\n\tRSX_CONTEXT_CURRENTP[0] = (offset | RSX_METHOD_FLAG_CALL);\n\tRSX_CONTEXT_CURRENT_END(1);'
d, r = edited([])
line, sline = lists(d, r, 'cellGcmSetCallCommand')
result('unmutated: cellGcmSetCallCommand supported at 1 word', sline == 'cellGcmSetCallCommand 1', sline or line)
shutil.rmtree(d)
for name, new, reason in [
    ('END count differs from BEGIN', CALL.replace('END(1)', 'END(2)'), 'not one BEGIN(N) ... END(N)'),
    ('a second packet', CALL + '\n\tRSX_CONTEXT_CURRENT_BEGIN(1);\n\tRSX_CONTEXT_CURRENTP[0] = 0;\n\tRSX_CONTEXT_CURRENT_END(1);',
     'more than one BEGIN or END'),
    ('an extra context write', CALL.replace('RSX_CONTEXT_CURRENT_END(1);', 'context->current += 1;\n\tRSX_CONTEXT_CURRENT_END(1);'),
     'statement outside the admitted forms: context->current += 1'),
    ('a store past the packet', CALL.replace('CURRENTP[0]', 'CURRENTP[1]'), 'statement outside the admitted forms'),
    ('a directive inside the body', CALL.replace('RSX_CONTEXT_CURRENT_END(1);', '#ifdef REVIEW_X\n\toffset = 0;\n#endif\n\tRSX_CONTEXT_CURRENT_END(1);'),
     'preprocessor directive inside the body'),
]:
    d, r = edited([(IMPL, CALL, new)])
    line, sline = lists(d, r, 'cellGcmSetCallCommand')
    result(f'rsx mutant {name} is rejected', reason in line and not sline, line or r.stderr.strip())
    shutil.rmtree(d)
d, r = edited([('sdk/libgcm_cmd/src/rsx_legacy/rsx_internal.h', '#define RSX_METHOD_FLAG_CALL\t\t\t\t\t\t\t(0x00000002)',
                '#define RSX_METHOD_FLAG_CALL\t\t\t\t\t\t\tREVIEW_CALL_ALIAS\n#define REVIEW_CALL_ALIAS\t(context->current += 1, 0x00000002)')])
line, sline = lists(d, r, 'cellGcmSetCallCommand')
result('rsx: a transitive macro side effect is rejected', 'statement outside the admitted forms' in line and not sline, line or r.stderr.strip())
shutil.rmtree(d)

# One forwarding level (a synthetic helper in front of ps3tc_gcm_state_alpha_func).
CF = 'sdk/include/cell/gcm/gcm_command_c.h'
NAT = 'sdk/include/cell/gcm/gcm_state_native.h'
cf = (root / CF).read_text(encoding='utf-8')
i = cf.index('static inline void cellGcmSetAlphaFunc(')
call_old = cf[cf.index('ps3tc_gcm_state_alpha_func(thisContext', i):cf.index(';', i) + 1]
FWD = 'static inline void ps3tc_gcm_review_fwd(CellGcmContextData *ctx, uint32_t func, uint32_t ref)\n{\n%s\n}\n'
def fwd_tree(body, extra=''):
    return edited([(CF, call_old, 'ps3tc_gcm_review_fwd(thisContext, func, ref);'),
                   (NAT, 'static inline void ps3tc_gcm_state_alpha_func(',
                    extra + (FWD % body) + 'static inline void ps3tc_gcm_state_alpha_func(')])
d, r = fwd_tree('    ps3tc_gcm_state_alpha_func(ctx, func, ref);')
line, sline = lists(d, r, 'cellGcmSetAlphaFunc')
result('forwarding: one exact forwarding call is followed (still 3 words)', sline == 'cellGcmSetAlphaFunc 3', sline or line)
shutil.rmtree(d)
for name, body, extra, reason in [
    ('an extra statement in the forwarder', '    ps3tc_gcm_state_alpha_func(ctx, func, ref);\n    ctx->current += 1;', '',
     'statement before the reservation'),
    ('a computed argument', '    ps3tc_gcm_state_alpha_func(ctx, func + 1, ref);', '', 'forwards'),
    ('a conditional duplicate definition', '    ps3tc_gcm_state_alpha_func(ctx, func, ref);',
     '#ifdef REVIEW_ALT\n' + FWD % '    ps3tc_gcm_state_alpha_func(ctx, ref, func);' + '#endif\n', 'is defined 2 times'),
    ('two forwarding levels', '    ps3tc_gcm_review_fwd2(ctx, func, ref);',
     'static inline void ps3tc_gcm_review_fwd2(CellGcmContextData *ctx, uint32_t func, uint32_t ref)\n{\n    ps3tc_gcm_state_alpha_func(ctx, func, ref);\n}\n',
     'deeper than one level'),
]:
    d, r = fwd_tree(body, extra)
    line, sline = lists(d, r, 'cellGcmSetAlphaFunc')
    result(f'forwarding mutant {name} is rejected', reason in line and not sline, line or r.stderr.strip())
    shutil.rmtree(d)

# Out-of-line wrappers (cellGcmSetDepthFormat in gcm_rsx_wrappers.c -> rsxSetDepthFormat).
WR = 'sdk/libgcm_cmd/src/gcm_rsx_wrappers.c'
NL = chr(10)
DF = NL.join(['void cellGcmSetDepthFormat(CellGcmContextData *context, uint32_t format)', '{',
              '    rsxSetDepthFormat((gcmContextData *)context, format);', '}'])
d, r = edited([])
line, sline = lists(d, r, 'cellGcmSetDepthFormat')
result('unmutated: the cellGcmSetDepthFormat wrapper is supported at 2 words', sline == 'cellGcmSetDepthFormat 2', sline or line)
shutil.rmtree(d)
for name, new, reason in [
    ('an extra statement', DF.replace('    rsxSetDepthFormat', '    context->current += 1;' + NL + '    rsxSetDepthFormat'),
     'not one forwarding call'),
    ('a computed argument', DF.replace('context, format)', 'context, format + 1)'), 'not one of its own parameters'),
    ('a definition inside #if', '#ifdef REVIEW_X' + NL + DF + NL + '#endif', 'inside #if'),
    ('a duplicate definition', DF + NL + DF, 'defined 2 times'),
    ('a side-effecting (void) statement', DF.replace('    rsxSetDepthFormat', '    (void)(format++);' + NL + '    rsxSetDepthFormat'),
     'not one forwarding call'),
]:
    d, r = edited([(WR, DF, new)])
    line, sline = lists(d, r, 'cellGcmSetDepthFormat')
    result(f'wrapper mutant {name} is rejected', reason in line and not sline, line or r.stderr.strip())
    shutil.rmtree(d)

# Structural macro drift: generate, edit, then --check must fail (the writer's END changed).
def drift(name, base_edits, change_edits):
    d = Path(tempfile.mkdtemp(prefix='gcm-measure-gen-'))
    copy_inputs(d)
    gen = [sys.executable, '-I', str(d / 'scripts/gen-gcm-measure.py'), '--root', str(d)]
    def apply(edits):
        for path, old, new in edits:
            p = d / path
            t = p.read_text(encoding='utf-8')
            assert t.count(old) == 1, f'{path} no longer has {old!r}: update the test'
            p.write_text(t.replace(old, new), encoding='utf-8', newline=NL)
    apply(base_edits)
    first = subprocess.run(gen, capture_output=True, text=True)
    apply(change_edits)
    chk = subprocess.run(gen + ['--check'], capture_output=True, text=True)
    result(f'{name}: --check fails after the change', first.returncode == 0 and chk.returncode != 0,
           (chk.stdout or first.stderr).strip()[:120])
    shutil.rmtree(d)


INT = 'sdk/libgcm_cmd/src/rsx_legacy/rsx_internal.h'
TAB = chr(9)
END_DBG = '#define RSX_CONTEXT_CURRENT_END(x)' + TAB * 2 + 'do { context->current += (x);'
END_REL = '#define RSX_CONTEXT_CURRENT_END(x)' + TAB * 6 + 'context->current += (x)'
drift('an END override inside the writer file', [],
      [(IMPL, 'void RSX_FUNC(SetReturnCommand)', '#undef RSX_CONTEXT_CURRENT_END' + NL +
        '#define RSX_CONTEXT_CURRENT_END(x) context->current += ((x)+1)' + NL + 'void RSX_FUNC(SetReturnCommand)')])
drift('a lowercase alias behind END changed',
      [(INT, END_DBG, '#define rsx_review_advance(x) (x)' + NL + '#define RSX_CONTEXT_CURRENT_END(x)' + TAB * 2 +
        'do { context->current += rsx_review_advance(x);'),
       (INT, END_REL, '#define RSX_CONTEXT_CURRENT_END(x)' + TAB * 6 + 'context->current += rsx_review_advance(x)')],
      [(INT, '#define rsx_review_advance(x) (x)', '#define rsx_review_advance(x) ((x)+1)')])

# A conditional duplicate of a public C form is refused (never the first one picked, never the wrapper fallback).
RET = NL.join(['static inline void cellGcmSetReturnCommand(CellGcmContextData *thisContext)', '{',
               TAB + 'rsxSetReturnCommand(thisContext);', '}'])
d, r = edited([(CF, RET, '#if 0' + NL + RET + NL + '#else' + NL + RET.replace('rsxSetReturnCommand', 'rsxSetWaitForIdle') +
                NL + '#endif')])
line, sline = lists(d, r, 'cellGcmSetReturnCommand')
result('a conditional duplicate C form is rejected', 'defined more than once' in line and not sline, line or r.stderr.strip())
shutil.rmtree(d)

# The generated measures reference nothing: each body is (void) casts plus the one counted step.
gen = (root / 'sdk/libgcm_cmd/src/gcm_measure.c').read_text(encoding='utf-8')
bodies = re.findall(r'\)\n\{\n(.*?)\n\}', gen, re.S)
bad = [b for b in bodies if not all(re.fullmatch(r'\t\(void\)\w+;|\tthisContext->current \+= \d+u;|\treturn thisContext \+ \d+u;', l)
                                   for l in b.split('\n'))]
result('generated measures call nothing (no writer, debug or profiler reference)', bodies and not bad, (bad[:1] or [''])[0][:80])

# Value helpers (VALUE_FUNC_ALLOWLIST): a writer may call an allowlisted pure helper; any helper that is not
# allowlisted, defined twice, takes a pointer, or names anything beyond its parameters and locals is refused.
NB = 'sdk/include/cell/gcm/gcm_state_native.h'
FB_SIG = 'static inline uint32_t ps3tc_gcm_float_bits(float f)'
FB_BODY = '    c.f = f;' + NL + '    return c.u;'
d, r = edited([])
line, sline = lists(d, r, 'cellGcmSetVertexData1f')
aline, asline = lists(d, r, 'cellGcmSetAnisoSpread')
result('value helpers: SetVertexData1f and SetAnisoSpread supported at 2 words',
       sline == 'cellGcmSetVertexData1f 2' and asline == 'cellGcmSetAnisoSpread 2', line or aline or r.stderr.strip())
shutil.rmtree(d)
for label, edits in [
        ('a helper naming a global', [(NB, FB_BODY, '    c.f = f + review_global_bias;' + NL + '    return c.u;')]),
        ('a helper with array access', [(NB, FB_BODY, '    c.f = f;' + NL + '    return (&c.u)[0];')]),
        ('a helper taking a pointer', [(NB, FB_SIG, 'static inline uint32_t ps3tc_gcm_float_bits(float f, const uint32_t *review_p)')]),
        ('a helper defined twice', [(NB, FB_SIG, '#if 0' + NL + FB_SIG + ' { return 0; }' + NL + '#endif' + NL + FB_SIG)]),
        ('a helper writing a file-scope name its union member shadows', [
            (NB, FB_SIG, 'static uint32_t u;' + NL + FB_SIG),
            (NB, FB_BODY, '    c.f = f;' + NL + '    u++;' + NL + '    return c.u;')]),
        ('a helper storing through a raw pointer', [
            (NB, FB_BODY, '    *(volatile uint32_t *)(uintptr_t)0x10000 = 7;' + NL + FB_BODY)]),
        ('a macro of the helper name', [
            (NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#define ps3tc_gcm_float_bits(f) (ctx->current++, 0u)')]),
        ('a conditional alternative definition of another spelling', [
            (NB, FB_SIG, '#if 0' + NL + FB_SIG),
            (NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#else' + NL + 'static CellGcmContextData *review_ctx;' + NL +
             'static inline unsigned int ps3tc_gcm_float_bits(float f) { (void)f; review_ctx->current++; return 0; }' + NL +
             '#endif')]),
        ('an __inline__ alternative definition', [
            (NB, FB_SIG, '#if 0' + NL + FB_SIG),
            (NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#else' + NL +
             'static __inline__ uint32_t ps3tc_gcm_float_bits(float f) { return (uint32_t)f; }' + NL + '#endif')]),
        ('a parenthesised-declarator alternative definition', [
            (NB, FB_SIG, '#if 0' + NL + FB_SIG),
            (NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#else' + NL + 'static CellGcmContextData *review_ctx;' + NL +
             'static inline uint32_t (ps3tc_gcm_float_bits)(float f) { (void)f; review_ctx->current++; return 0; }' + NL +
             '#endif')]),
        ('a doubly parenthesised declarator', [
            (NB, FB_SIG, '#if 0' + NL + FB_SIG),
            (NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#else' + NL +
             'static inline uint32_t ((ps3tc_gcm_float_bits))(float f) { return (uint32_t)f; }' + NL + '#endif')]),
        ('an attribute between the parameters and the body', [
            (NB, FB_SIG, '#if 0' + NL + FB_SIG),
            (NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#else' + NL +
             'static inline uint32_t ps3tc_gcm_float_bits(float f) __attribute__((unused)) { return (uint32_t)f; }' + NL +
             '#endif')]),
        ('a helper not on the allowlist', [('scripts/gen-gcm-measure.py',
            "    'ps3tc_gcm_float_bits': (", "    'ps3tc_gcm_float_bits_not_listed': (")])]:
    d, r = edited(edits)
    line, sline = lists(d, r, 'cellGcmSetVertexData1f')
    result(f'value helpers: {label} is refused (SetVertexData1f rejected)',
           r.returncode == 0 and 'ps3tc_gcm_float_bits' in line and not sline, line or r.stderr.strip()[:120])
    shutil.rmtree(d)
drift('an allowlisted value helper body changed', [], [(NB, FB_BODY, '    c.f = f;' + NL + '    return c.u | 0u;')])
drift('a macro of an allowlisted helper name added', [], [(NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#define ps3tc_gcm_float_bits(f) (ctx->current++, 0u)')])
drift('a conditional alternative helper definition added', [], [(NB, FB_SIG, '#if 0' + NL + FB_SIG), (NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#else' + NL + 'static inline unsigned int ps3tc_gcm_float_bits(float f) { (void)f; return 0; }' + NL + '#endif')])
drift('a parenthesised-declarator helper definition added', [], [(NB, FB_SIG, '#if 0' + NL + FB_SIG), (NB, FB_BODY + NL + '}', FB_BODY + NL + '}' + NL + '#else' + NL + 'static inline uint32_t (ps3tc_gcm_float_bits)(float f) { (void)f; return 0; }' + NL + '#endif')])

d, r = tree(drop_hand=True)
result('an unchecked supported command stops the generator', r.returncode != 0 and 'not checked by the battery' in r.stderr,
       r.stderr.strip()[:120])
shutil.rmtree(d)
print('gcm-measure-gen-test: ' + ('PASS' if not fails else f'FAIL ({fails})'))
sys.exit(1 if fails else 0)

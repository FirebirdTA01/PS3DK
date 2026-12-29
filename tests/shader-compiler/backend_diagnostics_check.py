"""Authored refusal diagnostics: exact exit 1, no output, named first cause.

Keep diagnostics useful to callers that display one line and to census tools
that bucket it. The closed VP two-column matrix gap has a value control.
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path
from vp_pow_vector_check import evaluate


CASES = [
    # fmod and VP atan2 are lowered now; keep the remaining authored VP and FP
    # refusal diagnostics so the first line still names the cause.
    ('vp_derivative', 'vp', 'void main(float4 p:POSITION,out float4 o:POSITION,out float4 c:COLOR) {o=p;c=ddx(p);}',
     r'^rsx-cg-compiler: error: nv40-general: screen-space derivatives are fragment-only'),
    # A semantic-less struct member now takes an implicit TEXCOORD (measured;
    # value-checked by implicit-varying); 'semantic' keeps this message's shape.
    # BCOL0 is a fragment INPUT semantic the back end does not lower, so this
    # reaches the back end's message; TEXUNIT0 is refused by the front end.
    ('semantic', 'fp', 'struct Input {float4 shade:BCOL0;}; float4 main(Input data):COLOR {return data.shade;}',
     r"unsupported input semantic.*BCOL0.*entry 'main'.*input 'data.shade'.*vec4"),
    # An array of varying matrices beside an implicit input must refuse by name
    # (vp-varying-matrix-input), not silently bind the wrong attributes.  This
    # refusal printed without the error: prefix until main.cpp routed it through
    # printRefusalLine; pin the prefixed shape here.
    ('vp_varying_matrix_input', 'vp', 'float4 main(float2x2 m[2],float4 x):POSITION{return x;}',
     r'^rsx-cg-compiler: error: nv40-general: .*vp-varying-matrix-input.*refusing rather than reading the wrong attributes'),
]


NOTES_ONCE = """struct Out { float4 color : COLOR; };
Out main(float2 uv : TEXCOORD0, uniform sampler2D tex : TEXUNIT0)
{
    Out OUT;
    OUT.color = tex2D(tex, uv) + tex2D(tex, uv) * 0.5;
    return OUT;
}
"""


def valid(rc, has_output, log, pattern):
    lines = [line.strip() for line in log.splitlines() if line.strip()]
    # Every stderr line must carry the greppable shape, not just the first.  A
    # line that is a refusal banner, a diagnostic, or an IR summary is fine; a
    # bare line that names a cause but lost its prefix is not.
    return (rc == 1 and not has_output and bool(lines)
            and all(l.startswith('rsx-cg-compiler: error: nv40-general:')
                    or l.startswith('NV40 ') or l.startswith('Entry point:')
                    or l.startswith('Stage:') or l.startswith('IR functions:')
                    for l in lines)
            and lines[0].startswith('rsx-cg-compiler: error: nv40-general:')
            and re.search(pattern, lines[0]) is not None)


def main():
    compiler = sys.argv[1]
    # A crash, stale output or a name mentioned only after the generic banner
    # cannot stand in for a useful first diagnostic.
    good = 'rsx-cg-compiler: error: nv40-general: unsupported IR op call @fmod'
    controls = [(124, False, good), (1, True, good),
                (1, False, 'rsx-cg-compiler: error: nv40-general: refusing to emit - the program did not lower completely\n' + good)]
    for args in controls:
        assert not valid(*args, r'unsupported IR op call.*@fmod')
    assert valid(1, False, good, r'unsupported IR op call.*@fmod')
    passed = len(controls) + 1
    failed = 0
    with tempfile.TemporaryDirectory(prefix='rsxcg-diagnostics-') as tmp:
        # Preserve the original formerly-refused uniform case and judge it
        # with distinct rows so swapped/clobbered row results cannot pass.
        src=Path(tmp)/'vp_matvec_2col.cg'; dst=src.with_suffix('.bin')
        src.write_text('float4 main(float4 p:POSITION,uniform float2x2 m):POSITION {return float4(mul(m,p.xy),0,1);}')
        result=subprocess.run([compiler,'-p','sce_vp_rsx','--emit-container',str(dst),str(src)],
                              capture_output=True,text=True,timeout=30)
        try:
            assert result.returncode==0 and dst.is_file(),result.stderr
            blob=dst.read_bytes()
            for x,y in ((-.5,.25),(0.,-2.),(1.5,.5),(4.,-1.)):
                got=evaluate(blob,{'m[0]':[1.,2.,0.,0.],'m[1]':[3.,-4.,0.,0.]},
                             inputs={0:[x,y,7.,-3.]},binary32=True)[0]
                assert got==[x+2*y,3*x-4*y,0.,1.],(x,y,got)
            passed+=1
            print('PASS: vp_matvec_2col (4 exact values)')
        except (AssertionError,ValueError,RuntimeError,KeyError) as e:
            failed+=1
            print('FAIL: vp_matvec_2col',e)
        # Formerly-refused VP atan2 now lowers and matches math.atan2 per lane.
        src=Path(tmp)/'vp_atan2.cg'; dst=src.with_suffix('.bin')
        src.write_text('void main(float4 p:POSITION,out float4 o:POSITION,out float4 c:COLOR) {o=p;c=atan2(p,p.wzyx);}')
        result=subprocess.run([compiler,'-p','sce_vp_rsx','--emit-container',str(dst),str(src)],
                              capture_output=True,text=True,timeout=30)
        try:
            import math
            assert result.returncode==0 and dst.is_file(),result.stderr
            blob=dst.read_bytes()
            for pvec in ([1.,-2.,0.5,-0.25],[-1.5,0.,2.,-1.]):
                got=evaluate(blob,{},inputs={0:pvec},binary32=True,predication=True)[1]
                want=[math.atan2(y,x) for y,x in zip(pvec,reversed(pvec))]
                assert all(abs(a-b)<1e-3 for a,b in zip(got,want)),(pvec,got,want)
            passed+=1
            print('PASS: vp_atan2 (8 quadrant values)')
        except (AssertionError,ValueError,RuntimeError,KeyError) as e:
            failed+=1
            print('FAIL: vp_atan2',e)
        # A note of the IR builder is shown once.  The driver builds this
        # source twice (the second build merges the two equal texture reads;
        # its report line proves that it ran), and the builder gives its note
        # at every build.
        try:
            src = Path(tmp) / 'notes_once.cg'
            dst = Path(tmp) / 'notes_once.bin'
            src.write_text(NOTES_ONCE, encoding='utf-8')
            env = {k: v for k, v in os.environ.items() if not k.startswith('RSX_')}
            env['RSX_FP_TEX_MERGE_REPORT'] = '1'
            result = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(dst), str(src)],
                                    capture_output=True, text=True, timeout=30, env=env)
            notes = [l for l in result.stderr.splitlines() if l.startswith('[ir_builder]')]
            assert result.returncode == 0 and dst.exists(), 'exit %d' % result.returncode
            assert 'texture reads: merged' in result.stderr, 'the second build did not run: the case proves nothing'
            assert notes, 'no note of the builder: the case proves nothing'
            assert len(notes) == len(set(notes)), 'a note is shown more than once: %r' % notes
            passed += 1
            print('PASS: notes_once')
        except AssertionError as e:
            failed += 1
            print('FAIL: notes_once', e)
        for name, profile, source, pattern in CASES:
            src = Path(tmp) / (name + '.cg')
            dst = Path(tmp) / (name + '.bin')
            src.write_text(source, encoding='utf-8')
            result = subprocess.run([compiler, '-p', 'sce_' + profile + '_rsx',
                                     '--emit-container', str(dst), str(src)],
                                    capture_output=True, text=True, timeout=30)
            # stderr is the diagnostic channel; stdout's IR summary is not it.
            ok = valid(result.returncode, dst.exists(), result.stderr, pattern)
            if ok:
                passed += 1
                print('PASS:', name)
            else:
                failed += 1
                print('FAIL:', name, 'exit=', result.returncode,
                      'output=', dst.exists(), '\n' + result.stderr)
    print(f'backend-diagnostics: {passed + failed} tests, {passed} pass, {failed} fail')
    return int(failed != 0)


if __name__ == '__main__':
    sys.exit(main())

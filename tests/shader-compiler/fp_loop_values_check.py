"""Values of fragment loops with writes under a test (fp-loop-values).

Inside a loop the same writes can reach two places that still see different
values: a write under a test between them reaches the earlier place as well,
through the next pass.  The copy step of the fragment back end compared only
the writes that reach, so it joined two instructions, or moved a read, across
such a write.  The six programs below came out with wrong values; they were
found by random loop shaders.

Each row is the body of main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) and
the true COLOR for a = (1, 2, 3, 5), b = (1, 0.25, 2, 1.5), from a plain
reading of the same statements outside the compiler.  The loop bound is an
input, so the loop is a hardware loop.  Every row is also built with the copy
step off (RSX_FP_COPIES=0) and must give the same values there.
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

import fp_eval

A, B = [1.0, 2.0, 3.0, 5.0], [1.0, 0.25, 2.0, 1.5]
ROWS = [
    ('float x=0,y=0,z=0; float4 r=0; for(float i=0;i<a.z;i++){r.z+=y+y; r.y+=x*y; if(r.x<40) x=x+b.y; r.x+=a.w+y; x=z*0.25+b.y; r.z+=a.w*x; r.x+=y+a.x; r.y+=z*a.z; z=x*0.25+b.y; if(r.y<30){z=y*0.5;y=b.x;} r*=0.5;} return r+float4(x,y,z,0);',
     [7.125, 1.9375, 3.40625, 0.0]),
    ('float x=1,y=b.x,z=a.w; float4 r=0; for(float i=0;i<a.w;i++){z=x*0.5; if(r.x<40) y=b.y*0.5; r.w+=x*y; if(i>2) y=y*0.5; if(r.x<40) z=a.z+b.y; r.y+=x*y; if(i<3) y=x+b.y; r*=0.5;} return r+float4(x,y,z,0);',
     [1.0, 0.13671875, 3.25, 0.12109375]),
    ('float x=a.x,y=0,z=0; float4 r=0; for(float i=0;i<a.w;i++){if(i<3) x=b.x+b.y; r.w+=y*y; r.w+=a.w*x; z=a.x*0.25+a.w; if(i<5){x=x*0.5;y=x;} z=x*0.25+b.y; r.x+=z*y; r.y+=a.y*x; if(i<5){x=b.y*0.5;x=x;} r.y+=x*a.y; r*=0.5;} return r+float4(x,y,z,0);',
     [0.1929931640625, 0.671875, 0.265625, 2.0087890625]),
    ('float x=0,y=0,z=0; float4 r=0; for(float i=0;i<b.z;i++){r.x+=a.y*x; if(a.x<b.z+i) x=a.z; x=y*0.25+a.w; r.x+=a.z*y; r.y+=b.y*x; x=z*0.5; r.z+=z*a.w; if(i<5){x=y*0.5;y=z;} z=z*0.25+b.y; r*=0.5;} return r+float4(x,y,z,0);',
     [0.0, 1.1875, 0.9375, 0.0]),
    ('float x=0,y=b.x,z=a.w; float4 r=0; for(float i=0;i<a.w;i++){r.z+=b.y+x; r.w+=a.y*x; r.y+=a.x*b.x; if(i<3) y=a.w+b.y; r.y+=a.w+y; if(i<3) z=b.x*0.5; r.w+=z*a.z; if(r.y<30){y=x*0.5;x=a.z;} r.y+=a.x*y; r*=0.5;} return r+float4(x,y,z,0);',
     [3.0, 10.9921875, 3.5546875, 7.078125]),
    ('float x=a.x,y=0,z=0; float4 r=0; for(float i=0;i<a.w;i++){r.w+=x*a.w; if(i<5){z=y*0.5;y=x;} r.x+=y*z; if(i<5){z=y*0.5;y=a.w;} z=x*0.5; if(i<5){x=y*0.5;y=z;} r*=0.5;} return r+float4(x,y,z,0);',
     [3.90625, 1.25, 1.25, 11.875]),
]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('compiler')
    args = parser.parse_args()
    failures = 0
    with tempfile.TemporaryDirectory(prefix='fp-loop-values-') as tmp:
        # 'as shipped' is the compiler with no setting of the copy step from outside
        base = {k: v for k, v in os.environ.items() if k != 'RSX_FP_COPIES'}
        for number, (body, truth) in enumerate(ROWS, 1):
            src, dst = Path(tmp) / ('%d.cg' % number), Path(tmp) / ('%d.bin' % number)
            src.write_text('float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : COLOR { %s }\n' % body)
            for name, env in (('as shipped', {}), ('copy step off', {'RSX_FP_COPIES': '0'})):
                if dst.exists():
                    dst.unlink()
                run = subprocess.run([args.compiler, '-p', 'sce_fp_rsx', '--emit-container', str(dst), str(src)],
                                     capture_output=True, text=True, timeout=120, env=dict(base, **env))
                if run.returncode != 0 or not dst.exists():
                    print('FAIL %d %s: not built: %s' % (number, name, ((run.stdout + run.stderr).strip().splitlines() or ['?'])[0]))
                    failures += 1
                    continue
                got = [float(v) for v in fp_eval.evaluate(dst.read_bytes(), {'TEX0': A, 'TEX1': B}, zero_temps=True)]
                if all(abs(g - t) <= 1e-4 * max(1.0, abs(t)) for g, t in zip(got, truth)):
                    print('ok   %d %s' % (number, name))
                else:
                    print('FAIL %d %s: %s, must be %s' % (number, name, got, truth))
                    failures += 1
    print('fp-loop-values: %d programs, %d failures' % (len(ROWS), failures))
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())

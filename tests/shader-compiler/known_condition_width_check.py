"""One number beside a vector in a ?: whose condition is known.

float2 w = true ? v.x : v.xy; repeats v.x.  The choice was replaced by the bare
number: float4(w, 0, 1) was refused, and length(w) was |v.x|.
"""
import math
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

A = [1.0, 0.5, 0.25, 1.5]
# name, file scope, body ($ is half or fixed); the lanes measured for half in a
# vertex and a fragment program, then for fixed.  None: not evaluated there.
CASES = [
    ('lr_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lr_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w.x,w.y,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lr_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w.yx,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lr_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w*a.zw,0,1);', [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], None),
    ('lr_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w.y,0,0,1);', [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0]),
    ('lr_l', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(length(w),0,0,1);', [1.414214, 0.0, 0.0, 1.0], None, [1.414214, 0.0, 0.0, 1.0], None),
    ('ln_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?3.0:a.xy;return float4(w,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0]),
    ('ln_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?3.0:a.xy;return float4(w.x,w.y,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0]),
    ('ln_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?3.0:a.xy;return float4(w*a.zw,0,1);', [0.75, 4.5, 0.0, 1.0], [0.75, 4.5, 0.0, 1.0], [0.4997559, 2.998535, 0.0, 1.0], [0.4997559, 2.998535, 0.0, 1.0]),
    ('ln_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?3.0:a.xy;return float4(w.y,0,0,1);', [3.0, 0.0, 0.0, 1.0], [3.0, 0.0, 0.0, 1.0], [1.999023, 0.0, 0.0, 1.0], [1.999023, 0.0, 0.0, 1.0]),
    ('ls_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ls_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w.x,w.y,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ls_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w.yx,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ls_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w*a.zw,0,1);', [1.25, 7.5, 0.0, 1.0], [1.25, 7.5, 0.0, 1.0], [0.5, 3.0, 0.0, 1.0], [0.5, 3.0, 0.0, 1.0]),
    ('ls_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w.y,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('ls_l', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(length(w),0,0,1);', [7.071067, 0.0, 0.0, 1.0], None, [2.828427, 0.0, 0.0, 1.0], None),
    ('lc_w', '', 'int i=(int)a.y;float c=1.0;$2 w=(c==1.0)?a.x:a.xy;return float4(w,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lc_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=(c==1.0)?a.x:a.xy;return float4(w.x,w.y,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lc_m', '', 'int i=(int)a.y;float c=1.0;$2 w=(c==1.0)?a.x:a.xy;return float4(w*a.zw,0,1);', [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], None),
    ('lc_y', '', 'int i=(int)a.y;float c=1.0;$2 w=(c==1.0)?a.x:a.xy;return float4(w.y,0,0,1);', [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0]),
    ('lf_w', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lf_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w.x,w.y,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lf_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w.yx,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lf_m', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w*a.zw,0,1);', [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], None),
    ('lf_y', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w.y,0,0,1);', [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0]),
    ('lf_l', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(length(w),0,0,1);', [1.414214, 0.0, 0.0, 1.0], None, [1.414214, 0.0, 0.0, 1.0], None),
    ('li_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?i:int2(1,2);return float4(w,0,1);', [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], None),
    ('li_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?i:int2(1,2);return float4(w.x,w.y,0,1);', [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], None),
    ('li_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?i:int2(1,2);return float4(w*a.zw,0,1);', [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], None),
    ('li_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?i:int2(1,2);return float4(w.y,0,0,1);', [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0]),
    ('la_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.w:float2(1.0,2.0);return float4(w,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0]),
    ('la_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.w:float2(1.0,2.0);return float4(w.x,w.y,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0]),
    ('la_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.w:float2(1.0,2.0);return float4(w*a.zw,0,1);', [0.375, 2.25, 0.0, 1.0], [0.375, 2.25, 0.0, 1.0], [0.375, 2.25, 0.0, 1.0], None),
    ('la_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.w:float2(1.0,2.0);return float4(w.y,0,0,1);', [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0]),
    ('lb_w', '', 'int i=(int)a.y;float c=1.0;$2 w=c>0.0?a.w*2:a.xy;return float4(w,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('lb_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=c>0.0?a.w*2:a.xy;return float4(w.x,w.y,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('lb_m', '', 'int i=(int)a.y;float c=1.0;$2 w=c>0.0?a.w*2:a.xy;return float4(w*a.zw,0,1);', [0.75, 4.5, 0.0, 1.0], [0.75, 4.5, 0.0, 1.0], [0.75, 4.5, 0.0, 1.0], None),
    ('lb_y', '', 'int i=(int)a.y;float c=1.0;$2 w=c>0.0?a.w*2:a.xy;return float4(w.y,0,0,1);', [3.0, 0.0, 0.0, 1.0], [3.0, 0.0, 0.0, 1.0], [3.0, 0.0, 0.0, 1.0], None),
    ('lrt_w', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0]),
    ('lrt_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w.x,w.y,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0]),
    ('lrt_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w.yx,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], None),
    ('lrt_m', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w*a.zw,0,1);', [0.375, 2.25, 0.0, 1.0], [0.375, 2.25, 0.0, 1.0], [0.375, 2.25, 0.0, 1.0], None),
    ('lrt_y', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w.y,0,0,1);', [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0], None),
    ('lrt_l', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(length(w),0,0,1);', [2.12132, 0.0, 0.0, 1.0], None, [2.12132, 0.0, 0.0, 1.0], None),
    ('lrt2_w', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w,0,1);', [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0]),
    ('lrt2_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w.x,w.y,0,1);', [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0]),
    ('lrt2_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w.yx,0,1);', [0.5, 1.0, 0.0, 1.0], [0.5, 1.0, 0.0, 1.0], [0.5, 1.0, 0.0, 1.0], None),
    ('lrt2_m', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w*a.zw,0,1);', [0.25, 0.75, 0.0, 1.0], [0.25, 0.75, 0.0, 1.0], [0.25, 0.75, 0.0, 1.0], None),
    ('lrt2_y', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w.y,0,0,1);', [0.5, 0.0, 0.0, 1.0], [0.5, 0.0, 0.0, 1.0], [0.5, 0.0, 0.0, 1.0], None),
    ('lrt2_l', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(length(w),0,0,1);', [1.118034, 0.0, 0.0, 1.0], None, [1.118034, 0.0, 0.0, 1.0], None),
    ('l4a', '', '$4 w=false?a:a.x;return w;', [1.0, 1.0, 1.0, 1.0], [1.0, 1.0, 1.0, 1.0], [1.0, 1.0, 1.0, 1.0], [1.0, 1.0, 1.0, 1.0]),
    ('l4b', '', '$4 w=true?a.y:a;return w.wzyx;', [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5]),
    ('l4c', '', 'return true?a.y:a;', [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5]),
    ('l3', '', '$3 w=true?a.y:a.xyz;return float4(w,1);', [0.5, 0.5, 0.5, 1.0], [0.5, 0.5, 0.5, 1.0], [0.5, 0.5, 0.5, 1.0], [0.5, 0.5, 0.5, 1.0]),
    ('ld', '', 'return float4((true?a.y:a.xy),0,1);', [0.5, 0.5, 0.0, 1.0], [0.5, 0.5, 0.0, 1.0], [0.5, 0.5, 0.0, 1.0], [0.5, 0.5, 0.0, 1.0]),
    ('ldd', '', 'return float4((true?a.y:a.xy)*2,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
]


def evaluate(compiler, stage, scope, body):
    source = "%s\nfloat4 main(float4 a:TEXCOORD0):%s{%s}\n" % (scope, "COLOR" if stage == "fp" else "POSITION", body)
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text(source, encoding="utf-8")
        run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        if run.returncode or not output.exists():
            return "refused: " + (run.stdout + run.stderr).strip()[-200:]
        blob = output.read_bytes()
    try:
        return list(fp_eval.evaluate(blob, {"TEX0": A}) if stage == "fp" else vp.evaluate(
            blob, {}, inputs={8: A}, binary32=True, predication=True, indexed_constants=True)[0])
    except (AssertionError, fp_eval.Unmodelled) as problem:
        return "not evaluated: %r" % problem


def near(got, want):
    return not isinstance(got, str) and len(got) == len(want) and all(
        math.isclose(g, w, rel_tol=5e-7, abs_tol=1e-9) for g, w in zip(got, want))


def main():
    compiler = sys.argv[1]
    assert not near([0.1], [0.09997559]) and not near([math.nan], [0.1]) and near([0.0999755859375], [0.09997559])
    jobs = [(stage, kind, name, scope.replace("$", kind), body.replace("$", kind), want)
            for name, scope, body, *values in CASES
            for (kind, stage), want in zip((("half", "vp"), ("half", "fp"), ("fixed", "vp"), ("fixed", "fp")), values)
            if want is not None]
    with ThreadPoolExecutor(2) as pool:
        got = list(pool.map(lambda job: evaluate(compiler, job[0], job[3], job[4]), jobs))
    failures = ["%s %s %s: %s, expected %s" % (*job[:3], g, job[5]) for job, g in zip(jobs, got) if not near(g, job[5])]
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("known-condition-width: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())

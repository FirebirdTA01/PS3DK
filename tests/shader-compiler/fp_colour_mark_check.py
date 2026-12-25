"""The colour stays known as the colour when its last copies are merged.

`float2 w = h; w.x += a.z; return float4(w, h);` ended in two copies into R0.
One was a copy onto itself and went, the other was merged into a copy that was
not marked as the colour.  With no output left, the step that removes unread
instructions removed the whole program.
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

import fp_eval

A = [1.0, 2.0, 3.0, 4.0]
ROWS = [  # name, result type, body, value
    ("component store", "float4", "half2 h=a.xy;h.y=3h;float2 w=h;w.x+=a.z;return float4(w,h);", [4, 3, 1, 3]),
    ("indexed store", "float4", "half2 h=a.xy;h[1]=3h;float2 w=h;w.x+=a.z;return float4(w,h);", [4, 3, 1, 3]),
    ("fixed copy", "float4", "half2 h=a.xy;h[1]=1h;fixed2 w=h;w.x+=a.z-3;return float4(w,h);", [1, 1, 1, 1]),
    ("constants", "float4", "half2 h=1.5h;h.y=3h;float2 w=h;w.x+=1h;return float4(w,h);", [2.5, 3, 1.5, 3]),
    ("floats", "float4", "float2 h=a.xy;h.y=3;float2 w=h;w.x+=a.z;return float4(w,h);", [4, 3, 1, 3]),
    ("product", "float4", "half2 h=a.xy;h.y=3h;float2 w=h;w.x*=a.w;return float4(w,h);", [4, 3, 1, 3]),
    ("y changed", "float4", "half2 h=a.xy;h.x=3h;float2 w=h;w.y+=a.z;return float4(w,h);", [3, 5, 3, 2]),
    ("three and one", "float4", "half3 h=a.xyz;h.z=5h;float3 w=h;w.x+=a.z;return float4(w,h.z);", [4, 2, 5, 5]),
    ("half result", "half4", "half2 h=a.xy;h.y=3h;half2 w=h;w.x+=a.z;return half4(w,h);", [4, 3, 1, 3]),
    ("float in a half result", "half4", "half2 h=a.xy;h.y=3h;float2 w=h;w.x+=a.z;return half4(w,h);", [4, 3, 1, 3]),
    ("half copy", "float4", "half2 h=a.xy;h.y=3h;half2 w=h;w.x+=a.z;return float4(w,h);", [4, 3, 1, 3]),
    ("no store before", "float4", "half2 h=a.xy;float2 w=h;w.x+=a.z;return float4(w,h);", [4, 2, 1, 2]),
    ("other order", "float4", "half2 h=a.xy;h.y=3h;float2 w=h;w.x+=a.z;return float4(h,w);", [1, 3, 4, 3]),
    ("in a branch", "float4", "half2 h=a.xy;h.y=3h;float2 w=h;if(a.x>0)w.x+=a.z;return float4(w,h);", [4, 3, 1, 3]),
    ("branch not taken", "float4", "half2 h=a.xy;h.y=3h;float2 w=h;if(a.x>1)w.x+=a.z;return float4(w,h);", [1, 3, 1, 3]),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    failures, programs = [], 0
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.fpo"
        for name, result, body, value in ROWS:
            src.write_text("%s main(float4 a:TEXCOORD0):COLOR{%s}\n" % (result, body), encoding="utf-8")
            # As shipped, then with the copies kept, with each step and with all.
            for copies in (None, "0", "1", "2", "4", "7", "63"):
                programs += 1
                env = {k: v for k, v in os.environ.items() if k != "RSX_FP_COPIES"}
                if copies is not None:
                    env["RSX_FP_COPIES"] = copies
                output.unlink(missing_ok=True)
                run = subprocess.run([args.compiler, "-p", "sce_fp_rsx", "--emit-container", str(output), str(src)],
                                     capture_output=True, text=True, timeout=30, env=env)
                label = "%s, copies %s" % (name, copies)
                if run.returncode or not output.exists():
                    failures.append("%s: refused: %s" % (label, (run.stdout + run.stderr).strip()[-300:]))
                    continue
                try:
                    actual = list(fp_eval.evaluate(output.read_bytes(), {"TEX0": A}))
                except Exception as error:  # such as an output that was never written
                    failures.append("%s: %s: %s" % (label, type(error).__name__, error))
                    continue
                if actual != value:
                    failures.append("%s: value %s, expected %s" % (label, actual, value))
    for failure in failures:
        print("FAIL " + failure)
    print("fp-colour-mark: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())

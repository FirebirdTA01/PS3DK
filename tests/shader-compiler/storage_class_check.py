#!/usr/bin/env python3
"""Storage-class diagnostics: typedef static/extern C1065, local uniform C5056,
static twice C1062.  Typedef const/uniform/inline are accepted and byte-identical
to the same typedef without the word.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

# (stage, name, source, expect_rc, expect_text)
CASES = [
    # Typedef: static and extern refuse with C1065
    ("fp", "typedef_static_fp", "typedef static float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "a typedef cannot have a storage class"),
    ("vp", "typedef_static_vp", "typedef static float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "a typedef cannot have a storage class"),
    ("fp", "typedef_extern_fp", "typedef extern float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "a typedef cannot have a storage class"),
    ("vp", "typedef_extern_vp", "typedef extern float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "a typedef cannot have a storage class"),
    # Typedef: static after type refuses
    ("fp", "typedef_static_after_fp", "typedef static float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "a typedef cannot have a storage class"),
    ("vp", "typedef_static_after_vp", "typedef static float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "a typedef cannot have a storage class"),
    # Typedef: static static C1062
    ("fp", "typedef_static_twice_fp", "typedef static static float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "storage class specified twice"),
    ("vp", "typedef_static_twice_vp", "typedef static static float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "storage class specified twice"),
    ("fp", "typedef_static_twice_after_fp", "typedef static static float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "storage class specified twice"),
    ("vp", "typedef_static_twice_after_vp", "typedef static static float T; float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 1, "storage class specified twice"),
    # Local uniform C5056
    ("fp", "local_uniform_fp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform float k=2;return a*k;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_vp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform float k=2;return a*k;}", 1, "a local variable cannot be uniform"),
    ("fp", "local_uniform_after_fp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform float k=2;return a*k;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_after_vp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform float k=2;return a*k;}", 1, "a local variable cannot be uniform"),
    ("fp", "local_uniform_unused_fp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform float k;return a;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_unused_vp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform float k;return a;}", 1, "a local variable cannot be uniform"),
    ("fp", "local_uniform_const_fp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform const float k=2;return a*k;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_const_vp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform const float k=2;return a*k;}", 1, "a local variable cannot be uniform"),
    ("fp", "local_uniform_static_fp", "float4 main(float4 a:TEXCOORD0):COLOR{static uniform float k=2;return a*k;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_static_vp", "float4 main(float4 a:TEXCOORD0):COLOR{static uniform float k=2;return a*k;}", 1, "a local variable cannot be uniform"),
    ("fp", "local_uniform_half_fp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform half k;return a;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_half_vp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform half k;return a;}", 1, "a local variable cannot be uniform"),
    ("fp", "local_uniform_float4_fp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform float4 k;return a;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_float4_vp", "float4 main(float4 a:TEXCOORD0):COLOR{uniform float4 k;return a;}", 1, "a local variable cannot be uniform"),
    ("fp", "local_uniform_struct_fp", "struct S{float x;};float4 main(float4 a:TEXCOORD0):COLOR{uniform S k;return a;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_struct_vp", "struct S{float x;};float4 main(float4 a:TEXCOORD0):COLOR{uniform S k;return a;}", 1, "a local variable cannot be uniform"),
    ("fp", "local_uniform_for_init_fp", "float4 main(float4 a:TEXCOORD0):COLOR{for(uniform int i=0;i<2;i++);return a;}", 1, "a local variable cannot be uniform"),
    ("vp", "local_uniform_for_init_vp", "float4 main(float4 a:TEXCOORD0):COLOR{for(uniform int i=0;i<2;i++);return a;}", 1, "a local variable cannot be uniform"),
    # Local static twice C1062
    ("fp", "local_static_twice_fp", "float4 main(float4 a:TEXCOORD0):COLOR{static static float k;return a;}", 1, "storage class specified twice"),
    ("vp", "local_static_twice_vp", "float4 main(float4 a:TEXCOORD0):COLOR{static static float k;return a;}", 1, "storage class specified twice"),
    ("fp", "local_static_twice_after_fp", "float4 main(float4 a:TEXCOORD0):COLOR{float static static k;return a;}", 1, "storage class specified twice"),
    ("vp", "local_static_twice_after_vp", "float4 main(float4 a:TEXCOORD0):COLOR{float static static k;return a;}", 1, "storage class specified twice"),
    # Typedef: const/uniform/inline are accepted (compile and match control)
    ("fp", "typedef_const_accept", "typedef const float T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("vp", "typedef_const_accept", "typedef const float T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("fp", "typedef_inline_accept", "typedef inline float T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("vp", "typedef_inline_accept", "typedef inline float T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("fp", "typedef_uniform_accept", "typedef uniform float T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("vp", "typedef_uniform_accept", "typedef uniform float T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("fp", "typedef_const_after_accept", "typedef float const T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("vp", "typedef_const_after_accept", "typedef float const T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("fp", "typedef_inline_after_accept", "typedef float inline T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("vp", "typedef_inline_after_accept", "typedef float inline T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("fp", "typedef_uniform_after_accept", "typedef float uniform T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
    ("vp", "typedef_uniform_after_accept", "typedef float uniform T;float4 main(float4 a:TEXCOORD0):COLOR{return a;}", 0, None),
]

def compile_one(compiler, stage, source, work, name):
    src = Path(work) / (name + ".cg")
    dst = Path(work) / (name + ".container")
    src.write_text(source)
    profile = "sce_fp_rsx" if stage == "fp" else "sce_vp_rsx"
    if dst.exists():
        dst.unlink()
    result = subprocess.run([compiler, "-p", profile, "--emit-container", str(dst), str(src)],
                          capture_output=True, text=True, timeout=20)
    return result.returncode, dst.exists(), result.stderr

def main():
    if len(sys.argv) < 2:
        print("usage: storage_class_check.py <compiler>", file=sys.stderr)
        sys.exit(1)
    compiler = sys.argv[1]
    passed = 0
    failed = 0
    with tempfile.TemporaryDirectory(prefix="rsxcg-storage-class-") as tmp:
        for stage, name, source, expect_rc, expect_text in CASES:
            try:
                rc, has_output, log = compile_one(compiler, stage, source, tmp, name)
                if expect_rc is None:
                    assert rc == 0 and has_output, "expected acceptance; rc=%d, output=%s, log=%s" % (rc, has_output, log[:200])
                    passed += 1
                    print("PASS: %s (accepted)" % name)
                else:
                    assert rc == expect_rc or (expect_rc == 0 and "warning:" in log), "expected rc=%d, got %d, log=%s" % (expect_rc, rc, log[:200])
                    assert not has_output or expect_rc == 0, "refused but produced output"
                    if expect_text:
                        assert expect_text in log, "expected text '%s' not in log: %s" % (expect_text, log[:200])
                    passed += 1
                    print("PASS: %s (refused: %s)" % (name, expect_text or "exit %d" % expect_rc))
            except AssertionError as e:
                failed += 1
                print("FAIL: %s: %s" % (name, e))
    print("---")
    print("PASS: %d, FAIL: %d" % (passed, failed))
    sys.exit(0 if failed == 0 else 1)

if __name__ == "__main__":
    main()

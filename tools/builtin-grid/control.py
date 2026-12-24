#!/usr/bin/env python3
"""Self-controls for tools/builtin-grid/sweep.py.

Drives the real sweep.py against the real rsx-cg-compiler plus planted
mutant wrappers to prove that every failure class is detected and none is
misfiled:
  1. identical (real vs real)                 -> exit 0, SUM-CHECK OK, 0 diffs
  2. newly refused (mutant refuses min)       -> exit 1, NEWLY_REFUSED >= 1
  3. newly refused allowlisted                -> exit 0, allowlisted >= 1
  4. value changed (mutant flips dot)         -> exit 1, VALUE_CHANGED >= 1
  5. crash (mutant exits 134 on one call)     -> exit 1, CRASH >= 1 (not NEWLY_REFUSED)
  6. timeout (mutant sleeps past timeout)     -> exit 1, TIMEOUT >= 1
  7. inf/nan comparison (finite vs +inf, +inf vs -inf) -> exit 1, VALUE_CHANGED >= 1
  8. missing output on exit 0 (both sides)    -> exit 1, MISSING_OUTPUT >= 1 (never PASS)
  9. missing output on exit 0 (new side only) -> exit 1, MISSING_OUTPUT >= 1
 10. zero-byte output on exit 0               -> exit 1, MISSING_OUTPUT >= 1
 11. VP ADD source slot (s0 + s2, not s0 + s1) -> exact a + b
 12. newly undefined output                  -> exit 1, UNDEFINED_VALUE >= 1
 13. shared evaluator encodings and states   -> all twenty-three controls pass
"""
import importlib.util
import math
import os
import pathlib
import stat
import struct
import subprocess
import sys
import tempfile

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SWEEP = REPO_ROOT / "tools" / "builtin-grid" / "sweep.py"


def load_sweep_module():
    spec = importlib.util.spec_from_file_location("builtin_grid_sweep", SWEEP)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def make_wrapper(work, name, real_exe, mode):
    """Create a cross-platform Python-backed executable wrapper (.cmd on Windows, sh on POSIX)."""
    fp = load_sweep_module().fp_eval
    infinity_blobs = {}
    for tag, infinity in (("posinf_dot", math.inf), ("neginf_dot", -math.inf)):
        words = fp._ins(fp.MOV, 0, 15, [fp._src(fp.CONST)], end=1)
        words += list(struct.unpack('>4I', struct.pack('>4f', infinity, 11, 22, 33)))
        infinity_blobs[tag] = fp._container(words).hex()
    partial = fp._container(fp._ins(fp.MOV, 0, 1, [fp._src(fp.INPUT)], sel=4, end=1)).hex()
    py_script = work / f"fake_{name}.py"
    py_script.write_text(
        f"""import pathlib, subprocess, sys, time
REAL = {str(real_exe)!r}
MODE = {mode!r}
args = sys.argv[1:]
src_path = pathlib.Path(args[-1])
src = src_path.read_text(encoding='ascii', errors='replace')
if MODE == 'refuse_min' and 'min(' in src and 'fixed2 a' in src and 'half b' in src:
    sys.stderr.write('s.cg:5:1: error: ambiguous overloaded function reference (planted)\\n')
    sys.exit(1)
if MODE == 'wrong_dot' and 'dot(' in src and 'float3 a' in src and 'float3 b' in src:
    # Flip the sign of the return value by rewriting the shader before calling REAL
    mut = src.replace('return pack4(dot(a, b));', 'return pack4(-dot(a, b) + 1.0);')
    tmp_src = src_path.with_name('mut.cg')
    tmp_src.write_text(mut, encoding='ascii')
    args = args[:-1] + [str(tmp_src)]
    sys.exit(subprocess.run([REAL] + args).returncode)
if MODE in ('posinf_dot', 'neginf_dot') and 'dot(' in src and 'float3 a' in src and 'float3 b' in src:
    # Encoded MOV of an IEEE literal: independent of unmodelled EX2 opcodes.
    payload = {infinity_blobs!r}[MODE]
    with open(args[args.index('--emit-container') + 1], 'wb') as output:
        output.write(bytes.fromhex(payload))
    sys.exit(0)
if MODE == 'partial_dot' and 'dot(' in src and 'float3 a' in src and 'float3 b' in src:
    with open(args[args.index('--emit-container') + 1], 'wb') as output:
        output.write(bytes.fromhex({partial!r}))
    sys.exit(0)
if MODE == 'missing_min' and 'min(' in src and 'fixed2 a' in src and 'half b' in src:
    # Exit 0 without opening or writing the --emit-container output target
    sys.exit(0)
if MODE == 'empty_min' and 'min(' in src and 'fixed2 a' in src and 'half b' in src:
    # Open the --emit-container target (file or Windows named pipe) and write 0 bytes
    out_idx = args.index('--emit-container') + 1
    with open(args[out_idx], 'wb'):
        pass
    sys.exit(0)
if MODE == 'crash_min' and 'min(' in src and 'fixed2 a' in src and 'half b' in src:
    sys.stderr.write('planted signal abort\\n')
    sys.exit(134)
if MODE == 'hang_min' and 'min(' in src and 'fixed2 a' in src and 'half b' in src:
    time.sleep(10)
    sys.exit(0)
sys.exit(subprocess.run([REAL] + args).returncode)
""",
        encoding="utf-8",
    )
    if os.name == "nt":
        wrap = work / f"fake_{name}.cmd"
        wrap.write_text(f'@echo off\r\n"{sys.executable}" "{py_script}" %*\r\n', encoding="ascii")
    else:
        wrap = work / f"fake_{name}.sh"
        wrap.write_text(f'#!/usr/bin/env bash\nexec "{sys.executable}" "{py_script}" "$@"\n', encoding="ascii")
        wrap.chmod(wrap.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return wrap


def run_sweep(old_exe, new_exe, extra_args):
    cmd = [
        sys.executable, str(SWEEP),
        "--old", str(old_exe),
        "--new", str(new_exe),
        "--mode", "quick",
        "--stage", "fp",
        "--builtins", "min,dot",
        "--jobs", "1",
    ] + extra_args
    return subprocess.run(cmd, capture_output=True, text=True, timeout=120)


def main():
    if len(sys.argv) != 2:
        print("usage: control.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    real_exe = pathlib.Path(sys.argv[1]).resolve()
    if not real_exe.is_file():
        print(f"ERROR: compiler not found: {real_exe}", file=sys.stderr)
        return 2

    passed = 0
    failed = 0

    def check(label, cond, detail=""):
        nonlocal passed, failed
        if cond:
            passed += 1
            print(f"PASS: {label}")
        else:
            failed += 1
            print(f"FAIL: {label}\n{detail}", file=sys.stderr)

    with tempfile.TemporaryDirectory(prefix="bgrid_ctrl_") as td:
        work = pathlib.Path(td)

        # 1. Identical real vs real
        r1 = run_sweep(real_exe, real_exe, [])
        check("identical", r1.returncode == 0 and "SUM-CHECK OK" in r1.stdout and "VERDICT: PASS" in r1.stdout, r1.stdout + r1.stderr)

        # 2. Planted newly refused regression
        w_ref = make_wrapper(work, "refuse", real_exe, "refuse_min")
        r2 = run_sweep(real_exe, w_ref, [])
        check(
            "newly_refused",
            r2.returncode == 1 and "SUM-CHECK OK" in r2.stdout and "NEWLY_REFUSED (unlisted):" in r2.stdout and "min(fixed2, half)" in r2.stdout,
            r2.stdout + r2.stderr,
        )

        # 3. Planted newly refused allowlisted
        allow = work / "allow_ref.txt"
        allow.write_text("# expected refusal\nfp min(fixed2, half)\n", encoding="utf-8")
        r3 = run_sweep(real_exe, w_ref, ["--allow-newly-refused", str(allow)])
        check(
            "newly_refused_allowlisted",
            r3.returncode == 0 and "SUM-CHECK OK" in r3.stdout and "newly_refused_unlisted   : 0 (allowlisted=1)" in r3.stdout,
            r3.stdout + r3.stderr,
        )

        # 4. Planted changed value
        w_val = make_wrapper(work, "wrong_dot", real_exe, "wrong_dot")
        r4 = run_sweep(real_exe, w_val, [])
        check(
            "value_changed",
            r4.returncode == 1 and "SUM-CHECK OK" in r4.stdout and "VALUE_CHANGED (unlisted):" in r4.stdout and "dot(float3, float3)" in r4.stdout,
            r4.stdout + r4.stderr,
        )

        # 5. Planted crash (signal exit 134 -> CRASH, not NEWLY_REFUSED)
        w_crash = make_wrapper(work, "crash", real_exe, "crash_min")
        r5 = run_sweep(real_exe, w_crash, [])
        check(
            "crash_not_refusal",
            r5.returncode == 1 and "SUM-CHECK OK" in r5.stdout and "CRASH                    : 1" in r5.stdout and "NEWLY_REFUSED            : 0" in r5.stdout,
            r5.stdout + r5.stderr,
        )

        # 6. Planted timeout
        w_hang = make_wrapper(work, "hang", real_exe, "hang_min")
        r6 = run_sweep(real_exe, w_hang, ["--timeout", "2"])
        check(
            "timeout",
            r6.returncode == 1 and "SUM-CHECK OK" in r6.stdout and "TIMEOUT                  : 1" in r6.stdout,
            r6.stdout + r6.stderr,
        )

        # 7. Infinity and NaN comparison (unit + end-to-end finite vs +inf and +inf vs -inf)
        smod = load_sweep_module()
        pinf = float("inf")
        ninf = float("-inf")
        pnan = math.copysign(float("nan"), 1.0)
        nnan = math.copysign(float("nan"), -1.0)
        unit_ok = (
            not smod.vec_close([1.0, 1.0, 1.0, 1.0], [pinf, 1.0, 1.0, 1.0], 1e-3)
            and not smod.vec_close([1.0, 1.0, 1.0, 1.0], [ninf, 1.0, 1.0, 1.0], 1e-3)
            and not smod.vec_close([pinf, 1.0, 1.0, 1.0], [ninf, 1.0, 1.0, 1.0], 1e-3)
            and not smod.vec_close([pnan, 1.0, 1.0, 1.0], [pinf, 1.0, 1.0, 1.0], 1e-3)
            and not smod.vec_close([pnan, 1.0, 1.0, 1.0], [1.0, 1.0, 1.0, 1.0], 1e-3)
            and not smod.vec_close([pnan, 1.0, 1.0, 1.0], [nnan, 1.0, 1.0, 1.0], 1e-3)
            and smod.vec_close([pinf, ninf, pnan, nnan], [pinf, ninf, pnan, nnan], 1e-3)
        )
        w_pinf = make_wrapper(work, "posinf_dot", real_exe, "posinf_dot")
        w_ninf = make_wrapper(work, "neginf_dot", real_exe, "neginf_dot")
        r7a = run_sweep(real_exe, w_pinf, [])
        r7b = run_sweep(w_pinf, w_ninf, [])
        check(
            "inf_and_nan_exact",
            unit_ok
            and r7a.returncode == 1
            and "SUM-CHECK OK" in r7a.stdout
            and "VALUE_CHANGED (unlisted):" in r7a.stdout
            and "dot(float3, float3)" in r7a.stdout
            and r7b.returncode == 1
            and "SUM-CHECK OK" in r7b.stdout
            and "VALUE_CHANGED (unlisted):" in r7b.stdout
            and "dot(float3, float3)" in r7b.stdout,
            f"unit_ok={unit_ok}\n--- r7a (finite vs +inf) ---\n{r7a.stdout}{r7a.stderr}\n--- r7b (+inf vs -inf) ---\n{r7b.stdout}{r7b.stderr}",
        )

        # 8. Missing output container on exit 0 (both sides -> FATAL, never PASS)
        w_miss = make_wrapper(work, "missing_min", real_exe, "missing_min")
        r8 = run_sweep(w_miss, w_miss, [])
        check(
            "missing_output_both",
            r8.returncode == 1
            and "SUM-CHECK OK" in r8.stdout
            and "MISSING_OUTPUT           : 1" in r8.stdout
            and "VERDICT: FAIL" in r8.stdout,
            r8.stdout + r8.stderr,
        )

        # 9. Missing output container on exit 0 (new side only -> FATAL)
        r9 = run_sweep(real_exe, w_miss, [])
        check(
            "missing_output_one",
            r9.returncode == 1
            and "SUM-CHECK OK" in r9.stdout
            and "MISSING_OUTPUT           : 1" in r9.stdout
            and "VERDICT: FAIL" in r9.stdout,
            r9.stdout + r9.stderr,
        )

        # 10. Zero-byte output container on exit 0 (opened pipe/file, wrote 0 bytes -> FATAL)
        w_empty = make_wrapper(work, "empty_min", real_exe, "empty_min")
        r10 = run_sweep(w_empty, w_empty, [])
        check(
            "zero_byte_output",
            r10.returncode == 1
            and "SUM-CHECK OK" in r10.stdout
            and "MISSING_OUTPUT           : 1" in r10.stdout
            and "VERDICT: FAIL" in r10.stdout,
            r10.stdout + r10.stderr,
        )

        w_partial = make_wrapper(work, "partial_dot", real_exe, "partial_dot")
        partial_run = run_sweep(real_exe, w_partial, [])
        check("undefined_value_fatal", partial_run.returncode == 1
              and "UNDEFINED_VALUES (fatal):" in partial_run.stdout
              and "VERDICT: FAIL" in partial_run.stdout,
              partial_run.stdout + partial_run.stderr)

        # 11. VP ADD reads s0 and s2 in NV40 VP ucode (regression guard against s0 + s1)
        vp_add_cg = work / "vp_add.cg"
        vp_add_bin = work / "vp_add.bin"
        vp_add_cg.write_text(
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : POSITION "
            "{ return a + b; }\n",
            encoding="ascii",
        )
        vp_res = subprocess.run(
            [str(real_exe), "-p", "sce_vp_rsx", "--emit-container", str(vp_add_bin), str(vp_add_cg)],
            capture_output=True, text=True, timeout=30,
        )
        vp_ok = False
        vp_detail = f"rc={vp_res.returncode} err={vp_res.stderr}"
        if vp_res.returncode == 0 and vp_add_bin.is_file():
            va = [0.75, -1.25, 2.5, -0.5]
            vb = [-0.25, 3.5, -1.0, 4.25]
            got = smod.eval_prog("vp", vp_add_bin.read_bytes(), {0: va, 1: vb})
            want = [x + y for x, y in zip(va, vb)]
            vp_ok = smod.vec_close(got, want, 1e-5)
            vp_detail = f"got={got} want={want}"
        check("vp_add_source_slot", vp_ok, vp_detail)

    from evaluator_control import run as evaluator_controls
    check("shared_evaluators", evaluator_controls(load_sweep_module()))

    print(f"builtin-grid controls: {passed} pass, {failed} fail")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())

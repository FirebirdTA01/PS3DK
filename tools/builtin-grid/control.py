#!/usr/bin/env python3
"""Self-controls for tools/builtin-grid/sweep.py.

Drives the real sweep.py against the real rsx-cg-compiler plus five planted
mutant wrappers to prove that every failure class is detected and none is
misfiled:
  1. identical (real vs real)               -> exit 0, SUM-CHECK OK, 0 diffs
  2. newly refused (mutant refuses min)     -> exit 1, NEWLY_REFUSED >= 1
  3. newly refused allowlisted              -> exit 0, allowlisted >= 1
  4. value changed (mutant swaps args)      -> exit 1, VALUE_CHANGED >= 1
  5. crash (mutant exits 134 on one call)   -> exit 1, CRASH >= 1 (not NEWLY_REFUSED)
  6. timeout (mutant sleeps past timeout)   -> exit 1, TIMEOUT >= 1
"""
import os
import pathlib
import stat
import subprocess
import sys
import tempfile

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SWEEP = REPO_ROOT / "tools" / "builtin-grid" / "sweep.py"


def make_wrapper(work, name, real_exe, mode):
    """Create a cross-platform Python-backed executable wrapper (.cmd on Windows, sh on POSIX)."""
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

    print(f"builtin-grid controls: {passed} pass, {failed} fail")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())

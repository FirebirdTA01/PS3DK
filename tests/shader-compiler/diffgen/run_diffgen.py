#!/usr/bin/env python3
"""Differential value-based shader compiler test runner.

Compares Form A (shader construct under test) against Form B (plain float4
reference program, cross-checked against Python math for expression pairs)
using only in-repo microcode evaluators (vp_pow_vector_check and fp_eval /
fp_eval_ext). No external compiler or local files are needed.

Modes:
  run_diffgen.py <compiler>              CI mode: fixed-seed subset (~280 pairs),
                                         5 planted wrong-result mutants, and 4
                                         judge self-tests (< 3 minutes).
  run_diffgen.py <compiler> --full       Full matrix (~8,700 pairs).
  run_diffgen.py <compiler> --jobs N     Worker process count (default: min(4, cpu)).
  run_diffgen.py <compiler> --report P   Write JSON summary/results to path P.

Exit codes:
  0  All self-tests and planted mutants caught; every result matches
     known_faults.json (no new WRONG/unmodelled/crash, no stale fixed
     known-fault entry, no quiet refusal of a known-fault entry, and exact
     refused count match).
  1  Any regression, stale known-fault entry, refused-count drift, or
     self-test failure.
  2  CLI usage error.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
from pathlib import Path
import random
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))
import expr_cases  # noqa: E402
import write_cases  # noqa: E402

DEFAULT_KNOWN_PATH = HERE / "known_faults.json"
ALLOWED_FAULT_STATUSES = ("WRONG", "unmodelled")


def load_known_data(path):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    by_id = {}
    for entry in data["known_faults"]:
        card = entry["card"]
        fault = entry["fault"]
        exp_st = entry["expected_status"]
        if exp_st not in ALLOWED_FAULT_STATUSES:
            raise ValueError("invalid expected_status %r in %s" % (exp_st, fault))
        for cid in entry["cases"]:
            if cid in by_id:
                raise ValueError("duplicate case id %s in known_faults.json" % cid)
            by_id[cid] = {
                "fault": fault,
                "card": card,
                "expected_status": exp_st,
                "summary": entry["summary"],
            }
    return data, by_id


def select_ci_subset(w_cases, e_cases, known_data, seed, target_size):
    """Build a deterministic, fixed-seed CI subset covering every construct axis
    and every open fault group in known_faults.json."""
    rng = random.Random(seed)
    w_by_id = {c["id"]: c for c in w_cases}
    e_by_id = {c["id"]: c for c in e_cases}
    chosen_ids = []
    chosen_set = set()

    def add_id(cid):
        if cid not in chosen_set and (cid in w_by_id or cid in e_by_id):
            chosen_set.add(cid)
            chosen_ids.append(cid)

    # 1. Include up to 2 representatives per known open fault group so every
    #    tracked card is actively verified in CI (and goes red when repaired).
    for entry in known_data["known_faults"]:
        for cid in entry["cases"][:2]:
            add_id(cid)

    # 2. Cover every construct axis value in both halves deterministically.
    seen_axes = set()
    for c in w_cases:
        axes = (
            ("w_t", c["stage"], c["target"]),
            ("w_w", c["stage"], c["write"]),
            ("w_p", c["stage"], c["place"]),
            ("w_ty", c["stage"], c["type"]),
        )
        if any(a not in seen_axes for a in axes):
            add_id(c["id"])
            seen_axes.update(axes)

    for c in e_cases:
        axes = (
            ("e_s", c["stage"], c["source"]),
            ("e_o", c["stage"], c["op"]),
            ("e_u", c["stage"], c["use"]),
            ("e_ty", c["stage"], c["type"]),
        )
        if any(a not in seen_axes for a in axes):
            add_id(c["id"])
            seen_axes.update(axes)

    # 3. Fill up to target_size with a fixed-seed sample across remaining cases,
    #    split evenly between write_cases and expr_cases.
    rem_w = [c["id"] for c in w_cases if c["id"] not in chosen_set]
    rem_e = [c["id"] for c in e_cases if c["id"] not in chosen_set]
    rng.shuffle(rem_w)
    rng.shuffle(rem_e)
    iw = ie = 0
    while len(chosen_ids) < target_size and (iw < len(rem_w) or ie < len(rem_e)):
        if iw < len(rem_w):
            add_id(rem_w[iw])
            iw += 1
        if len(chosen_ids) < target_size and ie < len(rem_e):
            add_id(rem_e[ie])
            ie += 1

    sel_w = [w_by_id[cid] for cid in chosen_ids if cid in w_by_id]
    sel_e = [e_by_id[cid] for cid in chosen_ids if cid in e_by_id]
    return sel_w, sel_e


def judge_results(records, known_by_id, expected_refused):
    """Strictly compare measured results against known_faults and expected_refused.

    Returns dict of failure buckets; empty buckets mean PASS.
    """
    seen_ids = set()
    unlisted_faults = []
    stale_fixed = []
    quiet_refused = []
    status_mismatch = []
    refused_ids = []
    counts = {}

    for rec in records:
        cid = rec["id"]
        st = rec["status"]
        seen_ids.add(cid)
        counts[st] = counts.get(st, 0) + 1
        if st == "refused":
            refused_ids.append(cid)

        kn = known_by_id.get(cid)
        if kn is not None:
            if st == "same":
                stale_fixed.append((cid, kn["card"], kn["fault"]))
            elif st == "refused":
                quiet_refused.append((cid, kn["card"], kn["fault"], rec.get("detail", "")))
            elif st != kn["expected_status"]:
                status_mismatch.append((cid, kn["card"], kn["fault"], kn["expected_status"], st, rec.get("detail", "")))
        else:
            if st not in ("same", "refused"):
                unlisted_faults.append((cid, st, rec.get("detail", "")))

    refused_count = len(refused_ids)
    refused_drift = None
    if expected_refused is not None and refused_count != expected_refused:
        refused_drift = (refused_count, expected_refused)

    ok = not (unlisted_faults or stale_fixed or quiet_refused or status_mismatch or refused_drift)
    return {
        "ok": ok,
        "counts": counts,
        "unlisted_faults": unlisted_faults,
        "stale_fixed": stale_fixed,
        "quiet_refused": quiet_refused,
        "status_mismatch": status_mismatch,
        "refused_drift": refused_drift,
        "refused_count": refused_count,
    }


def run_judge_self_tests():
    """Verify the bidirectional judge catches all 4 failure classes."""
    known = {
        "case_known": {
            "fault": "demo_fault",
            "card": "t_00000000",
            "expected_status": "WRONG",
            "summary": "demo",
        }
    }
    base = [
        {"id": "case_ok", "status": "same", "detail": ""},
        {"id": "case_ref", "status": "refused", "detail": "unsupported"},
        {"id": "case_known", "status": "WRONG", "detail": "mismatch"},
    ]
    # 0. Exact match passes
    r0 = judge_results(base, known, expected_refused=1)
    assert r0["ok"], "judge self-test 0 (clean baseline) failed: %s" % (r0,)

    # 1. Regression: previously clean pair becomes WRONG
    m1 = [dict(r) for r in base]
    m1[0]["status"] = "WRONG"
    r1 = judge_results(m1, known, expected_refused=1)
    assert not r1["ok"] and len(r1["unlisted_faults"]) == 1, "judge missed unlisted WRONG"

    # 2. Stale xfail: known fault becomes same (repaired!)
    m2 = [dict(r) for r in base]
    m2[2]["status"] = "same"
    r2 = judge_results(m2, known, expected_refused=1)
    assert not r2["ok"] and len(r2["stale_fixed"]) == 1, "judge missed stale KNOWN->same"

    # 3. Quiet refusal: known fault stops compiling
    m3 = [dict(r) for r in base]
    m3[2]["status"] = "refused"
    r3 = judge_results(m3, known, expected_refused=2)
    assert not r3["ok"] and len(r3["quiet_refused"]) == 1, "judge missed quiet KNOWN->refused"

    # 4. New refusal: refused count changes
    m4 = [dict(r) for r in base]
    m4[0]["status"] = "refused"
    r4 = judge_results(m4, known, expected_refused=1)
    assert not r4["ok"] and r4["refused_drift"] == (2, 1), "judge missed refused count drift"


def run_planted_mutants(cc_path):
    """Run the 5 deliberate wrong-result mutants; all 5 must be caught as WRONG."""
    mutants = expr_cases.build_proof_mutants()
    with tempfile.TemporaryDirectory(prefix="ps3diffgen-mut-") as td:
        wdir = Path(td)
        b_cache = {}
        caught = 0
        for m in mutants:
            r = expr_cases.eval_case_one(cc_path, wdir, b_cache, m)
            if r["status"] != "WRONG":
                raise AssertionError(
                    "planted mutant %s was NOT caught as WRONG (got %s: %s)"
                    % (m["id"], r["status"], r.get("detail", ""))
                )
            caught += 1
    return caught


def run_cases_parallel(cc_path, w_cases, e_cases, jobs):
    records = []
    if jobs <= 1:
        if w_cases:
            records.extend(write_cases.run_batch((0, cc_path, w_cases)))
        if e_cases:
            records.extend(expr_cases.run_batch((1, cc_path, e_cases)))
        return records

    tasks = []
    chunk_w = max(1, (len(w_cases) + jobs * 2 - 1) // (jobs * 2)) if w_cases else 0
    chunk_e = max(1, (len(e_cases) + jobs * 2 - 1) // (jobs * 2)) if e_cases else 0
    bid = 0
    for i in range(0, len(w_cases), chunk_w or 1):
        if w_cases:
            tasks.append(("w", bid, w_cases[i:i + chunk_w]))
            bid += 1
    for i in range(0, len(e_cases), chunk_e or 1):
        if e_cases:
            tasks.append(("e", bid, e_cases[i:i + chunk_e]))
            bid += 1

    with ThreadPoolExecutor(max_workers=jobs) as ex:
        futs = []
        for kind, b_id, batch in tasks:
            fn = write_cases.run_batch if kind == "w" else expr_cases.run_batch
            futs.append(ex.submit(fn, (b_id, cc_path, batch)))
        for fut in as_completed(futs):
            records.extend(fut.result())
    return records


def main(argv=None):
    ap = argparse.ArgumentParser(description="Differential shader compiler value test")
    ap.add_argument("compiler", type=Path, help="Path to rsx-cg-compiler executable")
    ap.add_argument("--full", action="store_true", help="Run the full ~8,700-pair matrix instead of the CI subset")
    ap.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1), help="Parallel worker count")
    ap.add_argument("--known", type=Path, default=DEFAULT_KNOWN_PATH, help="Path to known_faults.json")
    ap.add_argument("--report", type=Path, default=None, help="Optional JSON report output path")
    args = ap.parse_args(argv)

    if not args.compiler.is_file():
        print("FAIL: compiler not found: %s" % args.compiler, file=sys.stderr)
        return 2

    t0 = time.time()
    known_data, known_by_id = load_known_data(args.known)

    # 1. Pure-Python bidirectional judge self-tests
    run_judge_self_tests()

    # 2. 5 planted wrong-result mutants
    n_mut = run_planted_mutants(args.compiler)

    # 3. Build case sets
    w_all = write_cases.build_all_cases()
    e_all = expr_cases.build_all_cases()
    mode = "full" if args.full else "ci"
    if args.full:
        sel_w, sel_e = w_all, e_all
    else:
        sel_w, sel_e = select_ci_subset(
            w_all, e_all, known_data,
            seed=known_data["seed"],
            target_size=known_data["ci_subset_size"],
        )

    records = run_cases_parallel(args.compiler, sel_w, sel_e, max(1, args.jobs))
    exp_ref = known_data["expected_refused"].get(mode)
    verdict = judge_results(records, known_by_id, exp_ref)
    elapsed = time.time() - t0

    if args.report:
        args.report.write_text(
            json.dumps({
                "mode": mode,
                "elapsed_sec": round(elapsed, 2),
                "total_pairs": len(records),
                "planted_mutants_caught": n_mut,
                "verdict": {k: v for k, v in verdict.items()},
                "records": records,
            }, indent=2),
            encoding="utf-8",
        )

    if not verdict["ok"]:
        print("FAIL: shader-differential-generator (%s, %d pairs, %.1fs)" % (mode, len(records), elapsed), file=sys.stderr)
        if verdict["unlisted_faults"]:
            print("  UNLISTED FAULTS (%d):" % len(verdict["unlisted_faults"]), file=sys.stderr)
            for cid, st, det in verdict["unlisted_faults"][:15]:
                print("    %s [%s]: %s" % (cid, st, det[:140]), file=sys.stderr)
        if verdict["stale_fixed"]:
            print("  STALE KNOWN FAULTS NOW FIXED (%d) — remove from known_faults.json:" % len(verdict["stale_fixed"]), file=sys.stderr)
            for cid, card, fault in verdict["stale_fixed"][:15]:
                print("    %s (card=%s, fault=%s)" % (cid, card, fault), file=sys.stderr)
        if verdict["quiet_refused"]:
            print("  KNOWN FAULTS STOPPED COMPILING (%d):" % len(verdict["quiet_refused"]), file=sys.stderr)
            for cid, card, fault, det in verdict["quiet_refused"][:15]:
                print("    %s (card=%s, fault=%s): %s" % (cid, card, fault, det[:100]), file=sys.stderr)
        if verdict["status_mismatch"]:
            print("  KNOWN FAULT STATUS CHANGED (%d):" % len(verdict["status_mismatch"]), file=sys.stderr)
            for cid, card, fault, exp_st, got_st, det in verdict["status_mismatch"][:15]:
                print("    %s (card=%s, fault=%s): expected=%s got=%s (%s)" % (cid, card, fault, exp_st, got_st, det[:80]), file=sys.stderr)
        if verdict["refused_drift"]:
            got_r, exp_r = verdict["refused_drift"]
            print("  REFUSED COUNT CHANGED: got %d, pinned %d (mode=%s)" % (got_r, exp_r, mode), file=sys.stderr)
        return 1

    c = verdict["counts"]
    print(
        "PASS: shader-differential-generator (mode=%s, seed=%d, pairs=%d [writes=%d, exprs=%d], "
        "same=%d, known_wrong=%d, known_unmodelled=%d, refused=%d [pinned=%d], "
        "planted_mutants=%d/5, judge_selftests=4/4, %.1fs)"
        % (
            mode, known_data["seed"], len(records), len(sel_w), len(sel_e),
            c.get("same", 0), c.get("WRONG", 0), c.get("unmodelled", 0),
            verdict["refused_count"], exp_ref, n_mut, elapsed,
        )
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())

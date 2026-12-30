#!/usr/bin/env python3
"""Differential value-based shader compiler test runner.

Compares Form A (shader construct under test) against Form B (plain float4
reference program), and both against values computed in Python,
using only in-repo microcode evaluators (vp_pow_vector_check and fp_eval /
fp_eval_ext). No external compiler or local files are needed.

Modes:
  run_diffgen.py <compiler>              CI mode: fixed-seed subset (~280 pairs),
                                         15 planted wrong results, and the
                                         judge and evaluator self-tests.
  run_diffgen.py <compiler> --full       Full matrix (8,733 pairs).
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
import hashlib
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
from diffgen_expected import is_conditional, shows_condition  # noqa: E402
import expr_cases  # noqa: E402
import fp_eval  # noqa: E402
import fp_eval_ext  # noqa: E402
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


def refused_digest(ids):
    return hashlib.sha256("\n".join(sorted(ids)).encode()).hexdigest()[:16]


def check_known_ids(known_by_id, all_ids):
    """Every listed fault must name a case that is generated."""
    gone = sorted(set(known_by_id) - set(all_ids))
    if gone:
        raise ValueError("known_faults.json lists cases that are not generated: %s" % ", ".join(gone[:5]))


def judge_results(records, known_by_id, expected_refused, selected_ids=None, expected_digest=None):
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

    missing = sorted(set(selected_ids or ()) - seen_ids)
    refused_count = len(refused_ids)
    digest = refused_digest(refused_ids)
    refused_drift = None
    if expected_refused is not None and refused_count != expected_refused:
        refused_drift = (refused_count, expected_refused)
    refused_set_changed = None
    if expected_digest is not None and digest != expected_digest:
        refused_set_changed = (digest, expected_digest)

    ok = not (unlisted_faults or stale_fixed or quiet_refused or status_mismatch or refused_drift
              or refused_set_changed or missing)
    return {
        "ok": ok,
        "counts": counts,
        "unlisted_faults": unlisted_faults,
        "stale_fixed": stale_fixed,
        "quiet_refused": quiet_refused,
        "status_mismatch": status_mismatch,
        "refused_drift": refused_drift,
        "refused_count": refused_count,
        "refused_digest": digest,
        "refused_set_changed": refused_set_changed,
        "missing": missing,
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

    # 5. Another case is refused while the count stays the same
    m5 = [dict(r) for r in base]
    m5[0]["status"], m5[1]["status"] = "refused", "same"
    r5 = judge_results(m5, known, expected_refused=1, expected_digest=refused_digest(["case_ref"]))
    assert not r5["ok"] and r5["refused_set_changed"], "judge missed a changed refused case"

    # 6. A selected case without a result
    r6 = judge_results(base[:2], known, expected_refused=1, selected_ids=[r["id"] for r in base])
    assert not r6["ok"] and r6["missing"] == ["case_known"], "judge missed a case without a result"

    # 7. A listed fault whose case is no longer generated
    try:
        check_known_ids(known, ["case_ok", "case_ref"])
    except ValueError:
        pass
    else:
        raise AssertionError("a listed fault without a generated case was accepted")


def run_evaluator_self_test():
    """RSQ(4) = 0.5 doubled three times in a LOOP is 4; an unwritten result lane is an error."""
    ins, src, blob = fp_eval._ins, fp_eval._src, fp_eval._container
    inputs = {"TEX0": [4.0, 4.0, 4.0, 4.0]}
    tex0 = src(fp_eval.INPUT)
    loop = [(3 << 24), 7 << 18, (1 << 31) | (3 << 2) | (1 << 19), 12]
    r1 = src(fp_eval.TEMP, 1)
    prog = (ins(fp_eval_ext.RSQ, 1, 15, [tex0], sel=4) + loop
            + ins(fp_eval.ADD, 1, 15, [r1, r1]) + ins(fp_eval.MOV, 0, 15, [r1], end=1))
    got = fp_eval_ext.evaluate_fp(blob(prog), inputs)
    assert got == [4.0] * 4, "RSQ before a loop gives %s" % (got,)
    try:
        fp_eval_ext.evaluate_fp(blob(ins(fp_eval_ext.RSQ, 0, 7, [tex0], sel=4, end=1)), inputs)
    except fp_eval.UndefinedValue:
        return
    raise AssertionError("an unwritten result lane was read as a value")


def check_conditions_show(w_cases):
    """The inputs must tell every `if` from one that is always, or never, taken."""
    for case in w_cases:
        if is_conditional(case):
            vectors = write_cases.SMALL_VECS if case["small"] else write_cases.STD_VECS
            for forced in (True, False):
                if not shows_condition(case, vectors, forced):
                    raise AssertionError("%s gives the same values when its condition is always %s"
                                         % (case["id"], forced))


# (case, change, what the change is).  "both" changes the two forms alike, as a
# fault in a shared helper of the generator does.
WRITE_MUTANTS = (
    ("fp__local__compound__if__half4", "both", "b.x > 0.0", "b.x < 0.0"),
    ("fp__local__whole__if_else__float4", "both", "b.x > 0.0", "b.x < 0.0"),
    ("vp__local__whole_struct__unrolled_loop__float4", "both", "_n < 3", "_n < 2"),
    ("vp__local__compound__runtime_loop__float4", "both", "_k = 0.0", "_k = 1.0"),
    ("fp__local__whole__after_early_return__float4", "both", "b.x > 0.0", "b.x < 0.0"),
    ("fp__local__whole__if_else__int1", "a", "b.x > 0.0", "b.x > -16.0"),
    ("vp__local__one_comp__if__bool4", "a", "b.x > 0.0", "b.x > -16.0"),
    ("fp__out_struct_multi__whole__straight__float4", "a", "extra = d", "extra = -d"),
    ("fp__out_param_nosem__whole__straight__float4", "a", "other = d", "other = -d"),
    ("fp__out_struct_multi__whole__straight__float4", "b", "return la;", "return 1.0 / 0.0;"),
)


def run_write_mutants(cc_path, w_cases):
    by_id = {c["id"]: c for c in w_cases}
    batch = []
    for cid, form, old, new in WRITE_MUTANTS:
        m = dict(by_id[cid])
        for key in ("a_src", "b_src") if form == "both" else (form + "_src",):
            if old not in m[key]:
                raise AssertionError("mutant of %s: %r is not in %s" % (cid, old, key))
            m[key] = m[key].replace(old, new)
        batch.append(m)
    clean = write_cases.run_batch((0, cc_path, [by_id[m[0]] for m in WRITE_MUTANTS]))
    for r in clean:
        if r["status"] != "same":
            raise AssertionError("%s must agree before it is changed: %s %s" % (r["id"], r["status"], r["detail"]))
    for r, (cid, form, old, new) in zip(write_cases.run_batch((0, cc_path, batch)), WRITE_MUTANTS):
        if r["status"] not in ("WRONG", "oracle_mismatch"):
            raise AssertionError("mutant of %s (%s, %s: %s) was not caught: %s %s"
                                 % (cid, form, old, new, r["status"], r["detail"]))
    return len(batch)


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
    ap.add_argument("--full", action="store_true", help="Run the full 8,733-pair matrix instead of the CI subset")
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
    run_evaluator_self_test()

    # 2. Build the cases and plant wrong results
    w_all = write_cases.build_all_cases()
    e_all = expr_cases.build_all_cases()
    check_known_ids(known_by_id, [c["id"] for c in w_all + e_all])
    check_conditions_show(w_all)
    n_mut = run_planted_mutants(args.compiler)
    n_write_mut = run_write_mutants(args.compiler, w_all)

    # 3. Select the cases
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
    verdict = judge_results(records, known_by_id, exp_ref,
                            selected_ids=[c["id"] for c in sel_w + sel_e],
                            expected_digest=known_data["refused_digest"].get(mode))
    elapsed = time.time() - t0

    if args.report:
        args.report.write_text(
            json.dumps({
                "mode": mode,
                "elapsed_sec": round(elapsed, 2),
                "total_pairs": len(records),
                "planted_mutants_caught": n_mut + n_write_mut,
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
        if verdict["refused_set_changed"]:
            print("  OTHER CASES ARE REFUSED: digest %s, pinned %s (mode=%s); compare two --report files"
                  % (verdict["refused_set_changed"] + (mode,)), file=sys.stderr)
        if verdict["missing"]:
            print("  CASES WITHOUT A RESULT (%d): %s" % (len(verdict["missing"]), ", ".join(verdict["missing"][:5])), file=sys.stderr)
        return 1

    c = verdict["counts"]
    print(
        "PASS: shader-differential-generator (mode=%s, seed=%d, pairs=%d [writes=%d, exprs=%d], "
        "same=%d, known_wrong=%d, known_unmodelled=%d, refused=%d [pinned=%d], "
        "planted_mutants=%d/%d, judge_selftests=7/7, %.1fs)"
        % (
            mode, known_data["seed"], len(records), len(sel_w), len(sel_e),
            c.get("same", 0), c.get("WRONG", 0), c.get("unmodelled", 0),
            verdict["refused_count"], exp_ref, n_mut + n_write_mut, 5 + len(WRITE_MUTANTS), elapsed,
        )
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())

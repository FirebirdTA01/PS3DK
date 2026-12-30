"""A discard below a loop that has both a break and a continue.

A statically expanded loop with a `break` and a `continue` tests its "not left
yet" flag twice on one path.  The pass that gives every discard the condition
under which it is reached then met a merge whose second edge can never be
walked, and refused the program ("not a complementary pair of arms of one
branch").  That edge takes no part in the merge.

Every row is judged by VALUE against a plain Python rendering: the colour, or
None where the fragment is discarded.  TEXCOORD0.x is the value added,
TEXCOORD0.y the cut-off the discard tests, TEXCOORD1.x the limit of the break
and TEXCOORD1.y the turn the continue skips.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

import fp_eval

HEAD = ('float4 main(float3 p : TEXCOORD0, float3 q : TEXCOORD1) : COLOR {\n'
        ' float s = 0; float t = 0;\n')
LOOP = (' for (int i = 0; i < %d; i++) { if (float(i) > q.x) break;'
        ' if (float(i) == q.y) continue; s += p.x; t += 1; }\n')
HELPER = ('void walk(float3 p, float3 q, out float s, out float t) {\n s = 0; t = 0;\n'
          + LOOP % 4 + '}\n')


def loop(x, limit, skip, trips):
    s = t = 0.0
    for i in range(trips):
        if i > limit:
            break
        if i == skip:
            continue
        s += x
        t += 1.0
    return s, t


def r_below(trips):
    def f(x, cut, limit, skip):
        s, t = loop(x, limit, skip, trips)
        return None if s < cut else [s, t]
    return f


def r_between(x, cut, limit, skip):
    s, t = loop(x, limit, skip, 4)
    if s < cut:
        return None
    s2, t2 = loop(x, limit, skip, 3)
    return [s + s2, t + t2]


def r_inside(x, cut, limit, skip):
    s = t = 0.0
    for i in range(4):
        if i > limit:
            break
        if i == skip:
            continue
        s += x
        if s > cut:
            return None
        t += 1.0
    return [s, t]


TAIL = ' return float4(s, t, 0, 1);\n}\n'
ROWS = {
    'one_turn': (HEAD + LOOP % 1 + ' if (s < p.y) discard;\n' + TAIL, r_below(1)),
    'four_turns': (HEAD + LOOP % 4 + ' if (s < p.y) discard;\n' + TAIL, r_below(4)),
    'in_a_helper': (HELPER + 'float4 main(float3 p : TEXCOORD0, float3 q : TEXCOORD1) : COLOR {\n'
                    ' float s; float t; walk(p, q, s, t);\n if (s < p.y) discard;\n' + TAIL, r_below(4)),
    'second_loop_below_the_discard': (
        HEAD + LOOP % 4 + ' if (s < p.y) discard;\n'
        + (LOOP % 3).replace('int i', 'int k').replace('(i)', '(k)').replace('i < ', 'k < ').replace('i++', 'k++')
        + TAIL, r_between),
    'discard_inside_the_loop': (
        HEAD + ' for (int i = 0; i < 4; i++) { if (float(i) > q.x) break; if (float(i) == q.y) continue;'
        ' s += p.x; if (s > p.y) discard; t += 1; }\n' + TAIL, r_inside),
}
# x, cut-off, limit of the break, turn skipped.  A comparison that only feeds
# a discard is written in fixed precision, as the established compiler writes
# it, and the evaluator judges that only for values that fixed precision
# holds: so the sums and cut-offs here stay inside -2..2 in steps of 1/1024.
VECTORS = [(0.25, 0.125, 9.0, 9.0), (0.25, 0.75, 9.0, 9.0), (0.25, 1.5, 9.0, 9.0), (0.25, 0.625, 1.0, 9.0),
           (0.25, 0.375, 1.0, 0.0), (0.25, 0.875, 9.0, 2.0), (0.25, 0.0625, -1.0, 9.0), (0.25, -1.0, -1.0, 0.0),
           (0.5, 1.25, 2.0, 1.0), (0.5, 0.75, 2.0, 1.0), (0.125, 0.375, 9.0, 3.0), (0.125, 0.5, 9.0, 3.0)]


# Every path into the block of the inner discard holds `p.x > 0` both taken and
# not taken: no path reaches it.  One such set is kept, so the discard never
# fires; with none kept it would have no condition and remove every fragment.
def r_unreached_then_cut(x, cut, limit, skip):
    return None if cut < 0 else [1.0 if x > 0 else 0.0, 0.0]


def r_unreached(x, cut, limit, skip):
    return [1.0 if x > 0 else 0.0, 0.0]


UNREACHED_ROWS = {
    'two_unreachable_paths_meet': (
        HEAD + ' if (p.x > 0) { if (p.x > 0) { s += 1; } else { if (q.x > 0) { s += 2; } else { t += 2; } discard; } }\n'
        ' if (p.y < 0) discard;\n' + TAIL, r_unreached_then_cut),
    'one_unreachable_path': (
        HEAD + ' if (p.x > 0) { if (p.x > 0) { s += 1; } else { discard; } }\n' + TAIL, r_unreached),
}
UNREACHED_VECTORS = [(x, cut, limit, 0.0) for x in (-0.5, 0.0, 0.5) for cut in (-0.5, 0.0, 0.5)
                     for limit in (-0.5, 0.0, 0.5)]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('compiler')
    args = parser.parse_args()
    failures, total, killed, kept = [], 0, 0, 0
    with tempfile.TemporaryDirectory(prefix='discard-after-loop-exits-') as tmp:
        for name, (source, expected) in list(ROWS.items()) + list(UNREACHED_ROWS.items()):
            vectors = UNREACHED_VECTORS if name in UNREACHED_ROWS else VECTORS
            total += 1
            src, dst = Path(tmp) / (name + '.cg'), Path(tmp) / (name + '.fpo')
            src.write_text(source)
            run = subprocess.run([args.compiler, '-p', 'sce_fp_rsx', '--emit-container', str(dst), str(src)],
                                 capture_output=True, text=True, timeout=60)
            if run.returncode != 0 or not dst.exists():
                text = (run.stdout + run.stderr).strip().splitlines()
                failures.append('%s refused: %s' % (name, (text or ['?'])[0][:160]))
                continue
            blob = dst.read_bytes()
            for x, cut, limit, skip in vectors:
                want = expected(x, cut, limit, skip)
                try:
                    got = fp_eval.evaluate(blob, {'TEX0': [x, cut, 0.0, 1.0], 'TEX1': [limit, skip, 0.0, 1.0]},
                                           scalar_kill=True)
                except Exception as exc:  # the evaluator names what it cannot judge
                    failures.append('%s %r: evaluator: %s' % (name, (x, cut, limit, skip), exc))
                    break
                got = None if got is None else list(got)[:2]
                if got != want:
                    failures.append('%s %r: got %r, want %r' % (name, (x, cut, limit, skip), got, want))
                    break
                killed += want is None
                kept += want is not None
    # The inputs must show both outcomes, or the rows prove nothing about the discard.
    if not failures and (killed < 5 or kept < 5):
        failures.append('inputs give %d discarded and %d kept fragments; both must occur' % (killed, kept))
    for line in failures:
        print('FAIL:', line)
    print('discard after loop exits: rows=%d fail=%d; discarded %d, kept %d' % (total, len(failures), killed, kept))
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())

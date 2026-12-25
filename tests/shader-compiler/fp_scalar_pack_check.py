"""Scalars share registers when a fragment program is over the register budget (fp-scalar-packing).

Every temporary used to get a whole register, also a scalar that uses one
lane of it, and a program holding more than 48 values at a time was refused.
Scalars are packed four to a register where that gives fewer registers; -O0
keeps a program that fits unpacked.

Three parts judged by VALUE, and a refusal row (a program no build can emit
is refused at -O0 with the default level's exit code and diagnostics).  The
value parts are judged with the evaluator against a plain Python
rendering (dyadic inputs and constants, so every expected value is exact in
binary32):

  wide       120 scalars, each multiplied with the one 60 places on, so 60 of
             them are held at once in any order.  Refused before; accepted
             now, within 48 registers.
  fits       the same shape with 40 scalars is under the budget and is
             compiled twice, at -O0 (unpacked) and at the default level:
             both compute the same values, the two containers differ, and the
             default one uses fewer registers.
  forced     the value rows of the self-copy and lane-move tests (selects,
             lerps, lane copies, a kept loop) compiled at the default level,
             so the rewrite is exercised on shapes the wide program does not
             have.  The default level keeps the build with the fewest
             registers, then the fewest instructions, so each row is held to
             no more registers than -O0 gives it, and to no more instructions
             where the register counts are equal.
"""
import argparse
import math
import subprocess
import tempfile
from pathlib import Path

import fp_eval
import fp_lane_move_check
import fp_self_copy_check
import fp_sources

VECTORS = [(0.25, 0.5), (1.75, 2.25), (3.5, 0.75), (-1.25, 4.5), (2.0, 3.0), (5.75, -2.25)]


def wide_source(count):
    half = count // 2
    lines = ['float4 main(float2 p : TEXCOORD0) : COLOR {']
    for i in range(count):
        lines.append(' float s%d = frac(p.x * %s + p.y);' % (i, (i + 1) / 4.0))
    lines.append(' float total = 0.0;')
    for i in range(count):
        lines.append(' total += s%d * s%d;' % (i, (i + half) % count))
    lines.append(' return float4(total, s0, 0, 1);')
    lines.append('}')
    return '\n'.join(lines) + '\n'


def wide_expected(count, x, y):
    s = [x * ((i + 1) / 4.0) + y for i in range(count)]
    s = [v - math.floor(v) for v in s]
    half = count // 2
    return [sum(s[i] * s[(i + half) % count] for i in range(count)), s[0]]


def compile_blob(compiler, tmp, name, source, unpacked=False):
    src, dst = Path(tmp) / (name + '.cg'), Path(tmp) / (name + '.bin')
    src.write_text(source)
    run = subprocess.run([compiler, '-p', 'sce_fp_rsx'] + (['-O0'] if unpacked else []) +
                         ['--emit-container', str(dst), str(src)],
                         capture_output=True, text=True, timeout=120)
    if run.returncode != 0 or not dst.exists():
        text = [l for l in (run.stdout + run.stderr).strip().splitlines() if 'nv40' in l or 'error' in l]
        return None, (text or ['refused'])[0][:160]
    return dst.read_bytes(), ''


def registers(blob):
    top = -1
    for w, _ in fp_sources.instructions(fp_sources.ucode_words(blob)):
        if (w[2] >> 31) & 1 or (w[0] >> 30) & 1:
            continue
        index = (w[0] >> 1) & 0x3F
        top = max(top, index >> 1 if (w[0] >> 7) & 1 else index)
    return top + 1


def length(blob):
    return sum(1 for _ in fp_sources.instructions(fp_sources.ucode_words(blob)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('compiler')
    args = parser.parse_args()
    failures = []
    tests = 0
    with tempfile.TemporaryDirectory(prefix='fp-scalar-pack-') as tmp:
        tests += 1
        blob, why = compile_blob(args.compiler, tmp, 'wide', wide_source(120))
        if blob is None:
            failures.append('wide refused: ' + why)
        else:
            used = registers(blob)
            if used > 48:
                failures.append('wide: %d registers, the hardware has 48' % used)
            for x, y in VECTORS:
                want = wide_expected(120, x, y)
                try:
                    got = list(fp_eval.evaluate(blob, {'TEX0': [x, y, 0.0, 1.0]}))[:2]
                except Exception as error:
                    failures.append('wide: evaluator: %s' % error)
                    break
                if got != want:
                    failures.append('wide: p=(%s, %s) got %s want %s' % (x, y, got, want))
                    break

        tests += 1
        plain, why = compile_blob(args.compiler, tmp, 'fits', wide_source(40), unpacked=True)
        forced, why2 = compile_blob(args.compiler, tmp, 'fits_forced', wide_source(40))
        if plain is None or forced is None:
            failures.append('fits refused: ' + (why or why2))
        else:
            if plain == forced:
                failures.append('fits: -O0 and the default level give the same program, the control is inert')
            elif registers(forced) >= registers(plain):
                failures.append('fits: the default level uses %d registers, -O0 %d'
                                % (registers(forced), registers(plain)))
            for label, blob in (('fits', plain), ('fits forced', forced)):
                for x, y in VECTORS:
                    want = wide_expected(40, x, y)
                    got = list(fp_eval.evaluate(blob, {'TEX0': [x, y, 0.0, 1.0]}))[:2]
                    if got != want:
                        failures.append('%s: p=(%s, %s) got %s want %s' % (label, x, y, got, want))
                        break

        # A program neither build can emit is refused at -O4 exactly as at the
        # default level: same exit code, same diagnostics, no container.
        tests += 1
        refused = ('float4 main(float4 p : TEXCOORD0) : COLOR {\n'
                   ' if (p.x > 0) return p; else if (p.y > 0) return p * 2; else discard;\n}\n')
        outcomes = []
        for flags in ([], ['-O0']):
            src, dst = Path(tmp) / 'refused.cg', Path(tmp) / ('refused%d.bin' % len(flags))
            src.write_text(refused)
            run = subprocess.run([args.compiler, '-p', 'sce_fp_rsx'] + flags + ['--emit-container', str(dst), str(src)],
                                 capture_output=True, text=True, timeout=120)
            outcomes.append((run.returncode, dst.exists(), run.stderr))
        if outcomes[0][0] != 1 or outcomes[0][1]:
            failures.append('refused: the default level exited %d, container %s' % outcomes[0][:2])
        elif outcomes[0] != outcomes[1]:
            failures.append('refused: -O0 differs from the default refusal (exit %d against %d)'
                            % (outcomes[1][0], outcomes[0][0]))

        for module, lanes in ((fp_self_copy_check, 2), (fp_lane_move_check, 4)):
            for name, row in module.ROWS.items():
                tests += 1
                source, expected = row[0], row[1]
                blob, why = compile_blob(args.compiler, tmp, 'forced_' + name, source)
                if blob is None:
                    failures.append('forced %s refused: %s' % (name, why))
                    continue
                # The default level keeps another program than -O0's only
                # where it ranks better: fewer registers, or as many and fewer
                # instructions; otherwise it gives the -O0 program itself
                plain, _ = compile_blob(args.compiler, tmp, 'plain_' + name, source, unpacked=True)
                if plain is not None and blob != plain:
                    if registers(blob) > registers(plain):
                        failures.append('forced %s: the default level uses %d registers, -O0 %d'
                                        % (name, registers(blob), registers(plain)))
                    if registers(blob) == registers(plain) and length(blob) > length(plain):
                        failures.append('forced %s: the default level is %d instructions, -O0 %d, '
                                        'with the same registers' % (name, length(blob), length(plain)))
                    if (registers(blob), length(blob)) == (registers(plain), length(plain)):
                        failures.append('forced %s: the default level differs from -O0 with the same counts '
                                        '(%d registers, %d instructions)'
                                        % (name, registers(blob), length(blob)))
                for x, y, s, t in module.VECTORS:
                    want = expected(x, y, s, t)
                    try:
                        got = list(fp_eval.evaluate(blob, {'TEX0': [x, y, 0.0, 1.0],
                                                           'TEX1': [s, t, 0.0, 1.0]},
                                                    texture=fp_lane_move_check.texel))[:lanes]
                    except Exception as error:
                        failures.append('forced %s: evaluator: %s' % (name, error))
                        break
                    if got != want:
                        failures.append('forced %s: p=(%s, %s) q=(%s, %s) got %s want %s'
                                        % (name, x, y, s, t, got, want))
                        break
    for failure in failures:
        print('FAIL:', failure)
    print('fp scalar pack: tests=%d fail=%d' % (tests, len(failures)))
    raise SystemExit(1 if failures else 0)


if __name__ == '__main__':
    main()

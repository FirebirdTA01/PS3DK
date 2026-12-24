#!/usr/bin/env python3
"""Encoded controls for the shared evaluator integration; no compiler needed.

--sweep can point to an older checkout to prove the controls reject its bugs.
These helpers encode instructions, not an alternative execution model.
"""
import argparse
import importlib.util
import math
from pathlib import Path
import struct


def load(path):
    spec = importlib.util.spec_from_file_location('grid_under_test', path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def source(kind, reg=0, swizzle=(0, 1, 2, 3)):
    return kind | reg << 2 | sum(v << (14-2*i) for i, v in enumerate(swizzle))


def instruction(op=1, *, a=None, b=0, c=0, temp=63, output=31,
                mask=15, scalar=0, scalar_temp=63, scalar_mask=0,
                input_index=8, constant=0, control=0):
    if a is None:
        a = source(2)
    return [(7 << 10) | (temp << 15) | ((output != 31 and bool(op)) << 30) | control,
            (op << 22) | (scalar << 27) | (constant << 12) | (input_index << 8) | (a >> 9),
            ((a & 511) << 23) | (b << 6) | (c >> 11),
            ((c & 2047) << 21) | (mask << 13) | (scalar_mask << 17) | (scalar_temp << 7) | (output << 2)]


def container(code, constants=()):
    code = [list(w) for w in code]
    code[-1][3] |= 1
    records_at = 32
    data_at = records_at + 48 * len(constants)
    code_at = data_at + 16 * len(constants)
    records = b''.join(struct.pack('>12I', 1048, 2178, 4102, reg,
                                   0, data_at + 16*i, 0, 0, 0, 0xffffffff, 1, 0)
                       for i, (reg, _) in enumerate(constants))
    data = b''.join(struct.pack('>4f', *value) for _, value in constants)
    binary = b''.join(struct.pack('>4I', *w) for w in code)
    return struct.pack('>8I', 7003, 6, code_at+len(binary), len(constants),
                       records_at, 32, len(binary), code_at) + records + data + binary


def run(sweep):
    passed = failed = 0

    def check(name, test):
        nonlocal passed, failed
        try:
            assert test(), 'wrong value or classification'
            passed += 1
            print('PASS:', name)
        except Exception as exc:
            failed += 1
            print('FAIL:', name, type(exc).__name__, str(exc))

    def vp(blob, values):
        return sweep.eval_prog('vp', blob, {0: values})

    value = [-2.0, .25, 3.0, .5]
    sat = container([instruction(output=0, control=1 << 26)])
    check('VP saturation bit26', lambda: vp(sat, value) == [0, .25, 1, .5])
    check('VP saturation default remains refused',
          lambda: rejects(lambda: sweep.vp_eval.evaluate(sat, {}, inputs={8: value})))
    check('VP saturation preserves NaN',
          lambda: math.isnan(vp(sat, [math.nan, 0, 1, 2])[0]))

    arl = instruction(13, temp=0, mask=4)  # A0.y = floor(input.y)
    relative = instruction(a=source(3), output=0, constant=100, control=1)
    relative[3] |= 2  # indexed constant, address lane y (word0 low bits)
    indexed = container([arl, relative], [(100, [1, 2, 3, 4]), (101, [11, 12, 13, 14])])
    check('VP relative constant bit1 and address lane', lambda: vp(indexed, [0, 1.75, 0, 0]) == [11, 12, 13, 14])

    initial = instruction(output=0)
    cc = instruction(control=(1 << 14) | (1 << 29), mask=15)
    update = instruction(a=source(2, swizzle=(3, 2, 1, 0)), output=0, control=1 << 13)
    update[0] = (update[0] & ~(7 << 10)) | (5 << 10)
    # CC.y for x, CC.x for y, CC.w for z, CC.z for w.
    update[0] |= sum(v << (8-2*i) for i, v in enumerate((1, 0, 3, 2)))
    pred = container([initial, cc, update])
    check('VP predicate swizzle starts at bit2', lambda: vp(pred, [1, 0, 3, 0]) == [1, 3, 3, 1])

    valid = container([instruction(output=0)])
    partial = container([instruction(output=0, mask=8)])
    undefined_read = container([instruction(a=source(1, 5), output=0)])
    check('VP undefined output refused', lambda: rejects(lambda: vp(partial, value)))
    check('VP undefined source refused', lambda: rejects(lambda: vp(undefined_read, value)))

    for dst in (31, 32, 40, 47):
        load_input = instruction(temp=0)
        reciprocal = instruction(0, scalar=2, c=source(1, 0, (0, 0, 0, 0)),
                                 scalar_temp=dst, scalar_mask=15, mask=0)
        result = container([load_input, reciprocal, instruction(a=source(1, dst), output=0)])
        check(f'VP scalar temp{dst}', lambda result=result: vp(result, [2, 3, 4, 5]) == [.5]*4)

    # Independent FP encoding fixtures reuse the shared test's container writer.
    fp = sweep.fp_eval
    full_fp = fp._container(fp._ins(fp.MOV, 0, 15, [fp._src(fp.INPUT)], sel=4, end=1))
    partial_fp = fp._container(fp._ins(fp.MOV, 0, 1, [fp._src(fp.INPUT)], sel=4, end=1))
    missing_fp = fp._container(fp._ins(fp.MOV, 0, 15, [fp._src(fp.TEMP, 5)], end=1))
    check('FP undefined output refused', lambda: rejects(lambda: sweep.eval_prog('fp', partial_fp, {0: value})))
    check('FP undefined source refused', lambda: rejects(lambda: sweep.eval_prog('fp', missing_fp, {0: value})))
    pred_fp = fp._ins(fp.MOV, 0, 15, [fp._src(fp.INPUT)], sel=4, end=1)
    pred_fp[1] = (pred_fp[1] & ~(7 << 18)) | (2 << 18)
    check('FP newly undefined predicate is fatal',
          lambda: sweep.compare_values('fp', full_fp, fp._container(pred_fp),
                                       'abs', [('float', 4)])[0] == 'UNDEFINED_VALUE')
    kill_fp = [0x12 << 24, 2 << 18, 0, 0]
    check('FP undefined KIL condition has its own error',
          lambda: undefined_error(fp, lambda: fp.evaluate(
              fp._container(kill_fp), {'TEX0': value}, scalar_kill=True)))
    loop_fp = [3 << 24, 7 << 18, (1 << 31) | (1 << 19) | (1 << 2), 8]
    break_fp = [0, 2 << 18, 1 << 31, 0]
    check('FP undefined BRK condition has its own error',
          lambda: undefined_error(fp, lambda: fp.evaluate(
              fp._container(loop_fp + break_fp + fp._ins(
                  fp.MOV, 0, 15, [fp._src(fp.INPUT)], sel=4, end=1)), {'TEX0': value})))
    for stage, good, bad in [('vp', valid, partial), ('fp', full_fp, partial_fp)]:
        check(stage+' both undefined are UNEVAL',
              lambda stage=stage, bad=bad: sweep.compare_values(stage, bad, bad, 'abs', [('float', 4)])[0] == 'UNEVAL')
        check(stage+' newly undefined is fatal',
              lambda stage=stage, good=good, bad=bad: sweep.compare_values(stage, good, bad, 'abs', [('float', 4)])[0] == 'UNDEFINED_VALUE')
        check(stage+' old undefined is not a new failure',
              lambda stage=stage, good=good, bad=bad: sweep.compare_values(stage, bad, good, 'abs', [('float', 4)])[0] == 'UNEVAL')
    unknown = container([instruction(25, output=0)])
    check('unsupported opcode has UNEVAL reason',
          lambda: sweep.compare_values('vp', valid, unknown, 'abs', [('float', 4)])[0] == 'UNEVAL'
          and 'reason' in sweep.compare_values('vp', valid, unknown, 'abs', [('float', 4)])[1]['new'])
    print(f'evaluator controls: {passed} pass, {failed} fail')
    return failed == 0


def rejects(call):
    try:
        call()
    except Exception:
        return True
    return False


def undefined_error(fp, call):
    try:
        call()
    except fp.UndefinedValue:
        return True
    return False


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--sweep', type=Path, default=Path(__file__).with_name('sweep.py'))
    args = ap.parse_args()
    raise SystemExit(0 if run(load(args.sweep)) else 1)

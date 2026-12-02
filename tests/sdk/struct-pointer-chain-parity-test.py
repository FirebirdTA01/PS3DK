#!/usr/bin/env python3
"""Pointer elements keep their width across the PPU data models.

A record member declared `T ** ATTRIBUTE_PRXPTR` is a 32-bit pointer to an
array of NATIVE pointers: the attribute narrows only the outer level, so under
LP64 the array elements are 8 bytes while a system module writes 4-byte ones.
The record's size and offsets are unchanged, so struct-layout-model-parity
cannot see it; two such members shipped (NP Matching2 update info and
CellPngPCAL.parameter, both fixed with a PRX-pointer element typedef).

This check compiles every SDK header alone in ILP32 and LP64 and, for every
member of every record DECLARED IN AN SDK HEADER (by the record's DWARF
declaring file, so attributed and anonymous typedefs count and C-library
records do not), compares the widths of the pointer levels below the first,
looking through qualifiers (const, volatile, restrict, _Atomic) and arrays
(the first level is a member offset, which model-parity covers).

It fails on:
  - a member whose deeper pointer widths differ, unless its record is listed
    with a reason in struct-pointer-chain-parity-allow.txt (records the
    process builds itself) or struct-layout-model-parity-allow.txt;
  - a header that does not compile in both models, unless listed with a
    reason in struct-pointer-chain-parity-unsupported.txt;
  - a readelf failure, or a record or member present in only one model;
  - a stale entry in either of this check's own files (an unsupported
    header that compiles or is not an SDK header at all).

usage: struct-pointer-chain-parity-test.py [--ps3dev DIR] [--include DIR]
                                           [--jobs N] [--selftest]
Skips (exit 0) without PS3DEV.  --selftest runs fixtures: the planted
`char **` in CellPngPCAL.parameter; an attributed anonymous typedef, a
restrict pointer pair, a pointer to an array of pointers and an array of
pointers to plain pointers (with clean controls); an unlisted header that
does not compile, and unsupported entries that compile or do not exist.
"""
import argparse
import fnmatch
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


slt = load('struct_layout_test', HERE / 'struct-layout-test.py')
parity = load('struct_layout_model_parity_test', HERE / 'struct-layout-model-parity-test.py')
PARITY_ALLOW = HERE / 'struct-layout-model-parity-allow.txt'
OWN_ALLOW = HERE / 'struct-pointer-chain-parity-allow.txt'
UNSUPPORTED = HERE / 'struct-pointer-chain-parity-unsupported.txt'
QUALIFIERS = ('DW_TAG_typedef', 'DW_TAG_const_type', 'DW_TAG_volatile_type',
              'DW_TAG_restrict_type', 'DW_TAG_atomic_type')
FILE_ROW = re.compile(r'^\s*(\d+)\s+(\d+)\s+\S+\s+\S+\s+(.+?)\s*$')
DIR_ROW = re.compile(r'^\s*(\d+)\s+(.+?)\s*$')


class MeasureError(Exception):
    pass


def strip(dies, t):
    hops = 0
    while t is not None and t['tag'] in QUALIFIERS:
        hops += 1
        if hops > 32:
            raise MeasureError('type chain does not end')
        t = dies.get(slt.ref_of(t['a'].get('DW_AT_type')))
    return t


def deeper_widths(dies, t):
    """Widths of the pointer levels below the first; arrays are looked
    through to their element type, also an array member's own (an array of
    pointers is a member whose ELEMENTS are the first level).  () when the
    member is not a pointer or an array of pointers."""
    t = strip(dies, t)
    hops = 0
    while t is not None and t['tag'] == 'DW_TAG_array_type':
        hops += 1
        if hops > 32:
            raise MeasureError('array chain does not end')
        t = strip(dies, dies.get(slt.ref_of(t['a'].get('DW_AT_type'))))
    if t is None or t['tag'] != 'DW_TAG_pointer_type':
        return ()
    out, hops = [], 0
    t = strip(dies, dies.get(slt.ref_of(t['a'].get('DW_AT_type'))))
    while t is not None and t['tag'] in ('DW_TAG_pointer_type', 'DW_TAG_array_type'):
        hops += 1
        if hops > 32:
            raise MeasureError('pointer chain does not end')
        if t['tag'] == 'DW_TAG_pointer_type':
            if 'DW_AT_byte_size' not in t['a']:
                raise MeasureError('pointer type without a byte size')
            out.append(slt.count(t['a']['DW_AT_byte_size'], 'pointer size'))
        t = strip(dies, dies.get(slt.ref_of(t['a'].get('DW_AT_type'))))
    return tuple(out)


def member_chains(dies, agg, prefix=''):
    res, anon = {}, 0
    for k in agg['kids']:
        if k['tag'] != 'DW_TAG_member':
            continue
        name = k['a'].get('DW_AT_name')
        t = dies.get(slt.ref_of(k['a'].get('DW_AT_type')))
        st = strip(dies, t)
        if name is None and st is not None and st['tag'] in ('DW_TAG_structure_type',
                                                             'DW_TAG_union_type'):
            anon += 1
            res.update(member_chains(dies, st, prefix + '<anon%d>.' % anon))
            continue
        res[prefix + (name or '<anon>')] = deeper_widths(dies, t)
    return res


def file_table(line_text):
    """{file index: path} from readelf --debug-dump=line."""
    dirs, files, section = {}, {}, None
    for ln in line_text.splitlines():
        if 'The Directory Table' in ln:
            section = 'dir'
            continue
        if 'The File Name Table' in ln:
            section = 'file'
            continue
        if section == 'dir':
            m = DIR_ROW.match(ln)
            if m:
                dirs[int(m.group(1))] = m.group(2)
            elif ln.strip():
                section = None
        elif section == 'file':
            m = FILE_ROW.match(ln)
            if m:
                files[int(m.group(1))] = (int(m.group(2)), m.group(3))
            elif ln.strip() and not ln.strip().startswith('Entry'):
                section = None
    return {i: os.path.join(dirs.get(d, ''), n) for i, (d, n) in files.items()}


def owned(path, roots):
    p = os.path.normcase(os.path.abspath(path))
    return any(p.startswith(os.path.normcase(os.path.abspath(r)) + os.sep) for r in roots)


def records(dies, order, files, roots):
    """{record name: {member: deeper widths}} for every record declared in
    a file under ROOTS (a struct/union tag by its own declaring file, a
    typedef name by the typedef's)."""
    out = {}
    for d in order:
        if d['tag'] in ('DW_TAG_structure_type', 'DW_TAG_union_type'):
            if 'DW_AT_name' not in d['a'] or 'DW_AT_byte_size' not in d['a']:
                continue
            name, agg = d['a']['DW_AT_name'], d
        elif d['tag'] == 'DW_TAG_typedef' and 'DW_AT_name' in d['a']:
            agg = strip(dies, d)
            if agg is None or agg['tag'] not in ('DW_TAG_structure_type', 'DW_TAG_union_type') \
                    or 'DW_AT_byte_size' not in agg['a']:
                continue
            name = d['a']['DW_AT_name']
        else:
            continue
        f = d['a'].get('DW_AT_decl_file')
        if f is None:
            continue
        path = files.get(slt.count(f, 'decl_file'))
        if path is None:
            raise MeasureError('%s: declaring file %s not in the line table' % (name, f))
        if owned(path, roots) and name not in out:
            out[name] = member_chains(dies, agg)
    return out


def probe(cc, readelf, incs, roots, work, abi, header):
    """('ok', records) or (failure kind, detail)."""
    stem = os.path.join(work, abi + '_' + re.sub(r'[^A-Za-z0-9]', '_', header))
    src, obj = stem + '.c', stem + '.o'
    with open(src, 'w', newline='\n') as f:
        f.write('#include <%s>\n' % header)
    abiargs = ['-mlp64'] if abi == 'lp64' else []
    for lang, pre in (('c', []), ('c++', []), ('c', slt.PPU_PRELUDE), ('c++', slt.PPU_PRELUDE)):
        r = subprocess.run([cc, '-c', '-g', '-fno-eliminate-unused-debug-types', '-w']
                           + abiargs + incs + pre + ['-x', lang, src, '-o', obj],
                           capture_output=True)
        if r.returncode == 0:
            break
    else:
        return 'compile-fail', ''
    info = subprocess.run([readelf, '--debug-dump=info', obj], capture_output=True,
                          text=True, errors='replace')
    line = subprocess.run([readelf, '--debug-dump=line', obj], capture_output=True,
                          text=True, errors='replace')
    if info.returncode != 0 or line.returncode != 0:
        return 'readelf-fail', 'exit %d/%d' % (info.returncode, line.returncode)
    try:
        dies, order = slt.parse_dwarf(info.stdout)
        # A header of macros only has no line table; records() fails on any
        # record whose declaring file the table does not resolve.
        files = file_table(line.stdout)
        return 'ok', records(dies, order, files, roots)
    except (MeasureError, slt.Unmeasurable) as exc:
        return 'measure-fail', str(exc)


def scan(cc, readelf, include_dirs, headers, jobs):
    incs = ['-I' + str(d) for d in include_dirs]
    work = tempfile.mkdtemp(prefix='ptr-chain-')
    try:
        todo = [(abi, h) for h in headers for abi in ('ilp32', 'lp64')]
        with ThreadPoolExecutor(jobs) as ex:
            res = list(ex.map(lambda j: probe(cc, readelf, incs, include_dirs, work, *j), todo))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return dict(zip(todo, res))


def read_list(path):
    return parity.parse_allow(path.read_text(encoding='utf-8'))


def evaluate(results, headers, unsupported, own_allow, parity_allow):
    """(failures, stats) for one scan."""
    failures = []
    unsup = {h for h, _ in unsupported}
    used_allow, compiled, diffs, allowed = set(), 0, 0, set()
    for h in headers:
        a, b = results[('ilp32', h)], results[('lp64', h)]
        if a[0] == 'compile-fail' and b[0] == 'compile-fail' and h in unsup:
            continue
        if h in unsup:
            failures.append('stale unsupported entry: %s compiles (%s/%s)' % (h, a[0], b[0]))
            continue
        if a[0] != 'ok' or b[0] != 'ok':
            failures.append('%s: not measured (ilp32 %s %s, lp64 %s %s)' % (h, a[0], a[1], b[0], b[1]))
            continue
        compiled += 1
        ra, rb = a[1], b[1]
        for rec in sorted(set(ra) ^ set(rb)):
            failures.append('%s: record %s present in only one model' % (h, rec))
        for rec in sorted(set(ra) & set(rb)):
            for m in sorted(set(ra[rec]) ^ set(rb[rec])):
                failures.append('%s: %s.%s present in only one model' % (h, rec, m))
            for m in sorted(set(ra[rec]) & set(rb[rec])):
                if ra[rec][m] == rb[rec][m]:
                    continue
                diffs += 1
                own = [g for g, _ in own_allow if fnmatch.fnmatchcase(rec, g)]
                if own or any(fnmatch.fnmatchcase(rec, g) or fnmatch.fnmatchcase('struct ' + rec, g)
                              for g, _ in parity_allow):
                    used_allow.update(own)
                    allowed.add(rec)
                    continue
                failures.append('%s: %s.%s pointer elements ilp32 %s, lp64 %s'
                                % (h, rec, m, ra[rec][m], rb[rec][m]))
    for h in sorted(unsup - set(headers)):
        failures.append('stale unsupported entry: %s is not an SDK header' % h)
    for g, _ in own_allow:
        if g not in used_allow:
            failures.append('stale allow entry: %s matches no differing record' % g)
    return failures, {'headers': len(headers), 'measured': compiled,
                      'unsupported': len(unsup & set(headers)), 'diffs': diffs,
                      'allowed': sorted(allowed)}


FIXTURE = r'''#include <ppu-types.h>
typedef struct { char **p ATTRIBUTE_PRXPTR; } __attribute__((aligned(4))) FixtureAttributed;
struct FixtureRestrict { char **restrict q ATTRIBUTE_PRXPTR; };
struct FixtureArray { char *(*r)[2] ATTRIBUTE_PRXPTR; };
struct FixtureClean { uint32_t n; };
typedef char **FixtureOuter ATTRIBUTE_PRXPTR;
struct FixturePointerArray { FixtureOuter p[2]; };
typedef char *FixtureInner ATTRIBUTE_PRXPTR;
typedef FixtureInner *FixtureNarrowOuter ATTRIBUTE_PRXPTR;
struct FixtureCleanArray { FixtureNarrowOuter p[2]; };
'''


def selftest(cc, readelf, inc):
    ok = True
    with tempfile.TemporaryDirectory(prefix='ptr-chain-st-') as d:
        # 1. A planted char ** in CellPngPCAL.parameter.
        hdr = 'cell/codec/pngcom.h'
        text = (inc / hdr).read_text(encoding='utf-8')
        old = '__ps3dk_png_pcal_parameter *parameter ATTRIBUTE_PRXPTR;'
        if text.count(old) != 1:
            print('struct-pointer-chain-parity: FAIL selftest cannot plant char ** in %s' % hdr)
            return False
        ov = Path(d) / 'ov'
        (ov / hdr).parent.mkdir(parents=True)
        (ov / hdr).write_text(text.replace(old, 'char **parameter ATTRIBUTE_PRXPTR;'), encoding='utf-8')
        res = scan(cc, readelf, [ov, inc], [hdr], 1)
        fails, _ = evaluate(res, [hdr], [], [], [])
        want = '%s: CellPngPCAL.parameter pointer elements ilp32 (4,), lp64 (8,)' % hdr
        ok &= report('planted char ** in CellPngPCAL.parameter', want in fails, fails)
        # 2. Declaration forms: attributed anonymous typedef, restrict pair,
        #    pointer to an array of pointers; a clean record stays clean.
        fx = Path(d) / 'fx'
        (fx / 'fixture').mkdir(parents=True)
        (fx / 'fixture/forms.h').write_text(FIXTURE, encoding='utf-8')
        res = scan(cc, readelf, [fx, inc], ['fixture/forms.h'], 1)
        fails, _ = evaluate(res, ['fixture/forms.h'], [], [], [])
        for rec, m in (('FixtureAttributed', 'p'), ('FixtureRestrict', 'q'), ('FixtureArray', 'r'),
                       ('FixturePointerArray', 'p')):
            want = 'fixture/forms.h: %s.%s pointer elements ilp32 (4,), lp64 (8,)' % (rec, m)
            ok &= report('%s.%s reported' % (rec, m), want in fails, fails)
        ok &= report('FixtureClean not reported', not any('FixtureClean.' in f for f in fails), fails)
        ok &= report('FixtureCleanArray not reported',
                     not any('FixtureCleanArray' in f for f in fails), fails)
        # 3. A header that does not compile and is not listed fails; listed,
        #    it is skipped; listed but compiling, it is stale.
        (fx / 'fixture/broken.h').write_text('#error not a standalone header\n', encoding='utf-8')
        hs = ['fixture/broken.h', 'fixture/forms.h']
        res = scan(cc, readelf, [fx, inc], hs, 1)
        fails, _ = evaluate(res, hs, [], [], [])
        ok &= report('unlisted uncompilable header fails',
                     any(f.startswith('fixture/broken.h: not measured') for f in fails), fails)
        fails, _ = evaluate(res, hs, [('fixture/broken.h', 'x'), ('fixture/forms.h', 'x')], [], [])
        ok &= report('listed uncompilable header skipped',
                     not any(f.startswith('fixture/broken.h') for f in fails), fails)
        ok &= report('listed compiling header is stale',
                     any('stale unsupported entry: fixture/forms.h' in f for f in fails), fails)
        fails, _ = evaluate(res, hs, [('fixture/deleted.h', 'x')], [], [])
        ok &= report('listed header that does not exist is stale',
                     any('stale unsupported entry: fixture/deleted.h is not an SDK header' in f
                         for f in fails), fails)
    return ok


def report(label, cond, detail):
    print('struct-pointer-chain-parity: %s selftest: %s' % ('PASS' if cond else 'FAIL', label))
    if not cond:
        for f in detail[:6]:
            print('    ' + f)
    return cond


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--ps3dev', default=os.environ.get('PS3DEV'))
    ap.add_argument('--include', default=str(ROOT / 'sdk/include'))
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--selftest', action='store_true')
    args = ap.parse_args()
    if not args.ps3dev:
        print('struct-pointer-chain-parity: SKIP (set PS3DEV or --ps3dev)')
        return 0
    bindir = Path(args.ps3dev) / 'ppu/bin'
    cc = slt.tool(bindir, 'powerpc64-ps3-elf-gcc')
    readelf = slt.tool(bindir, 'powerpc64-ps3-elf-readelf')
    inc = Path(args.include).resolve()
    if args.selftest:
        return 0 if selftest(cc, readelf, inc) else 1

    headers = sorted(p.relative_to(inc).as_posix() for p in inc.rglob('*.h'))
    results = scan(cc, readelf, [inc], headers, args.jobs)
    failures, st = evaluate(results, headers, read_list(UNSUPPORTED), read_list(OWN_ALLOW),
                            read_list(PARITY_ALLOW))
    for f in failures:
        print('struct-pointer-chain-parity: FAIL ' + f)
    print('struct-pointer-chain-parity: %d headers: %d measured in both models, %d listed '
          'unsupported; %d member(s) differ, in allowed record(s) %s'
          % (st['headers'], st['measured'], st['unsupported'], st['diffs'], st['allowed']))
    if failures:
        return 1
    print('struct-pointer-chain-parity: PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())

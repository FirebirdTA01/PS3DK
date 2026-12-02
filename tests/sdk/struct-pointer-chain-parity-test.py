#!/usr/bin/env python3
"""Pointer elements keep their width across the PPU data models.

A record member declared `T ** ATTRIBUTE_PRXPTR` is a 32-bit pointer to an
array of NATIVE pointers: the attribute narrows only the outer level, so under
LP64 the array elements are 8 bytes while a system module writes 4-byte ones.
The record's size and offsets are unchanged, so struct-layout-model-parity
cannot see it; two such members shipped (NP Matching2 update info and
CellPngPCAL.parameter, both fixed with a PRX-pointer element typedef).

This check compiles every SDK header alone in ILP32 and LP64, and for every
member of every record the SDK headers define, compares the widths of the
pointer levels below the first (the first level is a member offset, which the
model-parity check covers).  A member whose deeper widths differ fails, unless
its record is listed in struct-pointer-chain-parity-allow.txt (records the
process builds itself, whose pointers are native) or in
struct-layout-model-parity-allow.txt (records already known to differ between
the models).  An entry of the former that matches nothing that differs is
stale and fails the check.

usage: struct-pointer-chain-parity-test.py [--ps3dev DIR] [--include DIR]
                                           [--jobs N] [--selftest]
Skips (exit 0) without PS3DEV.  --selftest plants `char **` back into
CellPngPCAL.parameter in a copied header and requires the check to report it.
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
ALLOW = HERE / 'struct-layout-model-parity-allow.txt'
OWN_ALLOW = HERE / 'struct-pointer-chain-parity-allow.txt'
RECORD_DEF = r'(?:\b(?:struct|union)\s+{0}\s*\{{|\}}\s*{0}\s*;)'


def strip(dies, t):
    hops = 0
    while t is not None and t['tag'] in ('DW_TAG_typedef', 'DW_TAG_const_type',
                                         'DW_TAG_volatile_type') and hops < 16:
        t = dies.get(slt.ref_of(t['a'].get('DW_AT_type')))
        hops += 1
    return t


def deeper_widths(dies, t):
    """Byte widths of the pointer levels below the first, or () if none."""
    t = strip(dies, t)
    if t is None or t['tag'] != 'DW_TAG_pointer_type':
        return ()
    out = []
    t = strip(dies, dies.get(slt.ref_of(t['a'].get('DW_AT_type'))))
    while t is not None and t['tag'] == 'DW_TAG_pointer_type':
        out.append(slt.count(t['a'].get('DW_AT_byte_size'), 'pointer size'))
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


def records(dies, order):
    """{record name: {member: deeper widths}} for every named record."""
    out = {}
    for d in order:
        if d['tag'] in ('DW_TAG_structure_type', 'DW_TAG_union_type'):
            if 'DW_AT_name' not in d['a'] or 'DW_AT_byte_size' not in d['a']:
                continue
            out.setdefault(d['a']['DW_AT_name'], member_chains(dies, d))
        elif d['tag'] == 'DW_TAG_typedef' and 'DW_AT_name' in d['a']:
            agg = strip(dies, d)
            if agg is None or agg['tag'] not in ('DW_TAG_structure_type', 'DW_TAG_union_type') \
                    or 'DW_AT_byte_size' not in agg['a']:
                continue
            out.setdefault(d['a']['DW_AT_name'], member_chains(dies, agg))
    return out


def probe(cc, readelf, incs, work, abi, header):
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
        return None
    text = subprocess.run([readelf, '--debug-dump=info', obj], capture_output=True,
                          text=True, errors='replace').stdout
    dies, order = slt.parse_dwarf(text)
    return records(dies, order)


def scan(cc, readelf, include_dirs, headers, jobs, sdk_text):
    """[(header, record, member, ilp32 widths, lp64 widths)] for SDK records."""
    incs = ['-I' + str(d) for d in include_dirs]
    work = tempfile.mkdtemp(prefix='ptr-chain-')
    try:
        todo = [(abi, h) for h in headers for abi in ('ilp32', 'lp64')]
        with ThreadPoolExecutor(jobs) as ex:
            got = dict(zip(todo, ex.map(lambda j: probe(cc, readelf, incs, work, *j), todo)))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    defined = {}
    diffs, compiled = [], 0
    for h in headers:
        a, b = got[('ilp32', h)], got[('lp64', h)]
        if a is None or b is None:
            continue
        compiled += 1
        for rec in sorted(set(a) & set(b)):
            if rec not in defined:
                defined[rec] = bool(re.search(RECORD_DEF.format(re.escape(rec)), sdk_text))
            if not defined[rec]:
                continue          # a C-library record, not one the SDK defines
            for m in sorted(set(a[rec]) & set(b[rec])):
                if a[rec][m] != b[rec][m]:
                    diffs.append((h, rec, m, a[rec][m], b[rec][m]))
    return diffs, compiled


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
    inc = Path(args.include)
    allow = parity.parse_allow(ALLOW.read_text(encoding='utf-8'))
    own_allow = parity.parse_allow(OWN_ALLOW.read_text(encoding='utf-8'))
    sdk_text = '\n'.join(p.read_text(encoding='utf-8', errors='replace')
                         for p in sorted(inc.rglob('*.h')))

    if args.selftest:
        hdr = 'cell/codec/pngcom.h'
        with tempfile.TemporaryDirectory(prefix='ptr-chain-ov-') as ov:
            text = (inc / hdr).read_text(encoding='utf-8')
            old = '__ps3dk_png_pcal_parameter *parameter ATTRIBUTE_PRXPTR;'
            if text.count(old) != 1:
                print('struct-pointer-chain-parity: FAIL selftest cannot plant char ** in %s' % hdr)
                return 1
            out = Path(ov) / hdr
            out.parent.mkdir(parents=True)
            out.write_text(text.replace(old, 'char **parameter ATTRIBUTE_PRXPTR;'), encoding='utf-8')
            diffs, _ = scan(cc, readelf, [ov, inc], [hdr], 1, sdk_text)
        hit = [d for d in diffs if d[1] == 'CellPngPCAL' and d[2] == 'parameter'
               and d[3] == (4,) and d[4] == (8,)]
        if hit:
            print('struct-pointer-chain-parity: PASS selftest: planted char ** in '
                  'CellPngPCAL.parameter is reported (ilp32 (4,), lp64 (8,))')
            return 0
        print('struct-pointer-chain-parity: FAIL selftest: planted char ** not reported: %s' % diffs)
        return 1

    headers = sorted(p.relative_to(inc).as_posix() for p in inc.rglob('*.h'))
    diffs, compiled = scan(cc, readelf, [inc], headers, args.jobs, sdk_text)
    failures, allowed, used = [], set(), set()
    for h, rec, m, a, b in diffs:
        own = [g for g, _ in own_allow if fnmatch.fnmatchcase(rec, g)]
        if own or any(fnmatch.fnmatchcase(rec, g) or fnmatch.fnmatchcase('struct ' + rec, g)
                      for g, _ in allow):
            allowed.add(rec)
            used.update(own)
            continue
        failures.append('%s: %s.%s pointer elements ilp32 %s, lp64 %s' % (h, rec, m, a, b))
    for g, _ in own_allow:
        if g not in used:
            failures.append('stale entry in %s: %s matches no differing record'
                            % (OWN_ALLOW.name, g))
    for f in sorted(set(failures)):
        print('struct-pointer-chain-parity: FAIL ' + f)
    print('struct-pointer-chain-parity: %d/%d headers compiled in both models; '
          '%d member(s) differ, %d in allowed record(s) %s'
          % (compiled, len(headers), len(diffs), len(diffs) - len(failures),
             sorted(allowed) or ''))
    if compiled < len(headers) // 2:
        print('struct-pointer-chain-parity: FAIL only %d of %d headers compiled' % (compiled, len(headers)))
        return 1
    if failures:
        return 1
    print('struct-pointer-chain-parity: PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())

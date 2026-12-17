#!/usr/bin/env python3
"""A program or module imports only the functions that it calls.

Links a small program and a small module against the installed stub archives,
in both ABIs, and reads the import records: for each library the number of
functions, their NIDs, and that NID i and slot i belong to the same function.

Usage: import-only-called-test.py --ps3dev DIR [--prx-gen FILE]
"""
import argparse, os, struct, subprocess, sys, tempfile
from pathlib import Path

CALLS = '''
#include <cell/cell_fs.h>
#include <sysutil/sysutil_common.h>
static int calls(void)
{
    int fd;
    cellFsClose(3);
    cellSysutilCheckCallback();
    return cellFsOpen("/x", 0, &fd, 0, 0);
}
'''
PROGRAM = CALLS + 'int main(void) { return calls(); }\n'
MODULE = '#include <sys/prx.h>\n' + CALLS + '''
SYS_MODULE_INFO(small, 0, 1, 0);
SYS_MODULE_START(start);
int start(unsigned n, void *p) { (void)n; (void)p; return calls() ? SYS_PRX_RESIDENT : SYS_PRX_NO_RESIDENT; }
'''
# Only a variable of a library that has functions too: the record keeps all variables and one function, because the
# tools tell the function tables of the libraries apart by their addresses.
VARIABLE = '''
extern unsigned gCellSync2NotifierPpuThread_vslot;
int main(void) { return gCellSync2NotifierPpuThread_vslot == 0; }
'''
WANT = {'sys_fs': ['cellFsClose', 'cellFsOpen'], 'cellSysutil': ['cellSysutilCheckCallback']}


def imports(path, variables=None):
    """{library: [function names]}, and in variables {library: number of variables}; the names come from the symbols NAME_fnid and NAME_stub."""
    d = path.read_bytes()
    shoff, = struct.unpack('>Q', d[40:48])
    count, names = struct.unpack('>HH', d[60:64])
    heads = [struct.unpack('>IIQQQQIIQQ', d[shoff + 64 * i:shoff + 64 * i + 64]) for i in range(count)]
    text = lambda o: d[o:d.index(b'\0', o)].decode()
    section = {text(heads[names][4] + h[0]): h for h in heads}

    def at(address, size):
        for h in heads:
            if h[1] != 8 and h[2] & 2 and h[3] <= address < h[3] + h[5]:
                return d[h[4] + address - h[3]:h[4] + address - h[3] + size]
        raise ValueError(f'{address:#x} is in no section')

    symbols = {}
    table = section['.symtab']
    for o in range(table[4], table[4] + table[5], 24):
        name, _, _, _, value, _ = struct.unpack('>IBBHQQ', d[o:o + 24])
        symbols.setdefault(value, set()).add(text(heads[table[6]][4] + name))
    result = {}
    stub = section['.lib.stub']
    for o in range(stub[4], stub[4] + stub[5], 44):
        functions, others = struct.unpack('>HH', d[o + 6:o + 10])
        name, nids, slots = struct.unpack('>III', d[o + 16:o + 28])
        library = b''
        while at(name, 1) != b'\0':
            library += at(name, 1)
            name += 1
        library = library.decode()
        if library in result:
            raise ValueError(f'two records of {library}')
        result[library] = found = []
        if variables is not None:
            variables[library] = others
        for i in range(functions):
            nid = {s[:-5] for s in symbols.get(nids + 4 * i, ()) if s.endswith('_fnid')}
            slot = {s[:-5] for s in symbols.get(slots + 4 * i, ()) if s.endswith('_stub')}
            if not nid & slot:
                raise ValueError(f'{library}: NID {i} is {nid}, slot {i} is {slot}')
            found.append(sorted(nid & slot)[0])
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--ps3dev', default=os.environ.get('PS3DEV'))
    p.add_argument('--prx-gen', type=Path, help='prx-gen, when it is not in DIR/bin')
    a = p.parse_args()
    gcc = Path(a.ps3dev or '/nonexistent') / 'ppu/bin/powerpc64-ps3-elf-gcc'
    if not gcc.exists():
        print('import-only-called-test: SKIP, no PPU compiler (set PS3DEV)')
        return 0
    ps3dk = Path(os.environ.get('PS3DK') or Path(a.ps3dev) / 'ps3dk')
    path = [f'{a.ps3dev}/bin', os.environ['PATH']]
    if a.prx_gen:
        path.insert(0, str(a.prx_gen.resolve().parent))
    env = dict(os.environ, PS3DEV=a.ps3dev, PS3DK=str(ps3dk), PATH=os.pathsep.join(path))
    failed = 0

    def row(name, ok, detail=''):
        nonlocal failed
        print(f'import-only-called: {"ok  " if ok else "FAIL"} {name}' + (f' ({detail})' if not ok else ''))
        failed += not ok

    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        (t / 'program.c').write_text(PROGRAM)
        (t / 'module.c').write_text(MODULE)
        (t / 'variable.c').write_text(VARIABLE)
        for abi, flag, sub in (('ilp32', [], ''), ('lp64', ['-mlp64'], 'lp64')):
            libs = [f'-L{ps3dk / "ppu/lib" / sub}', '-lfs_stub', '-lsysutil_stub', '-lsync2_stub']

            def build(name, source, *more):
                out = t / f'{name}-{abi}'
                subprocess.run([gcc, *flag, '-O2', t / source, '-o', out, *more, *libs], env=env, check=True)
                return out

            program = build('program', 'program.c', '-Wl,--gc-sections')
            subprocess.run([Path(a.ps3dev) / 'bin/sprxlinker', program], env=env, check=True, stdout=subprocess.DEVNULL)
            module = build('module', 'module.c', '-mprx')
            everything = build('everything', 'module.c', '-mprx', '-Wl,--no-gc-sections')
            for name, path in (('program', program), ('module', module)):
                try:
                    found = imports(path)
                except ValueError as e:
                    row(f'{abi} {name}', False, str(e))
                    continue
                got = {k: sorted(found.get(k, [])) for k in WANT}
                row(f'{abi} {name}: the functions that it calls and no other', got == WANT, str(got))
                if name == 'module':
                    row(f'{abi} module: no other library', set(found) == set(WANT), str(sorted(found)))
            counts = {}
            for name, more in (('variable', '-Wl,--gc-sections'), ('variable-all', '-Wl,--no-gc-sections')):
                out = build(name, 'variable.c', more)
                subprocess.run([Path(a.ps3dev) / 'bin/sprxlinker', out], env=env, check=True, stdout=subprocess.DEVNULL)
                number = {}
                counts[name] = len(imports(out, number).get('cellSync2', [])), number.get('cellSync2', 0)
            row(f'{abi} program with only a variable: one function, every variable',
                counts['variable'][0] == 1 and counts['variable-all'][0] > 1
                and counts['variable'][1] == counts['variable-all'][1] > 1, str(counts))
            found = imports(everything)
            row(f'{abi} module with --no-gc-sections: every function',
                all(len(found[k]) > 40 for k in WANT), str({k: len(v) for k, v in found.items()}))
    print('import-only-called-test: ' + ('FAIL' if failed else 'PASS'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())

"""Every GCM function (rsx*, gcm*, cellGcm*, _cellGcm*) declared at file scope
in a preprocessed translation unit, for gcm-spu-test.sh T4 (each must link
against libgcm_spu.a on the SPU).

Bodies are dropped first, so inline definitions count once as their
declaration.  A declaration is matched only right after ';', '{' or '}'
through a lookbehind: a consuming anchor would eat the ';' that ends one
declaration and so skip the next one (back-to-back declarations), which once
halved this list.

usage: gcm-spu-decls.py PREPROCESSED OUT_C   writes the address-of TU, prints the count
       gcm-spu-decls.py --self-test           the adjacent-declaration control
"""
import re
import sys

NL = chr(10)
DECL = re.compile(r'(?<=[;{}])\s*(?:extern\s+)?[A-Za-z_][\w\s\*]*?\b([A-Za-z_]\w*)\s*'
                  r'\(((?:[^;()]|\([^()]*\))*)\)\s*(?:__asm__\("[^"]*"\)\s*)?'
                  r'(?:__attribute__\(\(.*?\)\)\s*)?;')
GCM = re.compile(r'^(rsx|gcm|cellGcm|_cellGcm)')


def names(text):
    text = re.sub(r'^#.*$', '', text, flags=re.M)
    flat = ' '.join(text.split())
    out, depth = [], 0
    for ch in flat:
        if ch == '{':
            # a definition collapses to its prototype: 'f(...) { ... }' -> 'f(...) ;'
            depth += 1
            continue
        if ch == '}':
            depth -= 1
            if depth == 0:
                out.append(';')
            continue
        if depth == 0:
            out.append(ch)
    top = ';' + ''.join(out)
    return sorted({m.group(1) for m in DECL.finditer(top) if GCM.match(m.group(1))})


def self_test():
    fixture = (
        'void rsxA(int a);void rsxB(int b);void rsxC(int c);\n'
        '# 12 "x.h"\n'
        'extern void gcmD(void);\n'
        'int cellGcmE(int x); int cellGcmF(int y);\n'
        'static inline void cellGcmG(int z) { if (z) { z = 0; } }void rsxH(void);\n'
        'typedef struct { int v; } S; S *gcmI(S *s);\n'
        'void notGcm(void);\n')
    want = ['cellGcmE', 'cellGcmF', 'cellGcmG', 'gcmD', 'gcmI', 'rsxA', 'rsxB', 'rsxC', 'rsxH']
    got = names(fixture)
    if got != want:
        print('FAIL adjacent-declaration control: got %s, want %s' % (got, want))
        return 1
    print('ok adjacent-declaration control: %d of %d declarations found' % (len(got), len(want)))
    return 0


if __name__ == '__main__':
    if sys.argv[1:2] == ['--self-test']:
        sys.exit(self_test())
    found = names(open(sys.argv[1], encoding='utf-8', errors='replace').read())
    body = ['#include <cell/gcm_spu.h>', 'void *volatile sink;', 'int main(void) {']
    body += ['    sink = (void *)&%s;' % n for n in found]
    body += ['    return 0; }', '']
    open(sys.argv[2], 'w', encoding='utf-8', newline=NL).write(NL.join(body))
    print(len(found))

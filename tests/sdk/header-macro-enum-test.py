#!/usr/bin/env python3
"""No name is a macro in one SDK header and an enumerator in another one.

Each header compiles alone, but a program that includes both gets
"expected identifier before numeric constant".  Text check, no compiler needed.

usage: header-macro-enum-test.py [INCLUDE_DIR]
"""
import collections
import os
import re
import sys
import tempfile

# "enum" (or "enum class"/"enum struct"), attributes, an optional tag, attributes
# again, an optional ": type", then the body.  Attributes are [[...]] or calls
# such as __attribute__((packed)) or an upper-case macro like PACK(packed); only
# those may hold parentheses, because a function that returns an enum has a body too.
ATTRS = (r'(?:(?:\[\[[^\[\]]*\]\]'
         r'|(?:__attribute__|[A-Z_][A-Z0-9_]*)\s*\((?:[^()]|\([^()]*\))*\))\s*)*')
ENUM_BODY = re.compile(
    r'\benum\b\s*(?:(?:class|struct)\b\s*)?' + ATTRS +
    r'(?:[A-Za-z_]\w*\s*)?' + ATTRS + r'(?::[^{};()]*)?\{([^{}]*)\}')


def split_items(body):
    """Split an enum body at the commas outside parentheses and quoted literals."""
    body = re.sub(r"'(?:\\.|[^'\\])*'|\"(?:\\.|[^\"\\])*\"", '0', body)
    items, depth, start = [], 0, 0
    for i, c in enumerate(body):
        if c == '(':
            depth += 1
        elif c == ')':
            depth -= 1
        elif c == ',' and depth == 0:
            items.append(body[start:i])
            start = i + 1
    items.append(body[start:])
    return items


def scan(root):
    """-> (macros, enumerators, clashes): name -> set of headers, and clash lines."""
    macros = collections.defaultdict(set)
    enums = collections.defaultdict(set)
    for folder, _, files in os.walk(root):
        for name in files:
            if not name.endswith(('.h', '.hpp', '.inl')):
                continue
            path = os.path.join(folder, name)
            header = os.path.relpath(path, root).replace('\\', '/')
            with open(path, encoding='utf-8', errors='replace') as f:
                text = f.read()
            text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
            text = re.sub(r'//[^\n]*', '', text)
            text = re.sub(r'\\\r?\n', ' ', text)
            for m in re.finditer(r'^[ \t]*#[ \t]*define[ \t]+(\w+)(?!\w|\()[ \t]*(.*?)[ \t\r]*$', text, re.M):
                if m[2] != m[1]:                # "#define NAME NAME" is harmless
                    macros[m[1]].add(header)
            body = re.sub(r'^[ \t]*#.*$', '', text, flags=re.M)
            for block in ENUM_BODY.finditer(body):
                for item in split_items(block[1]):
                    m = re.match(r'\s*([A-Za-z_]\w*)', item)
                    if m:
                        enums[m[1]].add(header)
    clashes = ['%s: macro in %s, enumerator in %s' % (n, ', '.join(sorted(macros[n])), ', '.join(sorted(enums[n])))
               for n in sorted(set(macros) & set(enums))]
    return macros, enums, clashes


def self_check():
    """A planted clash is found; a comment, a function-like macro and NAME NAME are not one."""
    with tempfile.TemporaryDirectory() as d:
        def put(name, text):
            with open(os.path.join(d, name), 'w', encoding='utf-8') as f:
                f.write(text)
        put('b.h', 'typedef enum {\n    ONE = 0, /* TWO, */\n    THREE,\n    FOUR = 4\n} T;\n')
        put('a.h', '#define TWO 2\n#define THREE(x) x\n#define FOUR FOUR\n/* #define ONE 1 */\n')
        if scan(d)[2]:
            return 'a harmless pair was reported: %s' % scan(d)[2]
        put('a.h', '#define ONE              0\n')
        if scan(d)[2] != ['ONE: macro in a.h, enumerator in b.h']:
            return 'a planted clash was not found: %s' % scan(d)[2]
        # enums with an attribute or a macro call before the body, a comma inside
        # a value's macro call, and a function returning an enum (not an enum body)
        put('b.h', 'enum __attribute__((packed)) { PK_A = 1 };\n'
                   'typedef enum PACK(packed) Tag { MC_A, MC_B = MK(1, 2) } T2;\n'
                   'enum { CM_A = MK(3, CM_IN), CM_B };\n'
                   'static inline enum Tag pick(int v) { FN_X = v; return MC_A; }\n')
        put('a.h', '#define PK_A 1\n#define MC_B 2\n#define CM_B 3\n#define CM_IN 4\n#define FN_X 5\n')
        want = ['CM_B: macro in a.h, enumerator in b.h', 'MC_B: macro in a.h, enumerator in b.h',
                'PK_A: macro in a.h, enumerator in b.h']
        if scan(d)[2] != want:
            return 'attribute, macro-call or comma case wrong: %s' % scan(d)[2]
        # C++ [[...]] attributes after the enum key, and parentheses or commas in
        # character literals
        put('b.h', 'enum [[nodiscard]] T3 { AT_A = 0 };\n'
                   'enum class [[nodiscard]] T4 { AT_B = 0 };\n'
                   "enum { CH_O = '(', CH_A = 2 };\n"
                   "enum { CH_C = ')', CH_B = ',', CH_D };\n")
        put('a.h', '#define AT_A 1\n#define AT_B 1\n#define CH_A 1\n#define CH_B 1\n#define CH_D 1\n')
        want = ['%s: macro in a.h, enumerator in b.h' % n for n in ('AT_A', 'AT_B', 'CH_A', 'CH_B', 'CH_D')]
        if scan(d)[2] != want:
            return 'C++ attribute or character literal case wrong: %s' % scan(d)[2]
    return ''


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), '..', '..', 'sdk', 'include')
    bad = self_check()
    if bad:
        print('header-macro-enum: FAIL: self-check: ' + bad)
        return 1
    macros, enums, clashes = scan(root)
    if len(macros) < 1000 or len(enums) < 1000:
        print('header-macro-enum: FAIL: only %d macros and %d enumerators under %s' % (len(macros), len(enums), root))
        return 1
    for line in clashes:
        print('header-macro-enum: FAIL: ' + line)
    if clashes:
        return 1
    print('PASS: header-macro-enum-test (%d macros, %d enumerators, no clash)' % (len(macros), len(enums)))
    return 0


if __name__ == '__main__':
    sys.exit(main())

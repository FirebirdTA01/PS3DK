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

# "enum" (or "enum class"/"enum struct"), attributes, an optional tag, an
# optional ": type", then the body.  Attributes are [[...]], __attribute__((...))
# or an upper-case macro call like PACK(packed), and only right after the key:
# C and C++ allow none after the tag, and "enum Tag NAME() {" is a function.
_GNU = r'__attribute__\s*\((?:[^()]|\([^()]*\))*\)'
_CALL = r'[A-Z_][A-Z0-9_]*\s*\((?:[^()]|\([^()]*\))*\)'
_STD = r'\[\[[^\[\]]*\]\]'
ATTRS = r'(?:(?:%s|%s|%s)\s*)*' % (_STD, _GNU, _CALL)
ENUM_BODY = re.compile(
    r'\benum\b\s*(?:(?:class|struct)\b\s*)?' + ATTRS +
    r'(?:[A-Za-z_]\w*\s*)?(?::[^{};()]*)?\{([^{}]*)\}')
# a quoted literal: a quote not right after a letter or digit (1'000 is a digit
# separator), except the literal prefixes L, u, U and u8
LITERAL = re.compile(r"""(?:(?<![\w])|(?<=\b[LuU])|(?<=\bu8))(?:'(?:\\.|[^'\\])*'|"(?:\\.|[^"\\])*")""")


def split_items(body):
    """Split an enum body at the commas outside parentheses and quoted literals."""
    body = LITERAL.sub('0', body)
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
        # digit separators are not quotes, and "enum Tag NAME() { ... }" is a
        # function, not an enum body
        put('b.h', "enum { DS_A = 1'000, DS_B = 2'000 };\n"
                   'enum Tag5 { ZERO5 };\n'
                   'enum Tag5 PICK5() { FN_Y; return ZERO5; }\n'
                   "enum { PF_O = L'(', PF_A, PF_B = u8',' , PF_C };\n")
        put('a.h', '#define DS_B 1\n#define FN_Y 1\n#define PF_A 1\n#define PF_C 1\n')
        want = ['%s: macro in a.h, enumerator in b.h' % n for n in ('DS_B', 'PF_A', 'PF_C')]
        if scan(d)[2] != want:
            return 'digit separator, literal prefix or function case wrong: %s' % scan(d)[2]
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

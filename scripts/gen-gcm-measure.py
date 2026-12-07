#!/usr/bin/env python3
"""Generate cellGcm<X>Measure / cellGcm<X>MeasureSize for commands whose writer
matches a restrictive, reviewed shape that always reserves one fixed count.

A candidate X (tests/sdk/gcm-measure-bases.txt) is admitted only if its C form
in gcm_command_c.h is X(CellGcmContextData *thisContext, ...) whose whole body
is ONE call, Y(thisContext, a, b, ...);, every argument one of X's own
parameters (optionally cast), and Y is one of:

(a) a static inline ps3tc_gcm_* helper defined exactly once in the cell/gcm
    headers (a name defined twice - for example under different #if branches -
    is refused, never resolved to the first).  If Y's whole body is one call
    to another such helper, Z(ctx, ...), passing only Y's own parameters or
    integer literals, Z is checked instead (one forwarding level, no cycles).
    Every statement of the checked helper is one of these forms, in order:
      before the reservation:   a value-type local declaration, optionally
                                initialised with a pure expression;
      the reservation:          uint32_t *W = ps3tc_gcm_reserve(ctx, N);  N a literal
      immediately after it:     if (!W) return;
      then, any number of:      PS3TC_GCM_DEBUG_KEEP(W);
                                PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, N2);
                                *W++ = E;  *W = E;  W[k] = E;
                                L = E;  L[k] = E;  L.f = E;  L[k].f = E;  (L a local)
    where a pure expression E has no assignment, increment, brace or use of
    the context, and calls only function-like macros whose own definitions
    are pure expressions (recursively).  Anything else rejects the candidate.
(b) rsxW, whose RSX_FUNC(W) body in libgcm_cmd/src/rsx_legacy/commands_impl.h
    (defined exactly once, no preprocessor directive inside) is exactly
      RSX_CONTEXT_CURRENT_BEGIN(N);  RSX_CONTEXT_CURRENTP[i] = E; ...  RSX_CONTEXT_CURRENT_END(N);
    with N a literal, one BEGIN and one END with the same N, 0 <= i < N, and
    every E pure over W's parameters.  The structural macros (BEGIN, END,
    CURRENTP, RSX_FUNC) and everything their definitions name are pinned; a
    missing definition rejects the command.

A candidate with no C form in gcm_command_c.h may instead be an out-of-line
wrapper in libgcm_cmd/src/gcm_rsx_wrappers.c, X(CellGcmContextData *context,
...), defined once and outside any #if, whose whole body is one call
rsxW((gcmContextData *)context, a, b, ...); passing only X's own parameters
(optionally preceded by (void)p; for an unused own parameter p); W is then
checked as in (b).

Such a writer always advances ctx->current by exactly N and has no other
effect on the context, so

    void     XMeasure(CellGcmContextData *thisContext, ...)  { thisContext->current += N; }
    uint32_t XMeasureSize(uint32_t thisContext, ...)          { return thisContext + N; }

run nothing: no buffer, callback, debug check or profiler hook.  This is a
shape check over our reviewed source, not a general proof: the macros an
admitted writer depends on are pinned by hash (gcm-measure-macros.txt), so a
change to one shows up as a pin change in review.

Outputs (all checked by --check):
  sdk/libgcm_cmd/src/gcm_measure.c        the definitions
  sdk/include/cell/gcm/gcm_measure.h      the declarations
  tests/sdk/gcm-measure-supported.txt     admitted commands and their N
  tests/sdk/gcm-measure-rejected.txt      rejected candidates and why
  tests/sdk/gcm-measure-macros.txt        hash of every macro an admitted writer uses
  tests/regression/gcm-measure-battery/battery_gen.h  rows for plain-value commands
Every admitted command must be checked by the battery: a generated row, or a
check("X", ...) in tests/regression/gcm-measure-battery/main.c.
"""
import argparse
import hashlib
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
if '--root' in sys.argv[1:]:
    root = Path(sys.argv[sys.argv.index('--root') + 1]).resolve()
BASES = root / 'tests/sdk/gcm-measure-bases.txt'
C_FORMS = root / 'sdk/include/cell/gcm/gcm_command_c.h'
NATIVE = root / 'sdk/include/cell/gcm/gcm_state_native.h'
MACRO_HEADERS = ['sdk/include/cell/gcm/gcm_state_native.h', 'sdk/include/cell/gcm/gcm_cg_bridge.h',
                 'sdk/include/cell/gcm/gcm_debug.h', 'sdk/include/rsx/nv40.h', 'sdk/include/rsx/gcm_sys.h']
RSX_IMPL = root / 'sdk/libgcm_cmd/src/rsx_legacy/commands_impl.h'
WRAPPERS = root / 'sdk/libgcm_cmd/src/gcm_rsx_wrappers.c'
RSX_STRUCTURAL = ['RSX_CONTEXT_CURRENT_BEGIN', 'RSX_CONTEXT_CURRENT_END', 'RSX_CONTEXT_CURRENTP', 'RSX_FUNC']
OUT_C = root / 'sdk/libgcm_cmd/src/gcm_measure.c'
OUT_H = root / 'sdk/include/cell/gcm/gcm_measure.h'
OUT_OK = root / 'tests/sdk/gcm-measure-supported.txt'
OUT_NO = root / 'tests/sdk/gcm-measure-rejected.txt'
OUT_MACROS = root / 'tests/sdk/gcm-measure-macros.txt'
OUT_BATTERY = root / 'tests/regression/gcm-measure-battery/battery_gen.h'
BATTERY_MAIN = root / 'tests/regression/gcm-measure-battery/main.c'
STAMP = '/* GENERATED by scripts/gen-gcm-measure.py from tests/sdk/gcm-measure-bases.txt - do not edit. */'
SCALARS = {'uint8_t': ('1', '7'), 'uint16_t': ('1', '100'), 'int16_t': ('1', '100'), 'uint32_t': ('1', '100'),
           'int32_t': ('1', '100'), 'float': ('1.0f', '100.0f'), 'bool': ('0', '1'), 'CGbool': ('0', '1')}
TYPE_NAMES = {'uint32_t', 'int32_t', 'uint16_t', 'int16_t', 'uint8_t', 'float', 'ieee32'}
TYPES = r'(?:const )?(?:uint32_t|int32_t|uint16_t|int16_t|uint8_t|float|ieee32)'
PURE_CHARS = re.compile(r'^[\w\s()+\-*/<>&|^~,.?:!=\[\]]*$')


def strip(t):
    return re.sub(r'/\*.*?\*/|//[^\n]*', ' ', t, flags=re.S)


def definitions(text, prefix):
    """name -> (parameter text, body text) for static inline void definitions."""
    out = {}
    for m in re.finditer(r'static\s+inline\s+void\s+(' + prefix + r'\w*)\s*\(([^;{]*?)\)\s*\{', text):
        i = m.end(); depth = 1; j = i
        while depth and j < len(text):
            depth += {'{': 1, '}': -1}.get(text[j], 0); j += 1
        out.setdefault(m.group(1), (' '.join(m.group(2).split()), text[i:j - 1]))
    return out


def all_definitions(text, prefix):
    """name -> every (parameter text, body text) definition of a static inline void
    function (more than one means a duplicate or conditional definition)."""
    out = {}
    for m in re.finditer(r'static\s+inline\s+void\s+(' + prefix + r'\w*)\s*\(([^;{]*?)\)\s*\{', text):
        i = m.end(); depth = 1; j = i
        while depth and j < len(text):
            depth += {'{': 1, '}': -1}.get(text[j], 0); j += 1
        out.setdefault(m.group(1), []).append((' '.join(m.group(2).split()), text[i:j - 1]))
    return out


def rsx_bodies(raw):
    """W -> every (parameter text, raw body) of RSX_FUNC(W) in commands_impl.h (raw:
    comments stripped, directives kept so that a directive inside a body is seen)."""
    out = {}
    for m in re.finditer(r'void\s+RSX_FUNC\((\w+)\)\s*\(([^)]*)\)\s*\{', raw):
        i = m.end(); depth = 1; j = i
        while depth and j < len(raw):
            depth += {'{': 1, '}': -1}.get(raw[j], 0); j += 1
        out.setdefault(m.group(1), []).append((' '.join(m.group(2).split()), raw[i:j - 1]))
    return out


C_WORDS = {'do', 'while', 'if', 'else', 'return', 'sizeof', 'void', 'int', 'unsigned', 'signed', 'char', 'short', 'long',
           'const', 'volatile', 'struct', 'for', 'break', 'continue', 'u8', 'u16', 'u32', 'u64', 's32', 'uint8_t',
           'uint16_t', 'uint32_t', 'uint64_t', 'int32_t', 'uintptr_t', 'size_t'}


def pin_structural(name, macros, used, depth=0):
    """Pin a structural macro and, recursively, every macro its definitions name,
    whatever its case.  An identifier that is neither a macro nor a C word, a
    parameter or a member name after . or -> (a function or variable the macro
    reaches) is pinned by name as an external, so a change to which ones are
    reached shows in review.  False when the macro has no definition or the
    recursion is too deep."""
    if depth > 8:
        return False
    if name not in macros[0]:
        return False
    if name in used:
        return True
    used.add(name)
    params, bodies = macros[0][name]
    for b in bodies:
        for m in re.finditer(r'(?<![\w.])(?<!->)([A-Za-z_]\w*)', b):
            ident = m.group(1)
            if ident in (params or ()) or ident in C_WORDS or ident in macros[1]:
                continue
            if ident in macros[0]:
                if not pin_structural(ident, macros, used, depth + 1):
                    return False
            else:
                used.add('extern:' + ident)
    return True


def macro_table():
    """(macros, enums): macro name -> (parameter names or None for object-like, every
    normalised body it has in the scanned headers; a macro defined differently under
    different conditions has several), and the set of enum constant names."""
    macros, enums = {}, set()
    for p in sorted({root / h for h in MACRO_HEADERS} |
                    set((root / 'sdk/include/cell/gcm').glob('*.h')) | set((root / 'sdk/include/rsx').glob('*.h')) |
                    set((root / 'sdk/libgcm_cmd/src/rsx_legacy').glob('*.h'))):   # the writer file too: its own #define wins
        if not p.exists() or p.name == 'gcm_measure.h':
            continue
        t = strip(p.read_text(encoding='utf-8', errors='replace')).replace('\\\n', ' ')
        for m in re.finditer(r'^[ \t]*#[ \t]*define[ \t]+(\w+)(\(([^)]*)\))?([^\n]*)', t, flags=re.M):
            params = tuple(x.strip() for x in m.group(3).split(',')) if m.group(2) else None
            body = ' '.join(m.group(4).split())
            entry = macros.setdefault(m.group(1), (params, []))
            if body not in entry[1]:
                entry[1].append(body)
        for e in re.finditer(r'\benum\b[^{;]*\{([^}]*)\}', t):
            enums |= set(re.findall(r'(?:^|,)\s*([A-Za-z_]\w*)', e.group(1)))
    return macros, enums


def split_params(raw):
    out, depth, cur = [], 0, ''
    for ch in raw:
        if ch == ',' and depth == 0:
            out.append(cur.strip()); cur = ''
            continue
        depth += {'(': 1, ')': -1, '[': 1, ']': -1}.get(ch, 0)
        cur += ch
    out.append(cur.strip())
    return out


def arg_name(p):
    return re.search(r'(\w+)\s*(\[[^\]]*\])?\s*$', p).group(1)


# Value helpers a writer expression may call: a reviewed allowlist with an exact
# grammar per helper.  A helper is admitted only when it is defined exactly once
# in the cell/gcm headers as static inline uint32_t NAME(PARAMS) { BODY } with
# PARAMS and BODY (whitespace-normalised) equal to the reviewed text below, and
# no macro of the same name exists in any scanned header.  Any other definition
# - a changed body, an extra statement, a second definition, a same-named macro -
# leaves the helper out, so a writer calling it is refused.  Each one reached is
# pinned by hash with the macros.
VALUE_FUNC_ALLOWLIST = {
    'ps3tc_gcm_aniso_spread_word': (
        'uint8_t reduceSamplesEnable, uint8_t hReduceSamplesEnable, uint8_t vReduceSamplesEnable, '
        'uint8_t spacingSelect, uint8_t hSpacingSelect, uint8_t vSpacingSelect',
        'return ((uint32_t)(spacingSelect & 0x7u) << 0) | ((uint32_t)(reduceSamplesEnable & 0x1u) << 4) | '
        '((uint32_t)(hSpacingSelect & 0x7u) << 8) | ((uint32_t)(hReduceSamplesEnable & 0x1u) << 12) | '
        '((uint32_t)(vSpacingSelect & 0x7u) << 16) | ((uint32_t)(vReduceSamplesEnable & 0x1u) << 20);'),
    'ps3tc_gcm_float_bits': (
        'float f',
        'union { float f; uint32_t u; } c; c.f = f; return c.u;'),
}
VALUE_FUNCS = {}


def value_functions(macros):
    """name -> (parameter text, body) for each allowlisted value helper whose every
    occurrence in every scanned header is understood: a call (the name, a parenthesised
    argument list, then an expression character) or a definition (the name, a parameter
    list, then a body brace).  Any other occurrence - a parenthesised declarator, an
    attribute before the body, the bare name - refuses the helper, as do zero or several
    definitions, a definition that is not static inline uint32_t with the reviewed text,
    and a macro of the same name."""
    headers = sorted({root / h for h in MACRO_HEADERS} |
                     set((root / 'sdk/include/cell/gcm').glob('*.h')) | set((root / 'sdk/include/rsx').glob('*.h')) |
                     set((root / 'sdk/libgcm_cmd/src/rsx_legacy').glob('*.h')))
    after_call = set(';),]|&^+-*/%<>?:=!')
    found = {name: [] for name in VALUE_FUNC_ALLOWLIST}
    unsupported = set()
    for p in headers:
        if not p.exists() or p.name == 'gcm_measure.h':
            continue
        t = strip(p.read_text(encoding='utf-8', errors='replace'))
        for name in VALUE_FUNC_ALLOWLIST:
            for m in re.finditer(r'\b' + name + r'\b', t):
                k = m.end()
                while k < len(t) and t[k].isspace():
                    k += 1
                if k >= len(t) or t[k] != '(':
                    unsupported.add(name)
                    continue
                depth, e = 0, k
                while e < len(t):
                    depth += {'(': 1, ')': -1}.get(t[e], 0)
                    if depth == 0:
                        break
                    e += 1
                n = e + 1
                while n < len(t) and t[n].isspace():
                    n += 1
                if e >= len(t) or n >= len(t):
                    unsupported.add(name)
                elif t[n] == '{':
                    i = n + 1; depth = 1; j = i
                    while depth and j < len(t):
                        depth += {'{': 1, '}': -1}.get(t[j], 0); j += 1
                    line_start = t.rfind('\n', 0, m.start()) + 1
                    found[name].append((' '.join(t[line_start:m.start()].split()), ' '.join(t[k + 1:e].split()),
                                        ' '.join(t[i:j - 1].split())))
                elif t[n] not in after_call:
                    unsupported.add(name)
    out = {}
    for name, defs in found.items():
        if name in unsupported or len(defs) != 1 or name in macros[0]:
            continue
        spelling, params, body = defs[0]
        if spelling == 'static inline uint32_t' and (params, body) == VALUE_FUNC_ALLOWLIST[name]:
            out[name] = (params, body)
    return out


def pure(expr, table, names, used, depth=0):
    """A side-effect-free expression: no assignment, increment, brace or context use,
    and every identifier is a value name (names: the writer's parameters and locals,
    or a macro's own parameters), an enum constant, a type name in a cast, or a macro
    (object-like or function-like) every definition of which is itself pure,
    recursively.  Field names after . and -> are not identifiers here.  Every macro
    reached is recorded in used (and pinned)."""
    macros, enums = table
    e = ' '.join(expr.split())
    if not PURE_CHARS.match(e) or re.search(r'(?<![=!<>])=(?!=)|\+\+|--', e) or re.search(r'\b(ctx|thisContext)\b', e):
        return False
    if depth > 8:
        return False
    for m in re.finditer(r'(?<![\w.])(?<!->)([A-Za-z_]\w*)', e):
        ident = m.group(1)
        if ident in names or ident in TYPE_NAMES or ident in enums or ident == 'sizeof':
            continue
        if ident in VALUE_FUNCS:
            used.add('func:' + ident)
            continue
        if ident not in macros:
            return False
        params, bodies = macros[ident]
        inner = set(params or ())
        if not all(pure(b, table, inner, used, depth + 1) for b in bodies):
            return False
        used.add(ident)
    return True


def classify_rsx(w, rsx, macros, used):
    defs = rsx.get(w, [])
    if len(defs) != 1:
        return None, f'RSX_FUNC({w}) defined {len(defs)} times in rsx_legacy/commands_impl.h'
    params, raw = defs[0]
    if '#' in raw:
        return None, f'RSX_FUNC({w}): preprocessor directive inside the body'
    vals = {arg_name(p) for p in split_params(params)[1:] if p and p != 'void'}
    stmts = [' '.join(x.split()) for x in raw.split(';')]
    stmts = [x for x in stmts if x]
    if len(stmts) < 2:
        return None, f'RSX_FUNC({w}): not BEGIN, stores, END'
    b = re.fullmatch(r'RSX_CONTEXT_CURRENT_BEGIN\((\d+)\)', stmts[0])
    e = re.fullmatch(r'RSX_CONTEXT_CURRENT_END\((\d+)\)', stmts[-1])
    if not b or not e or b.group(1) != e.group(1):
        return None, f'RSX_FUNC({w}): not one BEGIN(N) ... END(N) with the same literal N'
    n = int(b.group(1))
    if raw.count('RSX_CONTEXT_CURRENT_BEGIN') != 1 or raw.count('RSX_CONTEXT_CURRENT_END') != 1:
        return None, f'RSX_FUNC({w}): more than one BEGIN or END'
    for st in stmts[1:-1]:
        s = re.fullmatch(r'RSX_CONTEXT_CURRENTP\[(\d+)\] = (.+)', st)
        if not s or int(s.group(1)) >= n or not pure(s.group(2), macros, vals, used):
            return None, f'RSX_FUNC({w}): statement outside the admitted forms: {st}'
    for m in RSX_STRUCTURAL:
        if not pin_structural(m, macros, used):
            return None, f'RSX_FUNC({w}): structural macro {m} (or one it uses) has no definition'
    return n, ''


def resolve_helper(name, helpers, macros, depth=0, seen=()):
    """(name, params, body) of the helper whose statements are checked, following at
    most one exact forwarding call; or (None, reason)."""
    defs = helpers.get(name, [])
    if not defs:
        return None, f'{name} not found in the cell/gcm headers'
    if len(defs) > 1:
        return None, f'{name} is defined {len(defs)} times (conditional or duplicate definitions are refused)'
    params, body = defs[0]
    f = re.fullmatch(r'\s*(ps3tc_gcm_\w+)\s*\(\s*ctx\s*((?:,[^,;]*)*)\)\s*;\s*', body)
    if f and f.group(1) != 'ps3tc_gcm_reserve' and f.group(1) in helpers:
        if depth >= 1 or f.group(1) in seen:
            return None, f'{name}: forwarding deeper than one level or cyclic'
        own = {arg_name(p) for p in split_params(params) if p and p != 'void'}
        for a in [x.strip() for x in f.group(2).split(',')[1:]]:
            if a not in own and not re.fullmatch(r'\d+[uU]?|0[xX][0-9a-fA-F]+[uU]?', a):
                return None, f'{name}: forwards {a!r}, not one of its own parameters or an integer literal'
        return resolve_helper(f.group(1), helpers, macros, depth + 1, seen + (name,))
    return (name, params, body), ''


def classify_wrapper(base, wrappers, rsx, macros, used):
    defs = wrappers.get(base, [])
    if len(defs) != 1:
        return None, ('no C form X(CellGcmContextData *, ...) in gcm_command_c.h' if not defs
                      else f'{base} defined {len(defs)} times in gcm_rsx_wrappers.c')
    params, raw, guarded = defs[0]
    if guarded:
        return None, f'{base}: the gcm_rsx_wrappers.c definition is inside #if'
    if '#' in raw:
        return None, f'{base}: preprocessor directive inside the wrapper body'
    ps = split_params(params)
    if not ps or not re.fullmatch(r'CellGcmContextData\s*\*\s*context', ps[0]):
        return None, f'{base}: wrapper is not X(CellGcmContextData *context, ...)'
    own = {arg_name(p) for p in ps[1:] if p and p != 'void'}
    stmts = [' '.join(x.split()) for x in raw.split(';') if x.strip()]
    while stmts and re.fullmatch(r'\(void\)\s*(\w+)', stmts[0]) and re.fullmatch(r'\(void\)\s*(\w+)', stmts[0]).group(1) in own:
        stmts = stmts[1:]
    if len(stmts) != 1:
        return None, f'{base}: wrapper body is not one forwarding call'
    m = re.fullmatch(r'(rsx\w+)\(\(gcmContextData \*\)\s*context((?:, [^,]+)*)\)', stmts[0])
    if not m:
        return None, f'{base}: wrapper body is not rsxW((gcmContextData *)context, ...): {stmts[0]}'
    for a in [x.strip() for x in m.group(2).split(',')[1:]]:
        if a not in own:
            return None, f'{base}: wrapper passes {a!r}, not one of its own parameters'
    return classify_rsx(m.group(1)[3:], rsx, macros, used)


def wrapper_bodies(raw):
    """X -> every (parameter text, body, inside #if) of the out-of-line void cellGcm* wrappers."""
    out = {}
    depth_if = []
    pos = 0
    for m in re.finditer(r'^[ 	]*#[ 	]*(if|ifdef|ifndef|endif)\b|^void\s+(cellGcm\w+)\s*\(([^)]*)\)\s*\{', raw, re.M):
        if m.group(1):
            if m.group(1) == 'endif':
                depth_if and depth_if.pop()
            else:
                depth_if.append(1)
            continue
        i = m.end(); depth = 1; j = i
        while depth and j < len(raw):
            depth += {'{': 1, '}': -1}.get(raw[j], 0); j += 1
        out.setdefault(m.group(2), []).append((' '.join(m.group(3).split()), raw[i:j - 1], bool(depth_if)))
    return out


def classify(base, cforms, helpers, rsx, macros, used, wrappers=None, cdups=()):
    if base in cdups:     # present but ambiguous: rejected, never handed to the wrapper fallback
        return None, 'C form defined more than once in gcm_command_c.h (conditional or duplicate definitions are refused)'
    if base not in cforms:
        return classify_wrapper(base, wrappers or {}, rsx, macros, used)
    params, body = cforms[base]
    if not re.match(r'(struct\s+)?CellGcmContextData\s*\*\s*thisContext\s*(,|$)', params):
        return None, 'no C form X(CellGcmContextData *thisContext, ...) in gcm_command_c.h'
    m = re.fullmatch(r'\s*((?:ps3tc_gcm_|rsx)\w+)\s*\(\s*thisContext\s*((?:,[^,;]*)*)\)\s*;\s*', body)
    if not m:
        return None, 'C form is not one ps3tc_gcm_*(thisContext, ...) or rsx*(thisContext, ...) call'
    own = {arg_name(p) for p in split_params(params)[1:] if p and p != 'void'}
    for a in [x.strip() for x in m.group(2).split(',')[1:]]:
        core = re.sub(r'^\*\s*', '', re.sub(r'^\(\s*[\w\s*]+\)\s*', '', a))   # a cast, a read through it
        if core not in own:
            return None, f'C form passes {a!r}, not one of its own parameters'
    if m.group(1).startswith('rsx'):
        return classify_rsx(m.group(1)[3:], rsx, macros, used)
    got, why = resolve_helper(m.group(1), helpers, macros)
    if got is None:
        return None, why
    native, nparams, nbody = got
    vals = {arg_name(p) for p in split_params(nparams) if p and p != 'void'}
    stmts = [' '.join(x.split()) for x in nbody.split(';')]
    stmts = [x for x in stmts if x]
    w = n = None
    local = set()
    k = 0
    while k < len(stmts):
        st = stmts[k]
        if w is None:
            r = re.fullmatch(r'uint32_t \*(\w+) = ps3tc_gcm_reserve\(ctx, (\d+)[uU]?\)', st)
            if r:
                w, n = r.group(1), int(r.group(2))
                if k + 1 >= len(stmts) or stmts[k + 1] != f'if (!{w}) return':
                    return None, f'{native}: the reservation is not followed by if (!{w}) return'
                k += 2
                continue
            d = re.fullmatch(TYPES + r' (\w+(?:\[\d+\])?(?:, \w+(?:\[\d+\])?)*)(?: = (.+))?', st)
            if d and (d.group(2) is None or pure(d.group(2), macros, vals | local, used)):
                local |= {re.sub(r'\[.*', '', v.strip()) for v in d.group(1).split(',')}
                k += 1
                continue
            s = re.fullmatch(r'(\w+)(?:\[\d+\])?(?:\.\w+)? = (.+)', st)
            if s and s.group(1) in local and pure(s.group(2), macros, vals | local, used):
                k += 1
                continue
            return None, f'{native}: statement before the reservation: {st}'
        if st == f'PS3TC_GCM_DEBUG_KEEP({w})' or re.fullmatch(r'PS3TC_GCM_DEBUG_PACKET\(ps3tc_gcm_dbg_start, \d+[uU]?\)', st):
            used.add(st.split('(')[0])
            k += 1
            continue
        a = re.fullmatch(r'(\*' + w + r'\+\+|\*' + w + r'|' + w + r'\[\d+\]|(\w+)(?:\[\d+\])?(?:\.\w+)?) = (.+)', st)
        if not a or (a.group(2) and a.group(2) not in local) or not pure(a.group(3), macros, vals | local, used):
            return None, f'{native}: statement outside the admitted forms: {st}'
        k += 1
    if w is None:
        return None, f'{native} has no ps3tc_gcm_reserve(ctx, literal)'
    return n, ''


def battery_row(b, ps, k):
    kinds = []
    for p in ps:
        q = ' '.join(p.replace('const ', ' ').split())
        m = re.match(r'^(\w+)\s+\w+\s*\[(\d+)\]$', q) or re.match(r'^(\w+)\s+\w+()$', q)
        if not m or m.group(1) not in SCALARS:
            return None
        kinds.append((m.group(1), int(m.group(2) or 0)))
    decl, args = [], []
    for i, (t, cnt) in enumerate(kinds):
        v = SCALARS[t][k]
        if cnt:
            decl.append(f'{t} a{i}[{cnt}] = {{' + ', '.join([v] * cnt) + '};')
            args.append(f'a{i}')
        else:
            args.append(f'({t}){v}')
    tail = ''.join(', ' + x for x in args)
    return (f'reset(); {{ {" ".join(decl)}{" " if decl else ""}{b}Measure(&mctx{tail}); '
            f'uint32_t size = {b}MeasureSize(1000u{tail}); {b}(&wctx{tail}); check("{b}", {k}, size); }}')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--root', help='generate for another tree (tests)')
    a = ap.parse_args()
    bases = [l.strip() for l in BASES.read_text().splitlines() if l.strip() and not l.startswith('#')]
    cforms_all = all_definitions(strip(C_FORMS.read_text(encoding='utf-8')), 'cellGcm')
    cforms = {k: v[0] for k, v in cforms_all.items()}
    cdups = {k for k, v in cforms_all.items() if len(v) > 1}
    helpers = {}
    for h in sorted((root / 'sdk/include/cell/gcm').glob('*.h')):
        if h.name == 'gcm_measure.h':
            continue
        for k, v in all_definitions(strip(h.read_text(encoding='utf-8', errors='replace')), 'ps3tc_gcm_').items():
            helpers.setdefault(k, []).extend(v)
    rsx = rsx_bodies(strip(RSX_IMPL.read_text(encoding='utf-8'))) if RSX_IMPL.exists() else {}
    wrappers = wrapper_bodies(strip(WRAPPERS.read_text(encoding='utf-8'))) if WRAPPERS.exists() else {}
    macros = macro_table()
    VALUE_FUNCS.update(value_functions(macros))
    ok, no, used = [], [], set()
    for b in bases:
        u = set()
        n, why = classify(b, cforms, helpers, rsx, macros, u, wrappers, cdups)
        if n is not None:
            ok.append((b, n)); used |= u
        else:
            no.append((b, why))
    c_out = [STAMP, '/* Fixed-size command measures: see scripts/gen-gcm-measure.py. */',
             '#include <stdint.h>', '#include <cell/gcm.h>']
    h_out = [STAMP, '#ifndef PS3TC_CELL_GCM_MEASURE_H', '#define PS3TC_CELL_GCM_MEASURE_H', '',
             '/* cellGcm<X>Measure(ctx, ...) advances ctx->current by the words cellGcm<X>(ctx, ...)',
             ' * writes, without writing them or calling the context callback; cellGcm<X>MeasureSize(n, ...)',
             ' * returns n plus that count.  These commands always write the same number of words',
             ' * (tests/sdk/gcm-measure-supported.txt).  libgcm_cmd. */', '',
             '#include <stdint.h>', '', '#ifdef __cplusplus', 'extern "C" {', '#endif', '']
    rows, covered = [STAMP, '/* One block per admitted plain-value command and argument set (main.c run_battery()). */'], set()
    for b, n in ok:
        src = cforms[b][0] if b in cforms else wrappers[b][0][0]
        ps = [p for p in split_params(src)[1:] if p and p != 'void']
        tail = ''.join(', ' + p for p in ps)
        unused = ''.join(f'\t(void){arg_name(p)};\n' for p in ps)
        h_out += [f'void {b}Measure(CellGcmContextData *thisContext{tail});',
                  f'uint32_t {b}MeasureSize(uint32_t thisContext{tail});']
        c_out += ['', f'void {b}Measure(CellGcmContextData *thisContext{tail})\n{{\n{unused}\tthisContext->current += {n}u;\n}}',
                  '', f'uint32_t {b}MeasureSize(uint32_t thisContext{tail})\n{{\n{unused}\treturn thisContext + {n}u;\n}}']
        for k in range(2):
            r = battery_row(b, ps, k)
            if r:
                rows.append(r); covered.add(b)
    h_out += ['', '#ifdef __cplusplus', '}', '#endif', '', '#endif']
    rows.append(f'#define BATTERY_ROWS {len(rows) - 2}')
    hand = set(re.findall(r'check\("(cellGcm\w+)"', BATTERY_MAIN.read_text(encoding='utf-8'))) if BATTERY_MAIN.exists() else set()
    uncovered = [b for b, _ in ok if b not in covered and b not in hand]
    if uncovered:
        sys.exit('gen-gcm-measure: admitted but not checked by the battery: ' + ', '.join(uncovered))
    pins = ''
    for m in sorted(used):
        if m.startswith('extern:'):
            pins += f'{m[7:]} external (a non-macro name a structural macro reaches)\n'
            continue
        if m.startswith('func:'):
            params, body = VALUE_FUNCS[m[5:]]
            text = f'({params}) {{ {body} }}'
            pins += f'{m} {hashlib.sha256(text.encode()).hexdigest()[:16]} {text}\n'
            continue
        params, bodies = macros[0].get(m, (None, ['<not found>']))
        text = ('(' + ', '.join(params) + ') ' if params is not None else '') + ' || '.join(bodies)
        pins += f'{m} {hashlib.sha256(text.encode()).hexdigest()[:16]} {text}\n'
    files = {
        OUT_C: '\n'.join(c_out) + '\n',
        OUT_H: '\n'.join(h_out) + '\n',
        OUT_OK: '# Commands with a fixed size (scripts/gen-gcm-measure.py): name words\n' +
                ''.join(f'{b} {n}\n' for b, n in ok),
        OUT_NO: '# Candidates outside the admitted writer shape (scripts/gen-gcm-measure.py): name | reason\n' +
                ''.join(f'{b} | {w}\n' for b, w in no),
        OUT_MACROS: '# Macros the admitted writers use: name sha256[:16] body (a change here needs review)\n' + pins,
        OUT_BATTERY: '\n'.join(rows) + '\n',
    }
    stale = [p for p, s in files.items() if not p.exists() or p.read_text(encoding='utf-8') != s]
    if a.check:
        for p in stale:
            print(f'gen-gcm-measure: {p.relative_to(root)} is out of date')
        sys.exit(1 if stale else 0)
    for p in stale:
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(files[p], encoding='utf-8', newline='\n')
    print(f'gen-gcm-measure: {len(ok)} admitted, {len(no)} rejected, {len(stale)} file(s) written')


main()

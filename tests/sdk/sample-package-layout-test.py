#!/usr/bin/env python3
"""Samples build from the packaged tree: every file they reach is shipped.

scripts/package-windows-release.sh ships samples/, sdk/include/,
sdk/assets/ICON0.PNG, cmake/, tools/psgl/ and tests/regression/spurs-suite/,
but no library sources.  For each sample directory given (default: every
sample directory under samples/ at any depth that carries its own
CMakeLists.txt and no CMakeLists.txt above it, PSL1GHT ports included),
this resolves every quoted #include in its C/C++ sources and headers, and
every reach its CMakeLists files name (quoted or unquoted): a direct
${CMAKE_CURRENT_SOURCE_DIR} / ${CMAKE_CURRENT_LIST_DIR} suffix, and every
CMake expression, expanding each variable through *every* definition the
sample gives it (set or get_filename_component, quoted or unquoted, and a
line that names several variables is a cross product).  A variable the
sample never defines is treated as a cache/user override and judged only
as the repository-relative reach it builds.  A resolved reach that lands
outside the shipped roots is a failure.

A repository-root climb ("${CMAKE_CURRENT_SOURCE_DIR}/../../..") and a
variable that resolves to the root are anchors, not reaches, on their
own; every file path a consumer *builds from* one of them is judged.  A
later definition that cannot be resolved here never erases an earlier
value, so a variable whose values are a shipped dir *or* an unshipped
dir is refused.  The self-checks keep the rule honest with a planted
control for each refusal (direct CMake reach, quoted bare-variable and
two-variable consumers, the never-erased unshipped value, and an unquoted
definition) plus the allowed shipped anchor and the allowed all-shipped
variable.

A sample directory that genuinely needs the source tree (a candidate-
profiler dev probe that compiles unshipped profiler library sources) is
listed in tests/sdk/sample-package-layout-exclusions.txt as
"sample-dir|card id|reason".  An exclusion only exempts that directory's
findings; the test fails if the excluded directory is no longer a CMake
sample, or no longer produces a finding at all, so the list cannot rot.

usage: sample-package-layout-test.py [sample-dir ...]
"""
import re
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
SHIPPED = ['samples', 'sdk/include', 'sdk/assets/ICON0.PNG', 'cmake', 'tools/psgl', 'tests/regression/spurs-suite']
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
CM_VAR = re.compile(r'(?:set|get_filename_component)\(\s*([A-Za-z_][A-Za-z0-9_]*)\s+("([^"]*)"|[^\s()]+)')
TOKEN = re.compile(r'\$\{\s*([A-Za-z_][A-Za-z0-9_]*)\s*\}')
BUILTIN = ('CMAKE_CURRENT_LIST_DIR', 'CMAKE_CURRENT_SOURCE_DIR')


# Sample directories the package leaves out (the exclusions file): their files
# are not shipped, so no shipped sample may reach into them.
EXCLUDED_DIRS = []


def shipped(path, base):
    base = base.resolve()
    try:
        rel = path.resolve().relative_to(base).as_posix()
    except ValueError:
        return False          # outside the repository entirely
    if any(rel == e or rel.startswith(e + '/') for e in EXCLUDED_DIRS):
        return False          # inside a sample the package drops
    return any(rel == s or rel.startswith(s + '/') for s in SHIPPED)


def variable_defs(sample_root):
    """name -> list of (raw CMake value, dir the definition sat in), for
    every set()/get_filename_component() call in the sample's CMakeLists
    files.  All definitions are kept: a redefined variable can take any
    of its values, so consumers must be judged against every one."""
    defs = {}
    for cml in sorted(sample_root.rglob('CMakeLists.txt')):
        for name, whole, literal in CM_VAR.findall(
                cml.read_text(encoding='utf-8', errors='replace')):
            value = literal if literal else whole
            defs.setdefault(name, [])
            if (value, cml.parent) not in defs[name]:
                defs[name].append((value, cml.parent))
    return defs


def expand(expr, in_dir, defs, _depth=0, _seen=()):
    """Every concrete string an expression can take, substituting the
    CMakeLists directory of the consumer for ${CMAKE_CURRENT_*_DIR} and,
    for *every* variable it references, every definition the sample gives
    it (a redefined variable can take any value, so all are carried, and
    several tokens on one line is a cross product).  A token whose value
    is unresolvable in the sample (a cache/user override, or a later
    definition that only the resolver could see) is carried through as-is
    and never shrinks the set of already-resolved alternatives.  A token
    that re-enters a variable already on the expansion path (a
    self-referential CMake definition like ``set(_v ${_v}-x)``) is left
    as-is rather than recursing forever."""
    if _depth > 16:
        return set()
    values = {expr}
    for built in BUILTIN:
        token = '${' + built + '}'
        values = {v.replace(token, str(in_dir)) for v in values}
    for name in TOKEN.findall(expr):
        if name in _seen:
            continue              # cycle: leave the token as it is
        options = []
        for raw, defined_in in defs.get(name, ()):
            options.extend(expand(raw, defined_in, defs, _depth + 1, _seen + (name,)))
        token = '${' + name + '}'
        if not options:
            continue              # unresolvable: leave the token as it is
        grown = set()
        for v in values:
            if token not in v:
                grown.add(v)
                continue
            head, _, tail = v.partition(token)
            for opt in options:
                grown.add(head + opt + tail)
            if len(grown) > 512:
                break
        values = grown
    return values


def is_pathlike(value):
    return ('/' in value and '$' not in value and ' ' not in value
            and '=' not in value and not value.startswith('-'))


def judge(target, base, src, problems, what):
    try:
        target = target.resolve()
    except (OSError, RuntimeError, ValueError):
        return
    if target == base:
        return          # a bare repository-root climb is an anchor, not a file
    if not target.exists():
        return          # generated or optional paths are not this test's concern
    if not shipped(target, base):
        problems.append(f'{src.relative_to(base)}: {what} is outside the packaged tree')


def check(sample, base_root):
    """Every unshipped reach the sample makes, as a list of findings."""
    base = base_root.resolve()
    problems = []
    defs = variable_defs(sample)
    for src in sorted(sample.rglob('*')):
        if src.suffix in ('.c', '.cpp', '.h', '.hpp'):
            for inc in INCLUDE.findall(src.read_text(encoding='utf-8', errors='replace')):
                target = (src.parent / inc)
                if not target.exists():
                    # a quoted include may also come from the target's include directories;
                    # only paths that climb out of the sample are this test's concern
                    if inc.startswith('..'):
                        problems.append(f'{src.relative_to(base)}: "{inc}" does not exist')
                    continue
                judge(target, base, src, problems, f'"{inc}"')
        if src.name == 'CMakeLists.txt':
            text = src.read_text(encoding='utf-8', errors='replace')
            # Every reach a CMakeLists line names: a direct
            # ${CMAKE_CURRENT_*_DIR}/suffix, a quoted expression, or an
            # unquoted ${var}/suffix.  Each is resolved through *every*
            # definition the sample gives its variables, so a root anchor
            # stays green only while the path it builds lands in a shipped
            # location.  A variable the sample never defines is carried
            # through as a repository-relative reach and judged on its own.
            for line in text.splitlines():
                if re.match(r'\s*(?:set|get_filename_component)\s*\(', line):
                    continue          # a definition is not a reach; its value is a candidate
                exprs = []
                for match in re.finditer(r'"([^"\n]*)"', line):
                    exprs.append(match.group(1))
                exprs.extend(
                    '${' + kind + '}' + rel
                    for kind in BUILTIN
                    for rel in re.findall(r'\$\{' + kind + r'\}(/[^\s),;"\']*)', line))
                exprs.extend(
                    '${' + name + '}' + suffix
                    for name, suffix in re.findall(
                        r'(?<!")\$\{([A-Za-z_]\w*)\}([^\s),;"\']*)', line)
                    if name not in BUILTIN)
                for expr in dict.fromkeys(exprs):
                    for value in expand(expr, src.parent, defs):
                        if not is_pathlike(value):
                            continue          # a flag or an unresolvable override
                        target = Path(value) if value.startswith('/') else src.parent / value
                        judge(target, base, src, problems, expr)
    return problems


def default_samples():
    """Every sample directory: carries its own CMakeLists.txt and has no
    CMakeLists.txt above it (PSL1GHT ports at depth 4 included)."""
    chosen = set()
    for cml in (root / 'samples').rglob('CMakeLists.txt'):
        walk = cml.parent.parent
        nested = False
        while walk != root and walk != root / 'samples':
            if (walk / 'CMakeLists.txt').is_file():
                nested = True
                break
            walk = walk.parent
        if not nested:
            chosen.add(cml.parent)
    return sorted(chosen)


def read_exclusions():
    line_re = re.compile(r'(\S+)\s*\|\s*([^\s|]+)\s*\|\s*(\S.*?)\s*$')
    excluded = {}
    errors = []
    path = root / 'tests/sdk/sample-package-layout-exclusions.txt'
    for number, line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        match = line_re.match(line)
        if not match or not match.group(3):
            errors.append(f'exclusion line {number} must be "sample-dir|card id|reason"')
            continue
        if match.group(1) in excluded:
            errors.append(f'duplicate exclusion: {match.group(1)}')
            continue
        excluded[match.group(1)] = match
    return excluded, errors


def planted(base):
    """Self-checks in a planted tree.  Returns a list of (name, ok) pairs.
    A root anchor must stay allowed when its consumers all land in
    shipped locations, and be refused when any consumer (include dir or
    source file, direct or via a redefined variable) lands in unshipped
    library source."""
    (base / 'sdk/libdbgfont/src').mkdir(parents=True)
    (base / 'sdk/libdbgfont/src/atlas.h').write_text('0x00,\n')
    (base / 'sdk/include').mkdir(parents=True)
    (base / 'sdk/libprof/src').mkdir(parents=True)
    (base / 'sdk/libprof/src/fx.h').write_text('struct fx;\n')
    (base / 'sdk/libprof/src/real.c').write_text('struct fx *fx = 0;\n')
    results = []
    # a plain include of library sources is refused
    s = base / 'samples/vision/planted'
    (s / 'source').mkdir(parents=True)
    (s / 'source/main.c').write_text('#include "../../../../sdk/libdbgfont/src/atlas.h"\n')
    results.append(('an include of sdk/libdbgfont/src is refused', bool(check(s, base))))
    # a root anchor whose consumer reaches only the shipped sdk/include is allowed
    s = base / 'samples/vision/anchor-ok'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'target_include_directories(ok PRIVATE "${repo}/sdk/include")\n')
    results.append(('a root anchor whose only reach is the shipped sdk/include is allowed',
                    check(s, base) == []))
    # a root anchor whose consumer reaches an unshipped library include dir is refused
    s = base / 'samples/vision/anchor-include'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'target_include_directories(bad PRIVATE "${repo}/sdk/libprof/src")\n')
    results.append(('a root anchor consumer that reaches sdk/libprof/src as an include dir is refused',
                    bool(check(s, base))))
    # the same consumer unquoted (the exact F1 form) is refused
    s = base / 'samples/vision/anchor-include-unq'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'target_include_directories(bad PRIVATE ${repo}/sdk/libprof/src)\n')
    results.append(('an unquoted root-anchor include dir into sdk/libprof/src is refused',
                    bool(check(s, base))))
    # a root anchor whose consumer reaches an unshipped library source file is refused
    s = base / 'samples/vision/anchor-source'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'add_executable(bad "${repo}/sdk/libprof/src/real.c")\n')
    results.append(('a root anchor consumer that reaches sdk/libprof/src/real.c is refused',
                    bool(check(s, base))))
    # the same source-file consumer unquoted (the exact F1 form) is refused
    s = base / 'samples/vision/anchor-source-unq'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'add_executable(bad ${repo}/sdk/libprof/src/real.c)\n')
    results.append(('an unquoted root-anchor source file into sdk/libprof/src/ is refused',
                    bool(check(s, base))))
    # a variable redefined onto unshipped source is refused (every value is judged)
    s = base / 'samples/vision/redefined'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'set(SRC "${repo}/sdk/include")\n'
        'set(SRC "${repo}/sdk/libprof/src")\n'
        'target_include_directories(bad PRIVATE "${SRC}")\n')
    results.append(('a variable redefined onto sdk/libprof/src is refused',
                    bool(check(s, base))))
    # and its shipped value alone stays allowed (union, not "any redefinition fails")
    s = base / 'samples/vision/redefined-ok'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'set(SRC "${repo}/sdk/include")\n'
        'set(SRC "${CMAKE_CURRENT_LIST_DIR}/common-src")\n'
        'target_include_directories(ok PRIVATE "${SRC}")\n')
    (s / 'common-src').mkdir(parents=True)
    results.append(('a variable whose values are all shipped stays allowed',
                    check(s, base) == []))
    # a direct ${CMAKE_CURRENT_LIST_DIR} include-dir reach into unshipped src is
    # refused, quoted (its unquoted twin is a separate control below)
    s = base / 'samples/vision/direct-list-include'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'target_include_directories(bad PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../../sdk/libprof/src")\n')
    results.append(('a quoted ${CMAKE_CURRENT_LIST_DIR} include-dir reach into sdk/libprof/src is refused',
                    bool(check(s, base))))
    s = base / 'samples/vision/direct-list-include-unq'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'target_include_directories(bad PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../sdk/libprof/src)\n')
    results.append(('an unquoted ${CMAKE_CURRENT_LIST_DIR} include-dir reach into sdk/libprof/src is refused',
                    bool(check(s, base))))
    # a direct ${CMAKE_CURRENT_LIST_DIR} source-file reach into unshipped src is refused
    s = base / 'samples/vision/direct-list-source'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'add_executable(bad "${CMAKE_CURRENT_LIST_DIR}/../../../sdk/libprof/src/real.c")\n')
    results.append(('a quoted ${CMAKE_CURRENT_LIST_DIR} source-file reach into sdk/libprof/src/real.c is refused',
                    bool(check(s, base))))
    s = base / 'samples/vision/direct-list-source-unq'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'add_executable(bad ${CMAKE_CURRENT_LIST_DIR}/../../../sdk/libprof/src/real.c)\n')
    results.append(('an unquoted ${CMAKE_CURRENT_LIST_DIR} source-file reach into sdk/libprof/src/real.c is refused',
                    bool(check(s, base))))
    # a direct ${CMAKE_CURRENT_SOURCE_DIR} include-dir reach into unshipped src is refused, quoted
    s = base / 'samples/vision/direct-source-include'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'target_include_directories(bad PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/libprof/src")\n')
    results.append(('a quoted ${CMAKE_CURRENT_SOURCE_DIR} include-dir reach into sdk/libprof/src is refused',
                    bool(check(s, base))))
    s = base / 'samples/vision/direct-source-include-unq'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'target_include_directories(bad PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/libprof/src)\n')
    results.append(('an unquoted ${CMAKE_CURRENT_SOURCE_DIR} include-dir reach into sdk/libprof/src is refused',
                    bool(check(s, base))))
    # a direct ${CMAKE_CURRENT_SOURCE_DIR} source-file reach into unshipped src is refused, quoted
    s = base / 'samples/vision/direct-source-source'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'add_executable(bad "${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/libprof/src/real.c")\n')
    results.append(('a quoted ${CMAKE_CURRENT_SOURCE_DIR} source-file reach into sdk/libprof/src/real.c is refused',
                    bool(check(s, base))))
    s = base / 'samples/vision/direct-source-source-unq'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'add_executable(bad ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/libprof/src/real.c)\n')
    results.append(('an unquoted ${CMAKE_CURRENT_SOURCE_DIR} source-file reach into sdk/libprof/src/real.c is refused',
                    bool(check(s, base))))
    # a quoted consumer of a *bare* ${var} (no suffix) resolves to unshipped src
    s = base / 'samples/vision/bare-token'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'set(SRC "${repo}/sdk/libprof/src")\n'
        'target_include_directories(bad PRIVATE "${SRC}")\n')
    results.append(('a quoted consumer of a bare ${SRC} that resolves to sdk/libprof/src is refused',
                    bool(check(s, base))))
    # a quoted consumer that names *two* defined variables is a cross product
    s = base / 'samples/vision/two-var'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'set(TAIL "sdk/libprof/src")\n'
        'target_include_directories(bad PRIVATE "${repo}/${TAIL}")\n')
    results.append(('a quoted consumer ${repo}/${TAIL} that resolves to sdk/libprof/src is refused',
                    bool(check(s, base))))
    # a later unresolvable definition must not wipe out an earlier unshipped value
    s = base / 'samples/vision/union-keep'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'set(SRC "${repo}/sdk/libprof/src")\n'
        'set(SRC ${UNRESOLVED_VAR}/z)\n'
        'target_include_directories(bad PRIVATE "${SRC}")\n')
    results.append(('a variable whose later definition is unresolvable keeps its unshipped value refused',
                    bool(check(s, base))))
    # an unquoted definition (no quotes on the value) still feeds consumers
    s = base / 'samples/vision/unquoted-def'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'get_filename_component(repo ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)\n'
        'target_include_directories(bad PRIVATE ${repo}/sdk/libprof/src)\n')
    results.append(('an unquoted get_filename_component definition feeding a consumer is refused',
                    bool(check(s, base))))
    # an unquoted *bare* ${VAR} consumer (no quoted form, no suffix) is refused
    # when it resolves to an unshipped include dir
    s = base / 'samples/vision/bare-unq-include'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'set(SRC "${CMAKE_CURRENT_LIST_DIR}/../../../sdk/libprof/src")\n'
        'target_include_directories(bad PRIVATE ${SRC})\n')
    results.append(('an unquoted bare ${SRC} that resolves to sdk/libprof/src is refused',
                    bool(check(s, base))))
    # the same form for a source file is refused
    s = base / 'samples/vision/bare-unq-source'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'set(SRC "${CMAKE_CURRENT_LIST_DIR}/../../../sdk/libprof/src/real.c")\n'
        'add_executable(bad ${SRC})\n')
    results.append(('an unquoted bare ${SRC} that resolves to sdk/libprof/src/real.c is refused',
                    bool(check(s, base))))
    # and its shipped twin (sdk/include) is allowed (a bare variable consumer is
    # only refused for unshipped targets)
    s = base / 'samples/vision/bare-unq-include-ok'
    s.mkdir(parents=True)
    (s / 'CMakeLists.txt').write_text(
        'set(SRC "${CMAKE_CURRENT_LIST_DIR}/../../../sdk/include")\n'
        'target_include_directories(ok PRIVATE ${SRC})\n')
    results.append(('an unquoted bare ${SRC} that resolves to the shipped sdk/include is allowed',
                    check(s, base) == []))
    # and its own source file is also allowed (a bare variable consumer of a
    # sample-local file is fine)
    s = base / 'samples/vision/bare-unq-source-ok'
    s.mkdir(parents=True)
    (s / 'src').mkdir()
    (s / 'src/main.c').write_text('int main(void){return 0;}\n')
    (s / 'CMakeLists.txt').write_text(
        'set(SRC "${CMAKE_CURRENT_LIST_DIR}/src/main.c")\n'
        'add_executable(ok ${SRC})\n')
    results.append(('an unquoted bare ${SRC} that resolves to the sample''s own local source is allowed',
                    check(s, base) == []))
    # a shipped sample that includes a header from a sample the package drops
    # is refused; the same header in a shared directory beside it is allowed
    (base / 'samples/profiling/dropped-probe/common').mkdir(parents=True)
    (base / 'samples/profiling/dropped-probe/common/t.h').write_text('#define T 1\n')
    (base / 'samples/profiling/common').mkdir(parents=True)
    (base / 'samples/profiling/common/t.h').write_text('#define T 1\n')
    EXCLUDED_DIRS.append('samples/profiling/dropped-probe')
    try:
        s = base / 'samples/profiling/reaches-dropped'
        (s / 'source').mkdir(parents=True)
        (s / 'source/main.c').write_text('#include "../../dropped-probe/common/t.h"\n')
        (s / 'CMakeLists.txt').write_text('add_executable(bad source/main.c)\n')
        results.append(('a shipped sample including a header from a dropped sample is refused',
                        bool(check(s, base))))
        s = base / 'samples/profiling/uses-common'
        (s / 'source').mkdir(parents=True)
        (s / 'source/main.c').write_text('#include "../../common/t.h"\n')
        (s / 'CMakeLists.txt').write_text('add_executable(ok source/main.c)\n')
        results.append(('a shipped sample including a shared samples/profiling/common header is allowed',
                        check(s, base) == []))
    finally:
        EXCLUDED_DIRS.remove('samples/profiling/dropped-probe')
    return results


def main():
    excluded, errors = read_exclusions()
    EXCLUDED_DIRS[:] = sorted(excluded)
    bad = len(errors)
    for error in errors:
        print('  FAIL ' + error)
    # an exclusion must still be earned: the dir is a real CMake sample and
    # still produces a finding, otherwise the list is stale
    defaults = {p.relative_to(root).as_posix() for p in default_samples()}
    for entry in sorted(excluded):
        sample = root / entry
        if entry not in defaults or not (sample / 'CMakeLists.txt').is_file():
            print(f'  FAIL exclusion names no sample directory with a CMakeLists.txt: {entry}')
            bad += 1
        elif not check(sample, root):
            print(f'  FAIL exclusion no longer needed (produces no finding): {entry}')
            bad += 1
    samples = [Path(a) for a in sys.argv[1:]] or default_samples()
    for s in samples:
        s = s if s.is_absolute() else root / s
        rel = s.relative_to(root).as_posix()
        problems = check(s, root)
        if problems and rel in excluded:
            print(f'  EXCLUDED {excluded[rel].group(3)}')
        else:
            for p in problems:
                print('  FAIL ' + p)
            print(f'  {"PASS" if not problems else "FAIL"} {rel}')
            bad += bool(problems)
    with tempfile.TemporaryDirectory() as t:
        base_tmp = Path(t).resolve()
        for name, ok in planted(base_tmp):
            print(f'  {"PASS" if ok else "FAIL"} self-check: {name}')
            bad += not ok
    print('sample-package-layout-test: ' + ('PASS' if not bad else f'FAIL ({bad})'))
    sys.exit(1 if bad else 0)


main()

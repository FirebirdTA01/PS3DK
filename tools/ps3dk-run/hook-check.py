#!/usr/bin/env python3
"""Does a built SELF carry the ps3dk-run hook?

A SELF built without the hook boots and runs on its own, but the PS3DK
loader cannot report it: the host waits for the hook's HELLO and gives up
with NO_HOOK.  The SELF payload is compressed and the ELF usually stripped,
so this checks the build that produced it instead:

  1. the target's link line holds the hook object (ps3dk_run_hook.c) and the
     injected main (hook_main_<target>.c/.cpp), from the target's link edge in
     build.ninja or, for the Makefile generator, its CMakeFiles/<target>.dir/link.txt,
     wherever the target is defined (the top project or an add_subdirectory);
     the target's objects and ELF are taken from that link step;
    2. nm of those objects: the hook object defines ps3dk_run_hook_start,
       the wrapper object defines __wrap_main and calls __real_main, and the
     target's own main object defines main.  Older builds renamed main to
     ps3dk_sample_main, so either is accepted;
  3. the linked ELF holds the hook's strings "ps3dk-run-watchdog" and the
     argv marker prefix "ps3dk-run=";
  4. with --module, that module ELF holds neither string and its link line
     no hook object (a PRX module must not get the hook);
  5. the cache enables PS3_LOADER_HOOK or names run-hook-inject.cmake,
     and the SELF is at least as new as the linked ELF;
  6. on PPU, only the exit wrapper branches to the process exit import.

usage: hook-check.py BUILD_DIR TARGET [MAIN_OBJ] [--module MODULE] [--nm NM] [--self PATH] [--elf PATH]
  MAIN_OBJ   the target's main object relative to the target's object directory
             (<subdir>/CMakeFiles/<TARGET>.dir, e.g. source/main.c.obj, main.cpp.o)
  --nm       nm to use (default: $PS3DEV/ppu/bin/powerpc64-ps3-elf-nm, else nm)
  --elf      the linked ELF (default: the link step's output, then BUILD_DIR/TARGET[.elf])
  --self     the SELF to date-check (default: next to the ELF, then BUILD_DIR/TARGET.self)
Prints one line per check and the SELF's sha256; exit 0 only when every check holds."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys


def default_nm():
    dev = os.environ.get('PS3DEV')
    for cand in ([Path(dev) / 'ppu' / 'bin' / n for n in ('powerpc64-ps3-elf-nm', 'powerpc64-ps3-elf-nm.exe')]
                 if dev else []):
        if cand.is_file():
            return str(cand)
    return shutil.which('powerpc64-ps3-elf-nm') or shutil.which('nm') or 'nm'


class Link:
    """The target's link step: the command or edge text, its output and its inputs."""

    def __init__(self, text='', output=None, inputs=(), objdir=None):
        self.text, self.output, self.inputs, self.objdir = text, output, list(inputs), objdir


def _ninja_unescape(tok: str) -> str:
    return tok.replace('$ ', ' ').replace('$:', ':').replace('$$', '$')


def _ninja_tokens(text: str):
    """Split a ninja edge into tokens, keeping escaped spaces inside a token."""
    return [_ninja_unescape(t) for t in re.findall(r'(?:\$.|[^\s$])+', text)]


def find_link(build: Path, target: str) -> Link:
    ninja = build / 'build.ninja'
    if ninja.is_file():
        text = ninja.read_text(errors='replace').replace('$\r\n', ' ').replace('$\n', ' ')
        # CMake names the link rule after the target: <LANG>_EXECUTABLE_LINKER__<target>_<config>
        # (or _MODULE_/_SHARED_LIBRARY_LINKER__ for modules), wherever the target is defined.
        # Encode the target for the rule, leaving the object directory name alone.
        rule_target = target.replace('.', '.2e').replace('+', '.2b')
        rule = re.compile(r'^build (.+?): (\w+_(?:EXECUTABLE|MODULE_LIBRARY|SHARED_LIBRARY)_LINKER__'
                          + re.escape(rule_target) + r'(?:_\w*)?)( .*)?$')
        # The rule name alone is ambiguous (Game_aux_Release could be Game with configuration
        # "aux_Release"), so an edge counts only when its objects come from this target's own
        # object directory, CMakeFiles/<target>.dir/.
        own = re.compile(r'(^|/)CMakeFiles/' + re.escape(target) + r'\.dir/')
        for line in text.splitlines():
            m = rule.match(line)
            if not m:
                continue
            outs = _ninja_tokens(m.group(1))
            ins = []
            for tok in _ninja_tokens(m.group(3) or ''):
                if tok in ('|', '||'):
                    break
                ins.append(tok)
            mine = [x for x in ins if own.search(x.replace('\\', '/'))]
            if not mine:
                continue  # another target's link edge
            objdir = build / Path(mine[0]).parent
            if objdir is not None:
                # objects may sit in subfolders of the object directory (for example __/run-hook/...)
                parts = Path(objdir).as_posix().split('/')
                cut = max(k for k, part in enumerate(parts) if part == f'{target}.dir')
                objdir = Path('/'.join(parts[:cut + 1]))
            return Link(line, build / outs[0] if outs else None, ins, objdir)
        return Link()
    links = sorted(build.glob(f'**/CMakeFiles/{target}.dir/link.txt'))
    if not links:
        return Link()
    link = links[0]
    text = link.read_text(errors='replace')
    objdir = link.parent
    # link.txt runs from the directory that holds CMakeFiles/; its -o names the output
    cwd = objdir.parent.parent
    try:
        toks = shlex.split(text)  # link.txt quotes some objects and paths
    except ValueError:
        toks = text.split()
    out = next((toks[k + 1] for k in range(len(toks) - 1) if toks[k] == '-o'), None)
    output = (cwd / out).resolve() if out else None
    ins = [tok for tok in toks if tok.endswith(('.o', '.obj'))]
    return Link(text, output, ins, objdir)


def link_line(build: Path, target: str) -> str:
    return find_link(build, target).text


def syms(nm: str, obj: Path):
    if not obj.is_file():
        return []
    r = subprocess.run([nm, str(obj)], capture_output=True, text=True)
    return [line.strip() for line in r.stdout.splitlines()]


def has(lines, kinds, name_rx):
    rx = re.compile(r'(^|\s)[' + kinds + r']\s+(' + name_rx + r')$')
    return any(rx.search(line) for line in lines)


WRAP_MAIN = r'__wrap_main'
REAL_MAIN = r'__real_main'
SAMPLE_MAIN = r'ps3dk_sample_main|_Z17ps3dk_sample_main\w*'


def exit_wrapped(nm, elf, data):
    """On both PPU ABIs nm gives the descriptor address and the size of the code."""
    if data[18:20] != b'\x00\x15':  # EM_PPC64, big endian. Host fixtures have no PPU imports.
        return True
    objdump = re.sub(r'nm(\.exe)?$', r'objdump\1', nm, flags=re.I)

    def output(*args):
        return subprocess.check_output([*args, str(elf)], text=True, errors='replace')

    try:
        sym = re.search(r'(?m)^(\w+) (\w+) D __wrap_sysProcessExit$', output(nm, '-S'))
        if not sym:
            return False
        opd, size = (int(x, 16) for x in sym.groups())
        desc = output(objdump, '-s', '-j', '.opd', f'--start-address={opd}', f'--stop-address={opd + 4}')
        entry = re.search(r'(?m)^\s*[0-9a-f]+ ([0-9a-f]{8})\s', desc)
        if not entry:
            return False
        start = int(entry[1], 16)
        calls = re.findall(r'(?m)^\s*([0-9a-f]+):.*\bbl?a?\s+[\da-f]+ <__sys_process_exit>$', output(objdump, '-d'))
        return bool(calls) and all(start <= int(a, 16) < start + size for a in calls)
    except (OSError, subprocess.CalledProcessError) as e:
        print(f'cannot check process exit: {e}', file=sys.stderr)
        return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('build', type=Path)
    ap.add_argument('target')
    ap.add_argument('main_obj', nargs='?',
                    help='main object relative to target directory (default: inspect link inputs)')
    ap.add_argument('--module')
    ap.add_argument('--nm', default=None)
    ap.add_argument('--self', type=Path, default=None)
    ap.add_argument('--elf', type=Path, default=None)
    a = ap.parse_args()
    nm = a.nm or default_nm()
    b, t = a.build, a.target
    link = find_link(b, t)
    odir = link.objdir or b / 'CMakeFiles' / f'{t}.dir'
    ll = link.text

    def obj_path(rel):
        p = Path(rel)
        if p.is_absolute():
            return p
        # ninja inputs are relative to the build dir; link.txt objects to the dir that holds CMakeFiles/
        for base in (b, odir.parent.parent):
            if (base / p).is_file():
                return base / p
        return b / p

    # the hook object and the injected main come from the link step itself, wherever they were compiled
    objs = [obj_path(x) for x in link.inputs]
    wrappers = [o for o in objs if re.fullmatch(r'hook_main_' + re.escape(t) + r'\.(c|cpp)\.(o|obj)', o.name)]
    hooks = [o for o in objs if re.fullmatch(r'ps3dk_run_hook\.c\.(o|obj)', o.name)]
    if not objs:  # an older build tree: look in the default places
        wrappers = sorted(w for w in (odir / 'run-hook').glob(f'hook_main_{t}.*') if w.suffix in ('.o', '.obj')) \
            if (odir / 'run-hook').is_dir() else []
        hooks = [h for h in (odir / 'run-hook' / 'hook' / n for n in ('ps3dk_run_hook.c.obj', 'ps3dk_run_hook.c.o'))
                 if h.is_file()]
    hook_obj = hooks[0] if hooks else None
    c1 = 'ps3dk_run_hook.c.' in ll and bool(wrappers) and wrappers[0].name in ll
    hs = syms(nm, hook_obj) if hook_obj else []
    ws = syms(nm, wrappers[0]) if wrappers else []
    if a.main_obj:
        ms = syms(nm, odir / a.main_obj)
    else:
        # Sample names and source layouts vary. Only consider objects on this link.
        mains = []
        for obj in objs:
            if obj not in wrappers and obj.suffix in ('.o', '.obj'):
                symbols = syms(nm, obj)
                if has(symbols, 'TD', 'main'):
                    mains.append((obj, symbols))
        ms = mains[0][1] if len(mains) == 1 else []
        print('main objects:', [str(obj) for obj, _ in mains])
    c2 = has(hs, 'TD', 'ps3dk_run_hook_start') and (
        (has(ws, 'TD', WRAP_MAIN) and has(ws, 'U', REAL_MAIN) and has(ms, 'TD', 'main'))
        or (has(ws, 'TD', 'main') and has(ws, 'Uw', SAMPLE_MAIN) and has(ms, 'TD', SAMPLE_MAIN)))
    cands = [a.elf] if a.elf else []
    if link.output is not None:
        out = Path(link.output)
        cands += [out, out.with_name(out.name + '.elf')]
    cands += [b / f'{t}.elf', b / t]
    elf = next((p for p in cands if p is not None and p.is_file()), None)
    data = elf.read_bytes() if elf else b''
    c3 = b'ps3dk-run-watchdog' in data and b'ps3dk-run=' in data
    c4 = True
    if a.module:
        mlink = find_link(b, a.module)
        mc = ([Path(mlink.output), Path(mlink.output).with_name(Path(mlink.output).name + '.elf')]
              if mlink.output is not None else []) + [b / f'{a.module}.elf', b / a.module]
        mod = next((p for p in mc if p.is_file()), None)
        md = mod.read_bytes() if mod else b''
        ml = mlink.text
        c4 = bool(mod) and b'ps3dk-run-watchdog' not in md and b'ps3dk-run=' not in md and 'ps3dk_run_hook' not in ml
    cache = (b / 'CMakeCache.txt').read_text(errors='replace') if (b / 'CMakeCache.txt').is_file() else ''
    near = [elf.with_suffix('.self'), elf.with_name(elf.name + '.self')] if elf else []
    self_path = a.self or next((p for p in near + [b / f'{t}.self', b / t] if p.is_file()), None)
    c5 = bool(re.search(r'(?im)^(?:CMAKE_PROJECT_INCLUDE:[^=]*=.*run-hook-inject\.cmake|PS3_LOADER_HOOK:[^=]*=(?:ON|TRUE|YES|1)$)', cache)) and bool(self_path) \
        and bool(elf) and self_path.stat().st_mtime >= elf.stat().st_mtime
    print(f'{t}: link line has the hook object and the injected main: {c1}')
    print(f'objects: ps3dk_run_hook_start defined, wrapper defines __wrap_main and calls __real_main, '
          f'sample defines main (or older: wrapper defines main, sample defines ps3dk_sample_main): {c2}')
    print(f'ELF strings ps3dk-run-watchdog and ps3dk-run=: {c3}')
    if a.module:
        print(f'module {a.module} has no hook: {c4}')
    print(f'configured with PS3_LOADER_HOOK or run-hook-inject.cmake, SELF not older than its ELF: {c5}')
    if self_path:
        print(f'self {self_path.name} sha256 {hashlib.sha256(self_path.read_bytes()).hexdigest()}')
    c6 = exit_wrapped(nm, elf, data)
    print(f'PPU direct branches to the exit import stay inside the wrapper: {c6}')
    ok = c1 and c2 and c3 and c4 and c5 and c6
    print('HOOK PRESENT' + (' (module: absent)' if a.module and ok else '') if ok else 'HOOK CHECK FAILED')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())

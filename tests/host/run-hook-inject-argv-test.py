#!/usr/bin/env python3
"""The injected main hands the sample the arguments the host passed.

The compatibility include selects the same --wrap=main entry as the PPU
toolchain. It must pass the remaining arguments to the original main.

Builds five host samples through the real injection (C and C++, each with a
main taking argc/argv and one taking none, plus a C++ main(int, const char *[])) against a stand-in hook that, like
the real one, removes its --ps3dk-run= marker from argv.  Runs each with two
user arguments and the marker, and checks what main saw: the program name,
the two arguments, and no marker.  The no-argument mains must still build and
run.  Host only: no PS3 toolchain."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

MARKER = '--ps3dk-run=7:127.0.0.1:4300:0'

HOOK_C = r'''#include <string.h>
#include "ps3dk_run_hook.h"
#include "exit_journal.h"
/* Stand-in for the real hook's argv handling: find the marker, remove it.  It carries the real hook's two
   strings, so tools/ps3dk-run/hook-check.py can be checked against these builds. */
const char ps3dk_run_hook_strings[] = "ps3dk-run-watchdog";
int ps3dk_run_hook_start(int *argc, const char ***argv)
{
    (void)ps3dk_run_hook_strings;
    for (int i = 0; i < *argc; i++)
        if ((*argv)[i] && strncmp((*argv)[i], "--ps3dk-run=", 12) == 0) {
            if (prn_strip_run_args(argc, *argv, i)) {
                char line[192];
                int join = -22;
                int n = prn_exit_line(line, UINT32_MAX, 1234567890123LL, "EXIT", -2, &join);
                const char expected[] = "run 4294967295: 1234567890123 EXIT=-2 join=-22\n";
                if (n != sizeof expected - 1 || memcmp(line, expected, n)) return -1;
                n = prn_exit_line(line, 7, 0, "quit", 0, NULL);
                const char quit[] = "run 7: 0 quit=0\n";
                if (n != sizeof quit - 1 || memcmp(line, quit, n)) return -1;
                return 2;
            }
            return 1;
        }
    return 0;
}
'''

SAMPLE_C_ARGS = r'''#include <stdio.h>
int main(int argc, char **argv)
{
    printf("ARGC %d\n", argc);
    for (int i = 1; i < argc; i++) printf("ARG %s\n", argv[i]);
    return 0;
}
'''
SAMPLE_C_NOARGS = 'int main(void) { return 0; }\n'
SAMPLE_CPP_ARGS = r'''#include <cstdio>
int main(int argc, char **argv)
{
    std::printf("ARGC %d\n", argc);
    for (int i = 1; i < argc; i++) std::printf("ARG %s\n", argv[i]);
    return 0;
}
'''
SAMPLE_CPP_NOARGS = 'int main() { return 0; }\n'
SAMPLE_CPP_CONST_ARGS = SAMPLE_CPP_ARGS.replace('char **argv', 'const char *argv[]')


def run(args, **kw):
    return subprocess.run(args, check=True, capture_output=True, text=True, **kw).stdout


def check(root, out):
    hook = out / 'provider'
    (hook / 'hook').mkdir(parents=True)
    (hook / 'common').mkdir()
    (hook / 'hook/ps3dk_run_hook.h').write_text(
        '#ifdef __cplusplus\nextern "C" {\n#endif\n'
        'int ps3dk_run_hook_start(int *, const char ***);\n'
        '#ifdef __cplusplus\n}\n#endif\n')
    (hook / 'hook/ps3dk_run_hook.c').write_text(HOOK_C + r'''
#include <stdio.h>
#include <stdlib.h>
#include "exit_gate.h"
static int state = PRN_ACTIVE;
static void report(int code) { printf("EXIT %d\n", code); fflush(stdout); }
void (*both_done)(void);
void ps3dk_run_before_exit(int code) {
    prn_exit_once(&state, code, report);
    if (both_done) both_done();
}
void sysProcessExit(int code) { _Exit(code); }
void sys_process_exit(int code) { _Exit(code); }
''')
    (hook / 'hook/ps3dk_run_appfs.c').write_text('int ps3dk_run_appfs_placeholder;\n')
    for name in ('net', 'sha256', 'hmac'):
        (hook / f'common/prn_{name}.c').write_text(f'int prn_{name}(int n) {{ return n + 1; }}\n')
    src = out / 'src'
    src.mkdir()
    samples = {'c_args': ('c_args.c', SAMPLE_C_ARGS), 'c_noargs': ('c_noargs.c', SAMPLE_C_NOARGS),
               'cpp_args': ('cpp_args.cpp', SAMPLE_CPP_ARGS), 'cpp_noargs': ('cpp_noargs.cpp', SAMPLE_CPP_NOARGS),
               'cpp_const_args': ('cpp_const_args.cpp', SAMPLE_CPP_CONST_ARGS)}
    for target, (name, text) in samples.items():
        (src / name).write_text(text)
    # Link the real direct-exit wrappers with stand-ins for the system and the hook.
    wrapper = root / 'tools/ps3dk-run/hook/ps3dk_run_exit.c'
    (hook / 'hook' / wrapper.name).write_bytes(wrapper.read_bytes())
    (hook / 'hook/exit_gate.h').write_bytes(wrapper.with_name('exit_gate.h').read_bytes())
    (hook / 'hook/exit_journal.h').write_bytes(wrapper.with_name('exit_journal.h').read_bytes())
    (src / 'direct.c').write_text(r'''
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
void sysProcessExit(int);
void sys_process_exit(int);
void ps3dk_run_before_exit(int);
static pthread_barrier_t barrier;
extern void (*both_done)(void);
static void wait_for_peer(void) { pthread_barrier_wait(&barrier); }
static void normal_exit(void) { ps3dk_run_before_exit(7); }
static void *worker(void *arg) {
    if (arg) pthread_barrier_wait(&barrier);
    sys_process_exit(3);
    return NULL;
}
int main(int argc, char **argv) {
    if (argc == 1) sysProcessExit(3);
    int race = !strcmp(argv[1], "race");
    if (race && (pthread_barrier_init(&barrier, NULL, 2) || atexit(normal_exit))) return 6;
    if (race) both_done = wait_for_peer;
    pthread_t t;
    if (pthread_create(&t, NULL, worker, race ? &barrier : NULL)) return 4;
    if (race) {
        /* Both paths must reach the gate before either can end the process. */
        pthread_barrier_wait(&barrier);
        return 7;
    }
    pthread_join(t, NULL);
    return 5;
}
''')
    (src / 'CMakeLists.txt').write_text(
        'cmake_minimum_required(VERSION 3.20)\nproject(hook_argv C CXX)\n'
        'add_library(net INTERFACE)\nadd_library(sysmodule_stub INTERFACE)\nadd_library(fs_stub INTERFACE)\nadd_library(sysutil_game_stub INTERFACE)\n'
        'add_executable(direct direct.c)\ntarget_link_libraries(direct PRIVATE pthread)\n'
        + ''.join(f'add_executable({t} {n})\n' for t, (n, _) in samples.items()))
    build = out / 'build'
    run(['cmake', '-S', str(src), '-B', str(build), '-G', 'Unix Makefiles',
         f'-DCMAKE_PROJECT_INCLUDE={root}/tests/hardware/psgl-sample-boot/run-hook-inject.cmake',
         f'-DPS3DK_RUN_HOOK_DIR={hook}'])
    run(['cmake', '--build', str(build), '--parallel', '2'])
    fails = 0
    for args, rounds in (([], 1), (['worker'], 1), (['race'], 200)):
        codes = (3, 7) if rounds > 1 else (3,)
        passed = 0
        for _ in range(rounds):
            proc = subprocess.run([str(build / 'direct'), *args], capture_output=True, text=True, timeout=5)
            exits = [line for line in proc.stdout.splitlines() if line.startswith('EXIT ')]
            passed += proc.returncode in codes and len(exits) == 1 and exits[0] in [f'EXIT {n}' for n in codes]
        ok = passed == rounds
        print(f'{"PASS" if ok else "FAIL"} direct exit {args[0] if args else "main"} {passed}/{rounds}')
        fails += not ok
    for flag, mode in (('--ps3dk-exit-journal', 2), ('--ps3dk-literal', 1)):
        for word in ('--ps3dk-exit-journal', '--ps3dk-literal'):
            r = subprocess.run([str(build / 'c_args'), word, flag, MARKER], capture_output=True, text=True)
            want = [f'PSGL_SAMPLE_BOOT hook={mode}', 'ARGC 2', f'ARG {word}']
            ok = r.returncode == 0 and r.stdout.splitlines() == want
            print(f'{"PASS" if ok else "FAIL"} journal {flag}, application argument {word}: {r.stdout.splitlines()}')
            fails += not ok
    for target in samples:
        r = subprocess.run([str(build / target), 'one', 'two words', MARKER], capture_output=True, text=True)
        lines = r.stdout.splitlines()
        if target.endswith('_args'):
            want = ['PSGL_SAMPLE_BOOT hook=1', 'ARGC 3', 'ARG one', 'ARG two words']
            ok = r.returncode == 0 and lines == want
        else:
            want = ['PSGL_SAMPLE_BOOT hook=1']
            ok = r.returncode == 0 and lines == want
        print(f'{"PASS" if ok else "FAIL"} {target}: rc {r.returncode}, saw {lines}' + ('' if ok else f', want {want}'))
        fails += not ok
    # tools/ps3dk-run/hook-check.py on these builds: a hooked target passes; naming a hooked target as the
    # module (which must have no hook) fails
    hc = root / 'tools' / 'ps3dk-run' / 'hook-check.py'
    for args, want_rc, what in (([str(build), 'c_args', 'c_args.c.o'], 0, 'hooked target passes'),
                                ([str(build), 'cpp_args', 'cpp_args.cpp.o'], 0, 'hooked C++ target passes'),
                                ([str(build), 'c_args', 'c_args.c.o', '--module', 'c_noargs'], 1,
                                 'a hooked "module" is refused')):
        r = subprocess.run([sys.executable, str(hc), *args, '--nm', 'nm'], capture_output=True, text=True)
        ok = r.returncode == want_rc
        print(f'{"PASS" if ok else "FAIL"} hook-check ({what}): rc {r.returncode}, want {want_rc}')
        if not ok:
            print(r.stdout + r.stderr)
        fails += not ok
    # Hold the hooked binary constant while changing only the cache evidence.
    cache = build / 'CMakeCache.txt'
    plain = ''.join(line for line in cache.read_text().splitlines(True)
                    if not line.startswith('CMAKE_PROJECT_INCLUDE:'))
    for setting, want in (('ON', 0), ('OFF', 1), (None, 1)):
        cache.write_text(plain + (f'PS3_LOADER_HOOK:BOOL={setting}\n' if setting else ''))
        result = subprocess.run([sys.executable, str(hc), str(build), 'c_args', '--nm', 'nm'],
                                capture_output=True, text=True)
        ok = result.returncode == want
        print(f'{"PASS" if ok else "FAIL"} hook-check, cache switch {setting}: rc {result.returncode}, want {want}')
        if not ok:
            print(result.stdout + result.stderr)
        fails += not ok
    fails += check_shared_source_filter(root, out, hook)
    fails += check_hook_check_subdirectory(root, out, hook)
    print('run-hook-inject-argv: ' + ('FAIL' if fails else 'PASS'))
    return fails


def check_shared_source_filter(root, out, hook):
    """PS3DK_RUN_HOOK_TARGETS must isolate the main rename: two executables built from one main.c (an ILP32 and
    an LP64 loader, as in samples/sprx), only one selected.  A rename set on the source file reaches both, and the
    excluded one fails to link with no main.  Both must build; only the selected one is hooked."""
    src = out / 'shared-src'
    src.mkdir()
    (src / 'main.c').write_text(SAMPLE_C_ARGS)
    (src / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.20)
project(hook_shared C)
add_library(net INTERFACE)
add_library(sysmodule_stub INTERFACE)
add_library(fs_stub INTERFACE)
add_library(sysutil_game_stub INTERFACE)
add_executable(picked main.c)
add_executable(excluded_shared main.c)
''')
    build = out / 'shared-build'
    run(['cmake', '-S', str(src), '-B', str(build), '-G', 'Unix Makefiles',
         f'-DCMAKE_PROJECT_INCLUDE={root}/tests/hardware/psgl-sample-boot/run-hook-inject.cmake',
         f'-DPS3DK_RUN_HOOK_DIR={hook}', '-DPS3DK_RUN_HOOK_TARGETS=picked'])
    r = subprocess.run(['cmake', '--build', str(build), '--parallel', '2'], capture_output=True, text=True)
    fails = 0
    ok = r.returncode == 0
    print(f'{"PASS" if ok else "FAIL"} shared main.c, filter=picked: both targets build (rc {r.returncode})')
    if not ok:
        print(r.stdout[-3000:] + r.stderr[-3000:])
        return 1
    for target, want in (('picked', ['PSGL_SAMPLE_BOOT hook=1', 'ARGC 3', 'ARG one', 'ARG two words']),
                         ('excluded_shared', ['ARGC 4', 'ARG one', 'ARG two words', 'ARG ' + MARKER])):
        r = subprocess.run([str(build / target), 'one', 'two words', MARKER], capture_output=True, text=True)
        lines = r.stdout.splitlines()
        ok = r.returncode == 0 and lines == want
        print(f'{"PASS" if ok else "FAIL"} shared main.c, {target}: rc {r.returncode}, saw {lines}'
              + ('' if ok else f', want {want}'))
        fails += not ok
    return fails



def check_hook_check_subdirectory(root, out, hook):
    """hook-check.py on an application added with add_subdirectory, whose source lives outside
    that directory and whose ELF goes to its own output directory (the layout of a game built
    by an engine): it must find the link step, objects and ELF there.  The same layout built
    without the injection must fail."""
    src = out / 'subdir_src'
    (src / 'app').mkdir(parents=True)
    (src / 'app_build').mkdir()
    (src / 'app' / 'main.c').write_text(SAMPLE_C_ARGS)
    (src / 'app' / 'aux.c').write_text('int main(void) { return 0; }\n')
    (src / 'CMakeLists.txt').write_text(
        'cmake_minimum_required(VERSION 3.20)\nproject(hook_subdir C CXX)\n'
        'add_library(net INTERFACE)\nadd_library(sysmodule_stub INTERFACE)\nadd_library(fs_stub INTERFACE)\nadd_library(sysutil_game_stub INTERFACE)\nadd_subdirectory(app_build)\n')
    # A sibling named Game_aux is defined first: its link rule (..._LINKER__Game_aux_...) must not be
    # taken for Game's.  Game's ELF goes to a directory outside the build tree (absolute in build.ninja).
    elf_dir = out / 'outside_elf_dir'
    (src / 'app_build' / 'CMakeLists.txt').write_text(
        'add_executable(Game_aux ../app/aux.c)\n'
        'add_executable(Game ../app/main.c)\n'
        'add_executable(c++17 ../app/main.c)\n'
        'add_executable(app.de ../app/main.c)\n'
        'set_target_properties(Game PROPERTIES SUFFIX ".elf"\n'
        '    RUNTIME_OUTPUT_DIRECTORY "${GAME_ELF_DIR}/Release/Game")\n')
    hc = root / 'tools' / 'ps3dk-run' / 'hook-check.py'
    generators = (['Ninja'] if shutil.which('ninja') else []) + ['Unix Makefiles']
    fails = 0
    for gen in generators:
        for hooked in (True, False):
            build = out / f'subdir_build_{gen.split()[0].lower()}_{"hooked" if hooked else "plain"}'
            game_elf_dir = elf_dir / build.name
            args = ['cmake', '-S', str(src), '-B', str(build), '-G', gen, f'-DPS3DK_RUN_HOOK_DIR={hook}',
                    f'-DGAME_ELF_DIR={game_elf_dir}', '-DPS3DK_RUN_HOOK_TARGETS=Game;c++17;app.de']
            if hooked:
                args.append(f'-DCMAKE_PROJECT_INCLUDE={root}/tests/hardware/psgl-sample-boot/run-hook-inject.cmake')
            run(args)
            run(['cmake', '--build', str(build), '--parallel', '2'])
            elf = game_elf_dir / 'Release' / 'Game' / 'Game.elf'
            (elf.parent / 'Game.self').write_bytes(elf.read_bytes())  # stands in for the SELF
            r = subprocess.run([sys.executable, str(hc), str(build), 'Game', '__/app/main.c.o', '--nm', 'nm'],
                               capture_output=True, text=True)
            want_rc = 0 if hooked else 1
            ok = r.returncode == want_rc and (('HOOK PRESENT' in r.stdout) == hooked)
            what = 'hooked app in a subdirectory passes' if hooked else 'the same layout without the hook fails'
            print(f'{"PASS" if ok else "FAIL"} hook-check, {gen}: {what}: rc {r.returncode}, want {want_rc}')
            if not ok:
                print(r.stdout + r.stderr)
            fails += not ok
            if hooked and gen == 'Ninja':
                for name in ('c++17', 'app.de'):
                    r = subprocess.run([sys.executable, str(hc), str(build), name, '--nm', 'nm',
                                        '--self', str(build / 'app_build' / name)], capture_output=True, text=True)
                    ok = r.returncode == 0 and 'HOOK PRESENT' in r.stdout
                    print(f'{"PASS" if ok else "FAIL"} hook-check, Ninja rule for {name}')
                    if not ok:
                        print(r.stdout + r.stderr)
                    fails += not ok
    return fails


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    with tempfile.TemporaryDirectory() as tmp:
        sys.exit(1 if check(root, Path(tmp)) else 0)

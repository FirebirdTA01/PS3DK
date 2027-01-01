#!/usr/bin/env python3
"""Run the real artifact checker on fixtures and the repository's sample inputs."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import signal
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
GENERATOR = ROOT / 'scripts/gen-required-artifacts.sh'
MANIFEST = ROOT / 'cmake/ps3-required-artifacts.txt'
ROWS = 'ppu_stub ppu/lib/libfoo.a\nppu_stub ppu/lib/libbar.a\nspu_lib spu/lib/libbaz.a\n'
LINKS = '''target_link_libraries(probe PRIVATE foo "bar" "${PRIVATE_ARCHIVE}" ${OTHER_ARCHIVE})
ps3_add_spu_image(probe_spu NAME image LIBS baz)
'''
STUB = 'ps3_prx_stub_library(local_prx_stub EXPORTS exports.yml)\n'


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


def tree(path, samples, manifest=ROWS, archives=None):
    write(path / 'scripts/gen-required-artifacts.sh', GENERATOR.read_text())
    write(path / 'cmake/ps3-required-artifacts.txt', manifest)
    for name, text in samples.items():
        write(path / 'samples' / name / 'CMakeLists.txt', text)
    for subdir in ('ppu/lib', 'spu/lib'):
        (path / 'install' / subdir).mkdir(parents=True, exist_ok=True)
    for archive in archives if archives is not None else (
            'ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'spu/lib/libbaz.a'):
        write(path / 'install' / archive, '')


def check(bash, path, expected, message, env, mode='--check', timeout=120):
    command = [bash, (path / 'scripts/gen-required-artifacts.sh').as_posix(),
               (path / 'install').as_posix(), mode]
    write(path / ('command-' + mode.lstrip('-') + '.txt'), repr(command) + '\n')
    logfile = path / ('run-' + mode.lstrip('-') + '.log')
    # Files, rather than PIPE, avoid waiting indefinitely on inherited pipe
    # handles when a Windows shell descendant survives a timeout.
    with logfile.open('wb') as log:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=log,
                                   stderr=subprocess.STDOUT, env=env,
                                   start_new_session=(os.name != 'nt'))
        try:
            result = process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            if os.name == 'nt':
                subprocess.run(['taskkill', '/PID', str(process.pid), '/T', '/F'], check=True)
            else:
                os.killpg(process.pid, signal.SIGKILL)
            process.wait()
            raise AssertionError(f'{path.name}: timed out; see {logfile}')
    output = logfile.read_text(encoding='utf-8', errors='replace')
    if result != expected or message not in output:
        raise AssertionError(f'{path.name}: rc={result}, expected {expected} and {message!r}\n{output}')
    print(f'PASS {path.name} {mode} rc={result}: {message}', flush=True)
    return output


def run(bash, work):
    env = dict(os.environ)
    # Native Windows Python needs the Git Bash utilities ahead of Windows
    # find/sort; --bash must name Git's usr/bin/bash.exe on that host.
    env['PATH'] = str(Path(bash).parent) + os.pathsep + env.get('PATH', '')
    passed = failed = 0

    def case(name, samples, expected=0, message='manifest covers all 3',
             manifest=ROWS, archives=None, split=False):
        nonlocal passed, failed
        path = work / name
        tree(path, samples, manifest, archives)
        local_env = dict(env)
        if split:
            # Deterministically reproduce xargs batches where one input has
            # no generated-stub declaration. Do not hide any child status.
            xargs = shutil.which('xargs', path=env['PATH'])
            if not xargs:
                raise RuntimeError('xargs unavailable')
            wrapper = path / 'bin/xargs'
            write(wrapper, '#!/usr/bin/env bash\nexec ' + shlex.quote(Path(xargs).as_posix()) + ' -n 1 "$@"\n')
            wrapper.chmod(0o755)
            local_env['PATH'] = str(wrapper.parent) + os.pathsep + env['PATH']
        try:
            check(bash, path, expected, message, local_env)
            passed += 1
        except AssertionError as error:
            print(f'FAIL {error}', flush=True)
            failed += 1

    case('quoted-variables-and-literals', {'one': LINKS + STUB})
    case('no-generated-stubs', {'one': LINKS})
    case('split-no-match-batch', {'one': LINKS, 'two': STUB}, split=True)
    case('generated-stub-excluded', {'one': LINKS + STUB +
         'target_link_libraries(probe PRIVATE local_prx_stub)\n'})
    # a per-ABI stub name built in a foreach: matched verbatim with its variable, as the link token is
    case('generated-stub-with-variable', {'one': LINKS +
         'ps3_prx_stub_library(local_prx_stub${_sfx} EXPORTS exports.yml ABI ${_abi})\n'
         'target_link_libraries(probe PRIVATE local_prx_stub${_sfx})\n'})
    case('missing-literal', {'one': LINKS + STUB}, 1, 'ppu/lib/libbar.a',
         archives=['ppu/lib/libfoo.a', 'spu/lib/libbaz.a'])
    # Leave another archive on each side so a zero-row floor cannot mask the diagnostic.
    both = LINKS.replace('LIBS baz', 'LIBS baz foo')
    case('spu-cannot-supply-ppu', {'one': LINKS}, 1, 'ppu/lib/libbar.a',
         archives=['ppu/lib/libfoo.a', 'spu/lib/libbar.a', 'spu/lib/libbaz.a'])
    case('ppu-cannot-supply-spu', {'one': both}, 1, 'spu/lib/libfoo.a')
    alias = ROWS.replace('ppu_stub ppu/lib/libfoo.a', 'alias ppu/lib/libfoo.a libbar.a')
    case('ppu-alias-cannot-supply-spu', {'one': both}, 1, 'spu/lib/libfoo.a',
         manifest=alias)
    case('ppu-alias-cannot-hide-spu-row', {'one': both}, 1, 'spu_lib spu/lib/libfoo.a',
         manifest=alias, archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a',
                                   'spu/lib/libbaz.a', 'spu/lib/libfoo.a'])
    job = 'ps3_add_spu_image(job\n    # fixed address (no -fpic)\n    LIBS spurs_job)\n'
    case('comment-before-spu-libs', {'one': LINKS + job}, 1, 'spu_lib spu/lib/libspurs_job.a',
         manifest=ROWS + 'optional spu/lib/libspurs_job.a shipped-for-user-code\n',
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'spu/lib/libbaz.a',
                   'spu/lib/libspurs_job.a'])
    # A ")" inside a CMake comment must not end the PPU target_link_libraries
    # call: the library after the comment is still a required link.
    case('comment-before-ppu-libs', {'one': LINKS +
         'target_link_libraries(probe PRIVATE\n'
         '    # uses the ( maths ) library\n'
         '    extra)\n'},
         1, 'ppu/lib/libextra.a',
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'spu/lib/libbaz.a'])
    # A "#" inside a double-quoted argument is not a comment: the library
    # after it on the same line is still found.
    case('hash-inside-quotes-ppu-libs', {'one': LINKS +
         'target_link_libraries(probe PRIVATE "#not-a-comment" quoted)\n'},
         1, 'ppu/lib/libquoted.a',
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'spu/lib/libbaz.a'])
    # An escaped quote does not end the quoted argument, and a quoted argument
    # may go on in the next line: the "#" in both is still not a comment.
    case('hash-after-escaped-quote', {'one': LINKS +
         'target_link_libraries(probe PRIVATE "${LIB}\\"#a" extra)\n'},
         1, 'ppu/lib/libextra.a',
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'spu/lib/libbaz.a'])
    case('hash-in-multiline-quotes', {'one': LINKS +
         'target_link_libraries(probe PRIVATE "${LIB}\n#a" extra)\n'},
         1, 'ppu/lib/libextra.a',
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'spu/lib/libbaz.a'])
    # The SPU scan follows the same rules for quotes and comments.
    case('hash-inside-quotes-spu-source', {'one': LINKS +
         'ps3_add_spu_image(two NAME two SOURCES "file#part.c" LIBS extra)\n'},
         1, 'spu/lib/libextra.a',
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'spu/lib/libbaz.a'])
    # An open quote in one file must not reach into the next one.
    case('open-quote-stays-in-its-file', {'a': 'message("open\n', 'b': LINKS +
         'target_link_libraries(probe PRIVATE # a ) here\n    extra)\n'},
         1, 'ppu/lib/libextra.a',
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'spu/lib/libbaz.a'])
    case('ppu-portlib-cannot-supply-spu', {'one': LINKS.replace('LIBS baz', 'LIBS baz extra')},
         1, 'spu/lib/libextra.a', archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a',
                                           'spu/lib/libbaz.a', 'portlibs/ppu/lib/libextra.a'])
    case('processor-specific-paths', {'one': LINKS.replace('foo "bar"', 'foo "bar" extra') +
         'ps3_add_spu_image(other LIBS math)\n'},
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a', 'portlibs/ppu/lib/libextra.a',
                   'spu/lib/libbaz.a', 'spu/spu-elf/lib/libmath.a'])
    case('uncovered-literal', {'one': LINKS + STUB}, 1, 'MANIFEST INCOMPLETE',
         manifest=ROWS.replace('ppu_stub ppu/lib/libbar.a\n', ''))
    case('zero-ppu-floor', {'one': LINKS + STUB}, 1, 'PPU scanner produced 0 rows',
         archives=['spu/lib/libbaz.a'])
    case('zero-spu-floor', {'one': LINKS + STUB}, 1, 'SPU scanner produced 0 rows',
         archives=['ppu/lib/libfoo.a', 'ppu/lib/libbar.a'])

    # The repo check is seeded from committed promises, NOT scanner output.
    # Empty files test coverage only: the real packager validates actual bytes.
    repo = work / 'repository-samples'
    samples = {p.parent.relative_to(ROOT / 'samples').as_posix(): p.read_text()
               for p in (ROOT / 'samples').rglob('CMakeLists.txt')}
    manifest = MANIFEST.read_text()
    archives = []
    for line in manifest.splitlines():
        words = line.split()
        if len(words) >= 2 and not line.lstrip().startswith('#') and words[1].endswith('.a'):
            item = Path(words[1])
            if item.is_absolute() or '..' in item.parts:
                raise AssertionError('unsafe manifest path: ' + words[1])
            archives.append(words[1])
    # Each processor has its own newlib sysroot outside the SDK manifest.
    archives.append('ppu/powerpc64-ps3-elf/lib/libm.a')
    archives.append('spu/spu-elf/lib/libm.a')
    tree(repo, samples, manifest, archives)
    try:
        check(bash, repo, 0, 'manifest covers all ', env, timeout=600)
        passed += 1
    except AssertionError as error:
        print(f'FAIL {error}', flush=True)
        failed += 1
    print(f'required-artifacts: {passed} passed, {failed} failed', flush=True)
    return 1 if failed else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bash', default=shutil.which('bash'))
    parser.add_argument('--output', type=Path, help='retain a new fixture/evidence directory')
    args = parser.parse_args()
    if not args.bash:
        parser.error('bash is required')
    bash = str(Path(args.bash).resolve())
    if args.output:
        work = args.output.resolve()
        work.mkdir(parents=True, exist_ok=False)
        return run(bash, work)
    with tempfile.TemporaryDirectory(prefix='required artifacts ') as directory:
        return run(bash, Path(directory))


if __name__ == '__main__':
    raise SystemExit(main())

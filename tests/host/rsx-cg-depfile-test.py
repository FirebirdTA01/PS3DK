#!/usr/bin/env python3
"""Exercise the compiler's actual includes and the program built by ps3-self.cmake."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SHADER = '''#include <outer.cginc>
#if 0
#include "inactive.h"
#endif
float4 main(float4 c : COLOR0) : COLOR0 { return c * SCALE; }
'''
OUTER = '#line 50 "diagnostic.cg"\n#include "deep/values.h"\n'


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8')


def run(*args, fail=False):
    result = subprocess.run(args, capture_output=True)
    if (result.returncode == 0) == fail:
        raise AssertionError(f'{args} returned {result.returncode}\n'
                             + (result.stdout + result.stderr).decode(errors='replace'))
    return result


class Shader(unittest.TestCase):
    def setUp(self):
        # The installed older MinGW compiler cannot resolve non-ASCII includes.
        prefix = 'cg test '
        if os.name == 'nt' and self._testMethodName not in ('test_older_compiler', 'test_nmake'):
            prefix = 'cg M\u00fcller test '
        tmp = tempfile.TemporaryDirectory(prefix=prefix)
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.src = self.root / 'one.fcg'
        self.inc = self.root / 'include dir'
        self.outer = self.inc / 'outer.cginc'
        self.inner = self.inc / 'deep/values.h'
        self.out = self.root / 'result file.fpo'
        self.dep = self.root / 'result file.d'
        write(self.src, SHADER)
        write(self.outer, OUTER)
        write(self.inner, '#define SCALE 2.0\n')

    def compile(self, *args, fail=False, emit='--emit-container'):
        return run(compiler, '-p', 'sce_fp_rsx', '-I', self.inc, *args,
                   emit, self.out, self.src, fail=fail)

    def test_dependencies_and_bytes(self):
        for emit in ('--emit-container', '--emit-cgb-container'):
            plain = self.compile(emit=emit)
            data = self.out.read_bytes()
            new = self.compile('--depfile', self.dep, emit=emit)
            self.assertEqual(self.out.read_bytes(), data)
            self.assertEqual((new.stdout, new.stderr), (plain.stdout, plain.stderr))
            names = [p.as_posix().replace(' ', '\\ ') for p in
                     (self.out, self.src, self.outer, self.inner)]
            self.assertEqual(self.dep.read_text(encoding='utf-8'), names[0] + ': ' + ' '.join(names[1:]) + '\n')

    def test_empty_includes(self):
        header = self.inc / 'empty.h'
        # The nested include also exercises a read beyond the first 8 KiB.
        write(self.outer, ' ' * 8192 + '#include "empty.h"\n')
        for profile, semantic in [('sce_fp_rsx', 'COLOR'), ('sce_vp_rsx', 'POSITION')]:
            def emit(include, *flags):
                write(self.src, '#define A 2.0\n' + include + '#define B 0.25\n'
                      f'float4 main(float4 p : TEXCOORD0) : {semantic} {{ return p * A + B; }}\n')
                self.out.unlink(missing_ok=True)
                self.dep.unlink(missing_ok=True)
                run(compiler, '-p', profile, '-I', self.inc, *flags, '--depfile', self.dep,
                    '--emit-container', self.out, self.src)
                return self.out.read_bytes()

            plain = emit('')
            self.assertTrue(plain)
            for operand, content, flags in [
                ('"empty.h"', b'', []),
                ('<empty.h>', b'', []),
                ('"outer.cginc"', b'', []),
                ('"empty.h"', b' \t\n', []),
                ('"empty.h"', b'/* comment */', []),
                ('"empty.h"', b'\xef\xbb\xbf', ['--extension=bom']),
                ('"empty.h"', b'\xff\xfe', ['--extension=utf16']),
                ('"empty.h"', b'\xfe\xff', ['--extension=utf16']),
            ]:
                with self.subTest(profile=profile, operand=operand, content=content):
                    header.write_bytes(content)
                    self.assertEqual(emit(f'#include {operand}\n' * 2, *flags), plain)
                    rule = self.dep.read_text(encoding='utf-8')
                    self.assertEqual(rule.count(header.as_posix().replace(' ', '\\ ')), 1, rule)

    def test_after_empty_include(self):
        write(self.inner, '')
        write(self.outer, '#include "deep/values.h"\n')
        write(self.src, '#include <outer.cginc>\n\nfloat4 main() : COLOR { return unknown; }\n')
        result = self.compile(fail=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b'one.fcg:3:', result.stderr)
        self.assertIn(b'unknown', result.stderr)

    def check_include_failure(self, name, message):
        write(self.src, f'#include "{name}"\nfloat4 main() : COLOR {{ return 1; }}\n')
        result = self.compile('--depfile', self.dep, fail=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn(message, result.stderr)
        self.assertIn(name.encode(), result.stderr)
        self.assertFalse(self.out.exists())
        self.assertFalse(self.dep.exists())

    def test_bad_include(self):
        self.check_include_failure('missing.h', b'Cannot find include file:')
        (self.inc / 'folder.h').mkdir()
        # A directory can fail at open on Windows and at read on Linux.
        self.check_include_failure('folder.h', b'Failed to open file:' if os.name == 'nt'
                                   else b'Failed to read include file:')

    @unittest.skipIf(os.name == 'nt', 'POSIX file modes')
    def test_unreadable_include(self):
        write(self.inner, '')
        self.inner.chmod(0)
        self.addCleanup(self.inner.chmod, 0o600)
        if os.access(self.inner, os.R_OK):
            self.skipTest('this user can read mode 000')
        self.check_include_failure('deep/values.h', b'Failed to open file:')

    def test_special_characters(self):
        # Use a literal backslash on Unix and native path separators on Windows.
        name = 'a #$' + ('\\b' if os.name != 'nt' else 'b') + '.h'
        write(self.outer, f'#include "{name}"\n')
        write(self.inc / name, '#define SCALE 1.0\n')
        self.out = self.root / 'out #$.fpo'
        self.compile('--depfile', self.dep)
        rule = self.dep.read_text(encoding='utf-8')
        self.assertIn(r'out\ \#$$.fpo: ', rule)
        self.assertTrue(rule.endswith(r'/a\ \#$$' + name[4:] + '\n'), rule)

    @unittest.skipIf(os.name == 'nt', 'GNU Make and literal backslashes in names')
    def test_depfile_readers(self):
        # Read the compiler's own depfile, before CMake rewrites it.
        name = r'a #$\b\ c.h'
        write(self.outer, f'#include "{name}"\n')
        write(self.inc / name, '#define SCALE 1.0\n')
        self.out = self.root / 'out.fpo'
        self.dep = self.root / 'out.d'
        write(self.root / 'build.ninja', '''rule shader
  command = "$compiler" -p sce_fp_rsx -I "include dir" --depfile out.d --emit-container out.fpo one.fcg
  depfile = out.d
build out.fpo: shader one.fcg
  compiler = ''' + str(compiler) + '\n')
        write(self.root / 'Makefile', 'include out.d\nout.fpo:\n\t@exit 1\n')
        run('ninja', '-C', self.root)
        before = self.out.read_bytes()
        run('make', '-C', self.root, '-q', 'out.fpo')
        self.assertIn(b'no work to do', run('ninja', '-C', self.root, '-n').stdout)
        write(self.inc / name, '#define SCALE 3.0\n')
        self.assertEqual(run('make', '-C', self.root, '-q', 'out.fpo', fail=True).returncode, 1)
        run('ninja', '-C', self.root)
        self.assertNotEqual(before, self.out.read_bytes())

    def test_interrupted_compile(self):
        marker = self.dep.with_suffix('.d.tmp') / 'rule'
        write(marker, 'left by another compile')
        other = self.dep.with_suffix('.d.tmp0') / 'rule'
        write(other, 'untouched')
        self.compile('--depfile', self.dep)
        self.assertEqual(other.read_text(), 'untouched')
        self.assertIn('values.h', self.dep.read_text(encoding='utf-8'))
        self.assertEqual(marker.read_text(), 'left by another compile')

    @unittest.skipUnless(os.name == 'nt', 'Windows open file prevents rename')
    def test_locked_depfile(self):
        write(self.dep, 'previous rule')
        with self.dep.open('rb'):
            result = self.compile('--depfile', self.dep, fail=True)
            self.assertIn(b'depfile', result.stderr)
        self.assertFalse(self.out.exists())
        self.assertEqual(self.dep.read_text(), 'previous rule')

    @unittest.skipIf(os.name == 'nt', 'literal Unix backslashes')
    def test_ambiguous_names(self):
        for name in ('trailing\\', r'a\#b.h'):
            self.out = self.root / name
            self.compile()
            old = self.out.read_bytes()
            result = self.compile('--depfile', self.dep, fail=True)
            self.assertIn(b'backslash', result.stderr)
            self.assertEqual(self.out.read_bytes(), old)
            self.assertFalse(self.dep.exists())

    @unittest.skipIf(os.name == 'nt', 'requires a Unix file size limit')
    def test_short_write(self):
        import resource
        import signal

        def limit():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (128, 128))

        # Relative names keep the rule below the limit. The shader exceeds it.
        write(self.dep, 'old rule')
        result = subprocess.run([compiler, '-p', 'sce_fp_rsx', '-I', self.inc.name,
                                 '--depfile', self.dep.name, '--emit-container', self.out.name,
                                 self.src.name], cwd=self.root, preexec_fn=limit, capture_output=True)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(b'write failed', result.stderr)
        self.assertFalse(self.out.exists())
        self.assertEqual(self.dep.read_text(), 'old rule')

    def test_missing_include(self):
        self.inner.unlink()
        for old in (None, b'previous complete rule\n'):
            if old:
                self.dep.write_bytes(old)
            result = self.compile('--depfile', self.dep, fail=True)
            self.assertIn(b'values.h', result.stderr)
            self.assertEqual(self.dep.read_bytes() if self.dep.exists() else None, old)
            self.assertFalse(self.out.exists())

    def test_refusals(self):
        for conflict in (self.src, self.outer, self.inner, self.out):
            self.assertIn(b'depfile', self.compile('--depfile', conflict, fail=True).stderr)
        self.assertEqual(self.src.read_text(), SHADER)
        self.assertEqual(self.inner.read_text(), '#define SCALE 2.0\n')
        self.assertFalse(self.out.exists())
        self.compile('--depfile', self.dep, '--depfile', self.dep, fail=True)
        self.compile('--depfile', self.root / 'no folder/file.d', fail=True)
        run(compiler, '--depfile', self.dep, self.src, fail=True)
        self.assertFalse(self.dep.exists())
        self.out = self.root / 'missing/dir/out.fpo'
        self.compile('--depfile', self.dep, fail=True)
        self.assertFalse(self.dep.exists())
        self.assertFalse(list(self.root.glob('*.d.tmp*')))

    def project(self, generator, tool, legacy=False, nmake_unicode=False):
        build = self.root / generator
        args = []
        if os.name == 'nt':
            args.append('-DCMAKE_TOOLCHAIN_FILE=' + (ROOT / 'cmake/ps3-ppu-toolchain.cmake').as_posix())
        else:
            # Only the embedding tool needs a stand-in for a native host build.
            bin2s = self.root / 'bin2s'
            write(bin2s, '''#!/bin/sh
echo '.section .rodata'
name=$(basename "$3" | tr . _)
echo ".globl $name"
echo "$name:"
echo ".incbin \\"$3\\""
echo '.section .note.GNU-stack,"",%progbits'
''')
            bin2s.chmod(0o755)
            args += ['-D_PS3_SELF_TOOLS_PROBED=TRUE', '-DPS3_TOOL_bin2s=' + str(bin2s)]
        write(self.root / 'CMakeLists.txt', '''cmake_minimum_required(VERSION 3.16)
project(headers C ASM)
set(_PS3_SELF_SDK_INSTALL_PROBED TRUE)
include("${helper}")
add_subdirectory(sub)
''')
        write(self.root / 'sub/CMakeLists.txt', '''add_executable(app main.c)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/app-path" CONTENT "$<TARGET_FILE:app>")
ps3_add_cg_shader_rsxcgc(app ../one.fcg FLAGS -I "${CMAKE_CURRENT_SOURCE_DIR}/../include dir")
ps3_add_cg_shader_rsxcgc(app other.fcg)
''')
        write(self.root / 'sub/main.c', '''extern const unsigned char one_fpo[], other_fpo[];
int main(void) { return one_fpo[0] + other_fpo[0]; }
''')
        write(self.root / 'sub/other.fcg', 'float4 main(float4 c:COLOR0):COLOR0 {return c;}\n')
        configure = ['cmake', '-Werror=dev', '-G', generator, '-S', self.root, '-B', build,
                     '-Dhelper=' + helper.as_posix(), '-DPS3_TOOL_rsxcgc=' + tool.as_posix(), *args]
        configured = run(*configure)
        warning = b'Changed includes'
        self.assertEqual(configured.stderr.count(warning), int(legacy), configured.stderr)
        shader = build / 'sub/shaders/one.fpo'
        other = shader.with_name('other.fpo')
        app = Path((build / 'sub/app-path').read_text(encoding='utf-8'))

        def make():
            run('cmake', '--build', build, '--parallel', '1')
            # NMake can reassemble and relink under non-ASCII paths even
            # without shader depfiles. Still check the actual embedded bytes.
            tracked = (shader, other) if nmake_unicode else (shader, other, app)
            return [f.stat().st_mtime_ns for f in tracked]

        original = make()
        before = shader.read_bytes()
        self.assertIn(before, app.read_bytes())
        self.assertEqual(make(), original)
        if legacy:
            self.assertFalse(list(build.rglob('*.fpo.d')))
            write(self.src, ' #  include "other.fcg"\n')
            write(self.root / 'sub/other.fcg', '#include "more.cginc"\n')
            self.assertEqual(run(*configure).stderr.count(warning), 1)
            write(self.src, '// no includes\n')
            write(self.root / 'sub/other.fcg', '// no includes\n')
            self.assertNotIn(warning, run(*configure).stderr)
            return
        write(self.inner, '#define SCALE 3.0\n')
        after = make()
        self.assertNotEqual(before, shader.read_bytes(), 'nested header did not rebuild the shader')
        self.assertIn(shader.read_bytes(), app.read_bytes())
        self.assertEqual(original[1], after[1], 'unrelated shader rebuilt')
        self.assertEqual(make(), after)
        write(self.outer, '#define SCALE 4.0\n')
        self.inner.unlink()
        previous = shader.read_bytes()
        direct = make()
        self.assertNotEqual(previous, shader.read_bytes(), 'direct include did not rebuild the shader')
        self.assertIn(shader.read_bytes(), app.read_bytes())
        self.assertEqual(original[1], direct[1])
        if nmake_unicode or ('Makefiles' in generator and
                             run('cmake', '--version').stdout.startswith(b'cmake version 3.')):
            # The removed dependency can linger until reconfiguration.
            repeated = make()
            self.assertEqual(repeated[1], direct[1])
            self.assertIn(shader.read_bytes(), app.read_bytes())
            run(*configure)
            direct = make()
        self.assertEqual(make(), direct)

    def test_ninja(self):
        self.project('Ninja', compiler)

    @unittest.skipIf(os.name == 'nt', 'Unix Makefiles')
    def test_make(self):
        self.project('Unix Makefiles', compiler)

    @unittest.skipUnless(os.name == 'nt' and shutil.which('nmake'), 'requires NMake')
    def test_nmake(self):
        self.project('NMake Makefiles', compiler)

    @unittest.skipUnless(os.name == 'nt' and shutil.which('nmake'), 'requires NMake')
    def test_nmake_unicode(self):
        self.project('NMake Makefiles', compiler, nmake_unicode=True)

    def test_older_compiler(self):
        old = legacy
        if not old:
            if os.name == 'nt':
                self.skipTest('supply --legacy to test an older installed compiler')
            old = self.root / 'old compiler'
            write(old, '''#!/bin/sh
for arg; do
    case "$arg" in
        --help) echo 'usage: old compiler'; exit 0;;
        --depfile) exit 1;;
    esac
done
exec "''' + str(compiler) + '''" "$@"
''')
            old.chmod(0o755)
        self.project('Ninja', old, legacy=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--rsxcg', type=Path, required=True)
    parser.add_argument('--legacy', type=Path)
    parser.add_argument('--helper', type=Path, default=ROOT / 'cmake/ps3-self.cmake')
    opts, tests = parser.parse_known_args()
    compiler, helper = opts.rsxcg.resolve(), opts.helper.resolve()
    legacy = opts.legacy.resolve() if opts.legacy else None
    unittest.main(argv=[__file__, *tests], verbosity=2)

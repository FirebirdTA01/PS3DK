#!/usr/bin/env python3
"""Compare the two host builds from one checkout, including their diagnostics."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
BASE = 'tools/rsx-cg-compiler/tests/shaders'
COMPACT = 'tests/regression/psgl-cg-create-program'


def focus():
    # Each tuple gives the source, extra arguments and expected status.
    for stem in ('fp_mrt_resource_f', 'fp_depth_export_f', 'fp_static_float_loop_f',
                 'fp_inline_loop_f', 'fp_discard_and_f', 'fp_div_literal_recip_f',
                 'fp_array_uniform_half4_f', 'fp_include_closed_macro_f',
                 'vp_array_uniform_dyn_arith_v', 'vp_tex_lod_construct_v'):
        yield f'{BASE}/{stem}.cg', (), 0
    for stem in ('bom_nested_include_f', 'bom_only_include_f', 'utf16le_include_f'):
        path = f'{BASE}/extensions/{stem}.cg'
        yield path, (), 1
        yield path, ('--extension=utf16' if stem.startswith('utf16') else '--extension=bom',), 0
    for stem in ('vertex', 'tint'):
        yield f'{COMPACT}/{stem}.cg', (), 0
    yield f'{BASE}/fp_paren_macro_emptyparens_refuse_f.cg', (), 1
    yield f'{BASE}/extensions/empty_include_control_f.cg', ('-e', 'absent_entry'), 1
    yield f'{BASE}/extensions/empty_include_control_f.cg', (), 0


def profile(path):
    return 'sce_vp_rsx' if path.endswith(('_v.cg', '.vcg', '/vertex.cg')) else 'sce_fp_rsx'


def size_and_depth(path):
    data = (ROOT / path).read_bytes().replace(b'\r\n', b'\n')
    code = re.sub(rb'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', b'', data, flags=re.S)
    depth = peak = 0
    for token in re.findall(rb'[][(){}]', code):
        depth = max(0, depth + (1 if token in b'([{' else -1))
        peak = max(peak, depth)
    return len(data), peak


def cases():
    files = subprocess.check_output(['git', 'ls-files', '-z', '--', BASE, COMPACT], cwd=ROOT)
    tracked = {p for p in files.decode().split('\0') if p.endswith(('.cg', '.fcg', '.vcg'))}
    jobs = {}

    def add(path, flags=(), expected=None):
        if path not in tracked:
            raise ValueError(f'missing tracked shader {path}')
        emit = '--emit-cgb-container' if path.startswith(COMPACT + '/') else '--emit-container'
        key = ' '.join((path, *flags))
        jobs.setdefault(key, (path, flags, emit, expected))

    for case in focus():
        add(*case)
    sizes = {p: size_and_depth(p) for p in tracked if p.startswith(BASE + '/')}
    # Five largest and five deepest distinct files per stage, with stable ties.
    hard = set()
    for stage in ('sce_fp_rsx', 'sce_vp_rsx'):
        for metric in (0, 1):
            pool = [p for p in sizes if profile(p) == stage and p not in hard]
            hard.update(sorted(pool, key=lambda p: (-sizes[p][metric], p))[:5])
    if len(hard) != 20:
        raise ValueError(f'only {len(hard)} stress cases')
    for path in sorted(hard):
        add(path)
    # Bound the run as the corpus grows. New paths enter by the same rule.
    for path in sorted(sizes, key=lambda p: hashlib.sha256(p.encode()).digest()):
        if len(jobs) >= 200:
            break
        add(path)
    if len(jobs) != 200:
        raise ValueError(f'expected 200 jobs, got {len(jobs)}')
    return jobs


def normalize(data, root=ROOT):
    text = data.decode('utf-8', errors='surrogateescape').replace('\r\n', '\n')

    def location(match):
        path = match[1].replace('\\', '/')
        prefix = root.as_posix() + '/'
        if path.startswith(prefix):
            path = path[len(prefix):]
        return path if path.startswith((BASE + '/', COMPACT + '/')) else match[1]

    return re.sub(r'^(.+?)(?=:\d+:\d+: )', location, text, flags=re.M)


def record(case, status, data, stdout, stderr):
    if status not in (0, 1):
        raise ValueError(f'{case}: unexpected exit {status}')
    if status == 0 and not data:
        raise ValueError(f'{case}: no program on success')
    if status == 1 and data is not None:
        raise ValueError(f'{case}: refusal left an output')
    return dict(status=status, sha256=hashlib.sha256(data).hexdigest() if data else None,
                stdout=normalize(stdout), stderr=normalize(stderr))


def run(compiler, destination):
    deadline = time.monotonic() + 150
    rows = {}
    with tempfile.TemporaryDirectory() as tmp:
        for name, (path, flags, emit, expected) in cases().items():
            output = Path(tmp) / 'shader.bin'
            output.unlink(missing_ok=True)
            args = [compiler, '-p', profile(path), '-I', BASE, '-I', BASE + '/extensions',
                    *flags, emit, output, path]
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise ValueError(f'{name}: exceeded 150 s total')
            try:
                p = subprocess.run(args, cwd=ROOT, capture_output=True, timeout=min(15, remaining))
            except subprocess.TimeoutExpired as exc:
                raise ValueError(f'{name}: exceeded case or total budget') from exc
            data = output.read_bytes() if output.exists() else None
            rows[name] = record(name, p.returncode, data, p.stdout, p.stderr)
            if expected is not None and p.returncode != expected:
                raise ValueError(f'{name}: expected exit {expected}, got {p.returncode}: {p.stderr!r}')
    destination.write_text(json.dumps(rows, sort_keys=True), encoding='utf-8')
    print(f'{len(rows)} comparisons recorded, {sum(r["status"] for r in rows.values())} refusals')


def compare(linux, windows, names):
    if not linux or not windows:
        raise ValueError('empty result')
    for host, rows in [('Linux', linux), ('Windows', windows)]:
        if set(rows) != names:
            raise ValueError(f'{host}: missing {sorted(names - set(rows))}, extra {sorted(set(rows) - names)}')
    for name in sorted(names):
        for field in ('status', 'sha256', 'stdout', 'stderr'):
            a, b = linux[name][field], windows[name][field]
            if a != b:
                raise ValueError(f'{name}: {field} differs, Linux {a!r}, Windows {b!r}')


def self_test():
    path = BASE + '/file.cg'
    msg = f'{path}:7:2: error: x\\y\n'
    native = (ROOT / path).as_posix().replace('/', '\\') + ':7:2: error: x\\y\r\n'
    if normalize(native.encode()) != msg:
        raise AssertionError('path or CRLF handling')
    good = record('good', 0, b'ab', b'ok\n', b'')
    bad = record('bad', 1, None, b'', msg.encode())
    rows = {'good': good, 'bad': bad}
    compare(rows, rows, set(rows))

    def reject(fn, *args):
        try:
            fn(*args)
        except ValueError:
            return
        raise AssertionError(f'{fn.__name__} accepted a broken control: {args!r}')

    reject(compare, {}, {}, set())
    reject(compare, rows, {'bad': bad}, set(rows))
    reject(compare, rows, dict(rows, extra=good), set(rows))
    reject(compare, rows, dict(rows, good=record('good', 0, b'ac', b'ok\n', b'')), set(rows))
    reject(compare, rows, dict(rows, good=dict(good, status=1)), set(rows))
    for change in (msg.replace(':7:', ':8:'), msg.replace('file.cg', 'other.cg'), msg.replace('x\\y', 'x/y')):
        reject(compare, rows, dict(rows, bad=record('bad', 1, None, b'', change.encode())), set(rows))
    reject(record, 'crash', 2, None, b'', b'')
    reject(record, 'missing', 0, None, b'', b'')
    reject(record, 'unwanted', 1, b'', b'', b'')
    print('comparison self-test passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    runner = commands.add_parser('run')
    runner.add_argument('compiler', type=Path)
    runner.add_argument('output', type=Path)
    runner.add_argument('--self-test', action='store_true')
    check = commands.add_parser('compare')
    check.add_argument('linux', type=Path)
    check.add_argument('windows', type=Path)
    args = parser.parse_args()
    if args.command == 'run':
        if args.self_test:
            self_test()
        run(args.compiler.resolve(), args.output)
    else:
        names = set(cases())
        compare(json.loads(args.linux.read_text(encoding='utf-8')),
                json.loads(args.windows.read_text(encoding='utf-8')), names)
        print(f'{len(names)} shader jobs match')


if __name__ == '__main__':
    main()

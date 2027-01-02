#!/usr/bin/env python3
"""Exercise the Windows packager's timestamp and archive commands on small trees."""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import time
import zipfile

root = Path(__file__).resolve().parents[2]
script = (root / 'scripts/package-windows-release.sh').read_text()
start = script.index('stamp=$(( $(git ')
split = script.index('\n', script.index('say "staged mtimes', start))
end = script.index('# The contract is zero symlink entries', split)
commit = 1767312000  # 2026-01-02 00:00:00 UTC
stamp = commit - 86400
entries = ['sdk/', 'sdk/bin/', 'sdk/bin/tool.exe', 'sdk/empty/', 'sdk/z.txt', 'sdk/A file.txt']


def stage(out, order):
    for name in order:
        path = out / name
        if name.endswith('/'):
            path.mkdir(parents=True, exist_ok=True)
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
    env = dict(os.environ, OUTPUT_DIR=str(out), STAGE_NAME='sdk', PS3_TOOLCHAIN_ROOT=str(root))
    clock = 'git() { echo ' + str(commit) + '; }; say() { :; };\n'
    subprocess.run(['bash', '-ec', clock + script[start:split]], env=env, check=True)
    assert all(int((out / name).stat().st_mtime) == stamp for name in entries)
    return env


def archive(env, zone, name):
    subprocess.run(['bash', '-eo', 'pipefail', '-c', script[split:end]],
                   env=dict(env, TZ=zone), check=True)
    out = Path(env['OUTPUT_DIR'])
    path = (out / 'sdk.zip').rename(out / name)
    with zipfile.ZipFile(path) as z:
        print(name, len(z.infolist()), 'entries', hashlib.sha256(path.read_bytes()).hexdigest())
        assert sorted(z.namelist()) == sorted(entries)
    return path


with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    env = stage(out, entries)
    first = archive(env, 'UTC', 'first.zip')
    for path in (out / 'sdk').rglob('*'):
        if path.is_file():
            path.read_bytes()
        # Force a distinct access time even on noatime mounts and fast test runs.
        os.utime(path, (commit + 3600, stamp))
    second = archive(env, 'UTC', 'reread.zip')
    other = stage(out / 'other', reversed(entries))
    third = archive(other, 'Etc/GMT+12', 'reverse.zip')
    assert first.read_bytes() == second.read_bytes(), 'reading the staged tree changed the zip'
    print('PASS same bytes after reading the tree')
    assert first.read_bytes() == third.read_bytes(), 'creation order or build zone changed the zip'
    with zipfile.ZipFile(first) as z:
        assert z.namelist() == sorted(entries)
        assert all(i.date_time == time.gmtime(stamp)[:6] for i in z.infolist())
    print('PASS sorted files and folders, including the empty folder')

    for zone, offset in [('UTC', 0), ('Etc/GMT+12', -12), ('Etc/GMT-14', 14)]:
        dest = out / zone
        dest.mkdir(parents=True)
        subprocess.run(['unzip', '-q', first, '-d', dest], env=dict(env, TZ=zone), check=True)
        assert (dest / 'sdk/empty').is_dir()
        for name in entries:
            if name.endswith('/'):
                continue
            assert (dest / name).read_bytes() == name.encode()
            mtime = int((dest / name).stat().st_mtime)
            assert mtime == stamp - offset * 3600 and mtime < commit, (zone, name, mtime)
        print('PASS', zone, 'extracted mtime', time.strftime('%FT%TZ', time.gmtime(mtime)))

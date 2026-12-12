#!/usr/bin/env python3
"""PSL1GHT io/kb.h: KbLed and KbMkey take both member spellings.

PSL1GHT samples use the flat members (led.leds, led.num_lock, mkey.l_ctrl);
other PSL1GHT code uses the header's own names (led._KbLedU._KbLedS.num_lock,
mkey._KbMkeyU.mkeys). patches/psl1ght/0016 must keep both compiling, as C11
and as C++17, and both spellings must name the same 4 bytes.

usage: psl1ght-kb-union-test.py --kb-h <pinned PSL1GHT ppu/include/io/kb.h>
                                [--patch <0016 patch>] [--cc gcc] [--cxx g++]
Exit 0: all cases pass. Exit 1: a case failed. Exit 2: bad input/tool missing.
"""
import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_PATCH = ROOT / 'patches/psl1ght/0016-kbled-anonymous-union.patch'

# kb.h includes <ppu-types.h>; the probe needs only its integer names.
PPU_TYPES = """#ifndef PPU_TYPES_STUB_H
#define PPU_TYPES_STUB_H
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
#endif
"""

PROBE = r"""#include <io/kb.h>
#include <stdio.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main(void)
{
    KbLed led;
    KbMkey mkey;

    CHECK(sizeof(KbLed) == 4);
    CHECK(sizeof(KbMkey) == 4);

    /* Named spelling writes, flat spelling reads. */
    memset(&led, 0, sizeof led);
    led._KbLedU._KbLedS.num_lock = 1;
    led._KbLedU._KbLedS.kana = 1;
    CHECK(led.num_lock == 1);
    CHECK(led.kana == 1);
    CHECK(led.caps_lock == 0);
    CHECK(led.leds == led._KbLedU.leds);
    CHECK(led.leds != 0);

    /* Flat spelling writes, named spelling reads. */
    memset(&led, 0, sizeof led);
    led.leds = 0;
    led.scroll_lock = 1;
    CHECK(led._KbLedU._KbLedS.scroll_lock == 1);
    CHECK(led._KbLedU.leds == led.leds);

    memset(&mkey, 0, sizeof mkey);
    mkey._KbMkeyU._KbMkeyS.l_ctrl = 1;
    mkey.r_win = 1;
    CHECK(mkey.l_ctrl == 1);
    CHECK(mkey._KbMkeyU._KbMkeyS.r_win == 1);
    CHECK(mkey.mkeys == mkey._KbMkeyU.mkeys);
    CHECK(mkey.mkeys != 0);

    /* Whole-word copies through either name are the same value. */
    mkey._KbMkeyU.mkeys = 0;
    CHECK(mkey.mkeys == 0);
    CHECK(mkey.l_ctrl == 0);
    return 0;
}
"""


def run(cmd, **kw):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, **kw)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--kb-h', required=True, type=Path)
    ap.add_argument('--patch', type=Path, default=DEFAULT_PATCH)
    ap.add_argument('--cc', default='gcc')
    ap.add_argument('--cxx', default='g++')
    args = ap.parse_args()

    for tool in ('patch', args.cc, args.cxx):
        if shutil.which(tool) is None:
            print(f'ERROR: {tool} not found')
            return 2
    if not args.kb_h.is_file() or not args.patch.is_file():
        print(f'ERROR: missing input: {args.kb_h} or {args.patch}')
        return 2

    failures = 0
    cases = 0
    with tempfile.TemporaryDirectory(prefix='psl1ght-kb-') as tmp:
        tree = Path(tmp) / 'tree'
        hdr = tree / 'ppu/include/io/kb.h'
        hdr.parent.mkdir(parents=True)
        shutil.copyfile(args.kb_h, hdr)
        (tree / 'ppu/include/ppu-types.h').write_text(PPU_TYPES)

        cases += 1
        r = run(['patch', '-p1', '--forward', '--fuzz=0', '-i', str(args.patch.resolve())], cwd=tree)
        if r.returncode != 0:
            print(f'FAIL apply {args.patch.name} with --fuzz=0:\n{r.stdout}')
            return 1
        print(f'PASS apply {args.patch.name} --fuzz=0')

        src = Path(tmp) / 'probe.c'
        src.write_text(PROBE)
        inc = str(tree / 'ppu/include')
        builds = [
            ('C11', [args.cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-I', inc, '-x', 'c', str(src)]),
            ('C++17', [args.cxx, '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-I', inc, '-x', 'c++', str(src)]),
        ]
        for name, cmd in builds:
            cases += 1
            exe = Path(tmp) / f'probe-{name.replace("+", "x")}'
            r = run(cmd + ['-o', str(exe)])
            if r.returncode != 0:
                failures += 1
                print(f'FAIL {name} compile:\n{r.stdout}')
                continue
            r = run([str(exe)])
            if r.returncode != 0:
                failures += 1
                print(f'FAIL {name} run (rc {r.returncode}):\n{r.stdout}')
                continue
            print(f'PASS {name} compile and run')

    print(f'psl1ght-kb-union: {cases} case(s), {cases - failures} pass, {failures} fail')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())

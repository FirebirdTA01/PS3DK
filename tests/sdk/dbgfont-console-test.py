#!/usr/bin/env python3
"""libdbgfont's console layer (sdk/libdbgfont/src/dbgfont_console.c) on the host.

The real dbgfont_console.c is compiled against a stub cellDbgFontPuts that
records every line drawn, and checked:
  - a new console is drawn (enabled by default);
  - cellDbgFontConsoleDisable stops its lines being drawn while output is still
    taken; cellDbgFontConsoleEnable draws them again, the output written while
    disabled included;
  - cellDbgFontConsoleClear empties the buffer: nothing is drawn, and the next
    line is the only one;
  - one console's state does not change another's;
  - an unknown id returns -1 from all three.
A self-check plants a Disable that does nothing and requires a failure.
Needs a host C compiler (cc, or $CC).

usage: dbgfont-console-test.py
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
SRC = root / 'sdk/libdbgfont/src/dbgfont_console.c'
DRIVER = r'''
#include <stdio.h>
#include <string.h>
#include <cell/dbgfont.h>
void _cellDbgFontDrawConsoles(void);
void _cellDbgFontInitStdoutConsole(void);
static char drawn[64][64]; static int ndrawn;
int32_t cellDbgFontPuts(float x, float y, float scale, uint32_t color, const char *s)
{
    (void)x; (void)y; (void)scale; (void)color;
    if (ndrawn < 64) { strncpy(drawn[ndrawn], s, 63); drawn[ndrawn][63] = 0; ndrawn++; }
    return 0;
}
static int fails;
static void draw(void) { ndrawn = 0; _cellDbgFontDrawConsoles(); }
static int has(const char *s) { for (int i = 0; i < ndrawn; i++) if (!strcmp(drawn[i], s)) return 1; return 0; }
static void check(const char *what, int ok) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); fails += !ok; }
int main(void)
{
    _cellDbgFontInitStdoutConsole();
    CellDbgFontConsoleConfig cfg = { 0.1f, 0.1f, 40, 8, 1.0f, 0xffffffffu };
    CellDbgFontConsoleId a = cellDbgFontConsoleOpen(&cfg), b = cellDbgFontConsoleOpen(&cfg);
    cellDbgFontConsolePuts(a, "a1"); cellDbgFontConsolePuts(b, "b1");
    draw(); check("new consoles are drawn (enabled by default)", has("a1") && has("b1"));
    check("disable returns 0", cellDbgFontConsoleDisable(a) == 0);
    cellDbgFontConsolePuts(a, "a2");
    draw(); check("a disabled console is not drawn; the others are", !has("a1") && !has("a2") && has("b1"));
    check("enable returns 0", cellDbgFontConsoleEnable(a) == 0);
    draw(); check("enabled again: drawn, incl. output written while disabled", has("a1") && has("a2"));
    check("clear returns 0", cellDbgFontConsoleClear(a) == 0);
    draw(); check("a cleared console draws nothing; the other keeps its lines", !has("a1") && !has("a2") && has("b1"));
    cellDbgFontConsolePuts(a, "a3");
    draw(); { int n = 0; for (int i = 0; i < ndrawn; i++) n += drawn[i][0] == 'a'; check("after clear the next line is the only one", has("a3") && n == 1); }
    cellDbgFontConsoleDisable(b); cellDbgFontConsoleClear(a);
    check("clear keeps the enabled state (a still enabled, b still disabled)", (cellDbgFontConsolePuts(a, "a4"), draw(), has("a4") && !has("b1")));
    check("stdout console can be disabled and cleared", cellDbgFontConsoleDisable(CELL_DBGFONT_STDOUT_ID) == 0 && cellDbgFontConsoleClear(CELL_DBGFONT_STDOUT_ID) == 0);
    check("unknown id: enable / disable / clear return -1",
          cellDbgFontConsoleEnable(7) == -1 && cellDbgFontConsoleDisable(-3) == -1 && cellDbgFontConsoleClear(99) == -1);
    cellDbgFontConsoleClose(b);
    check("a closed console's id is unknown", cellDbgFontConsoleEnable(b) == -1);
    printf("dbgfont-console checks: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
'''


def run(src_text):
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        (t / 'ppu-types.h').write_text('#include <stdint.h>\ntypedef uint32_t sys_addr_t;\n', encoding='utf-8')
        # <cell/dbgfont.h> includes it for its users; the console layer needs
        # nothing from it, and the real one does not compile for the host.
        (t / 'cell').mkdir()
        (t / 'cell/gcm.h').write_text('', encoding='utf-8')
        (t / 'console.c').write_text(src_text, encoding='utf-8')
        (t / 'driver.c').write_text(DRIVER, encoding='utf-8')
        exe = t / 'dbgcon'
        cc = os.environ.get('CC', 'cc')
        b = subprocess.run([cc, '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(t), '-I', str(root / 'sdk/include'),
                            str(t / 'console.c'), str(t / 'driver.c'), '-o', str(exe)], capture_output=True, text=True)
        if b.returncode:
            sys.exit('dbgfont-console-test: compile failed\n' + b.stderr)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        return r.returncode, r.stdout


src = SRC.read_text(encoding='utf-8')
rc, out = run(src)
print(out, end='')
planted = src.replace('g_consoles[(int)id].disabled = 1;', '(void)0;')
assert planted != src, 'dbgfont_console.c Disable body changed: update the test'
prc, _ = run(planted)
print(('  PASS' if prc != 0 else '  FAIL') + ' self-check: a Disable that does nothing is caught')
ok = rc == 0 and prc != 0
print('dbgfont-console-test: ' + ('PASS' if ok else 'FAIL'))
sys.exit(0 if ok else 1)

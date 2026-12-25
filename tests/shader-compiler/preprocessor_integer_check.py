"""Numbers and arithmetic in #if and #elif.

Measured on the established compiler: every value is a signed 32-bit int that
wraps, so 0xffffffff is -1; a u changes nothing, a shift count is taken modulo
32, and anything that is not one whole expression is an error.  ?:, the suffix
L and an unused division by 0 are extensions of this compiler.  PASTE(0x,10) gives 0x10
here; there 0x is an error before it is pasted.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

TRUE = """0xffffffff == -1|0x80000000 < 0|4294967295 + 1 == 0|2147483647 + 1 < 0|2147483647 + 1 == -2147483647 - 1
65536 * 65536 == 0|-2147483648 < 0|5u - 6 < 0|5u - 6u < 0|-1 < 0u|-1 < 1u|0xffffffffu / 2 == 0|4294967295 % 10 == -1
-7 / 2 == -3|-7 % 3 == -1|1 << 31 < 0|1 << 32 == 1|1 << 33 == 2|1 >> 32 == 1|1 << -1|-1 >> 1 == -1
0x80000000 >> 31 == -1|~0 == -1|~0u == 0xffffffff|0x7fffffff > 0|010 == 8|0x10 == 16|0XfF == 255|1U == 1
037777777777 == -1|foo == 0|- - 1|+1|!0|!5 == 0|2 & 3|2 ^ 3 == 1|(2 ^ 3) == 1|1 \\| 0|1 < 2 < 3|1 == 1 == 1
(2 && 3) == 1|!defined foo|defined(foo) == 0|1 //x|0 /* x */ + 1|0x1e+1 == 31|2 + 3 * 4 == 14|(2 + 3) * 4 == 20
7 - 2 - 1 == 4|64 / 4 / 2 == 8|1 \\|\\| 0 && 0|1 + 1 << 2 == 8|(6 & 3 == 3) == 0|MINUS < 0|SUM < 0|FOUR * 2 == 6
1L|1 ? 2 : 0|0 ? 1 / 0 : 1|1+ +2|1- -2|1+-2|1-+2|-NEGATIVE == 1|1 -NEGATIVE == 2|SAME(1u)|SAME(1L)
PASTE(1,u)|PASTE(0,x10) == 16|1/**/+1|1 /**/ == 1|defined/**/SAME|1 \\|\\| 1 / 0|!(defined(foo) && 4 / foo)"""
FALSE = """4294967295u > 0|4294967295 % 10 == 5|1 << 32 == 0|0x80000000 >> 31 == 1|foo|3 > 2 > 1|2 && 3 == 1|true|0
0x0|00|0u|1 ? 0 : 1|0 && 1 / 0|foo && 4 % foo"""
ERRORS = [("08", "C0128"), ("019", "C0128"), ("0x", "C0127"), ("0xg", "C0127"), ("0x1g", "C0129"),
          ("0x1p3", "C0129"), ("4294967296", "C0125"), ("040000000000", "C0125"), ("0x100000000", "C0126"),
          ("99999999999999999999999", "C0125"), ("foo 08", "C0128"), ("1 08", "C0128"), ("(1 08", "C0128"),
          ("foo 4294967296", "C0125"), ("0x E", "C0127"), ("1 0x", "C0127"), ("foo 0x1g", "C0129"), ("0 && 08", "C0128"), ("0 && 4294967296", "C0125"),
          ("1 / 0", "division by 0"), ("1 % foo", "division by 0"), ("1 && 1 / 0", "division by 0"),
          ("0 || 1 / 0", "division by 0"), ("1 ? 1 / 0 : 1", "division by 0")]
ERRORS += [(e, "C0105") for e in """1f|1.0|1.5 > 1|1x|1e2|1.|.5|1..2|foo(1)|"a"|1 +|(1|1)|1 2|1 foo||()|-|1 , 0|1 = 1
foo = 1|1 ++|1++2|1--2|++1|--1|0 && ++1|1+++2|0 x10|1 u|1 U|1 L|ONE u|SAME(1)u|SAME(1)L|AFTER1(u)|AFTER1(L)|1/**/2|ONE/**/ONE
foo/**/1|defined(foo)1|1 & &1|1 < < 2|sizeof(int)|#|1 #|1;|1 ? 2|FLOAT|FLOAT == 1|CAST|EMPTY == 1""".replace("\n", "|").split("|")]
DEFINES = ("#define MINUS 0xffffffff\n#define SUM 2147483647+1\n#define FOUR 2+2\n#define FLOAT 1.0\n"
           "#define CAST (int)1\n#define EMPTY\n#define NEGATIVE -1\n#define ONE 1\n#define SAME(x) x\n"
           "#define AFTER1(x) 1 x\n#define PASTE(a,b) a##b\n")
YES = "float4 main(float4 yes:TEXCOORD0):%s{return yes;}\n"
NO = "float4 main(float4 no:TEXCOORD0):%s{return no;}\n"
# Whole directives: the lines, "yes" or the error.
BLOCKS = [
    ("#elif is not read after a taken arm", "#if 1\nYES#elif 08\nNO#endif\n", "yes"),
    ("#elif without a value after a taken arm", "#if 1\nYES#elif\nNO#endif\n", "yes"),
    ("#elif that is reached", "#if 0\nNO#elif 08\nNO#else\nYES#endif\n", "C0128"),
    ("#elif with -1", "#if 0\nNO#elif 0xffffffff == -1\nYES#else\nNO#endif\n", "yes"),
    ("skipped #if", "#if 0\n#if 1 +\n#endif\n#else\nYES#endif\n", "yes"),
    ("skipped #elif", "#if 0\n#if 1\n#elif 08\n#endif\n#else\nYES#endif\n", "yes"),
    ("no space", "#if(1)\nYES#else\nNO#endif\n", "yes"),
    ("tab", "#if\t1\nYES#else\nNO#endif\n", "yes"),
    ("continued line", "#if 0 + \\\n 1\nYES#else\nNO#endif\n", "yes"),
    ("carriage returns", "#if 1\r\nYES#else\r\nNO#endif\r\n", "yes"),
]


# A comment stands for a space, in the code too.
COMMENTS = [
    ("between the words of main", "float4/**/main(float4/* a\n */yes:TEXCOORD0):%s{return/**/yes;}\n", "yes"),
    ("between two +", "float4 main(float4 yes:TEXCOORD0):%s{int i=1;return yes+/**/+i;}\n", "yes"),
    ("in a name", "float4 main(float4 yes:TEXCOORD0):%s{return ye/**/s;}\n", ""),
    ("over two lines in #define", "#define SUM /* a\n b */ yes\nfloat4 main(float4 yes:TEXCOORD0):%s{return SUM;}\n", "yes"),
    ("lines below it keep their number", "#define A 1 /*\n\n*/ +1\n#if __LINE__ == 4 && A == 2\n"
     "float4 main(float4 yes:TEXCOORD0):%s{return yes;}\n#endif\n", "yes"),
    ("two of them, and a continued line", "#define A 1 /*\n*/ + \\\n 1 /*\n\n*/ + 1\n#if __LINE__ == 6 && A == 3\n"
     "float4 main(float4 yes:TEXCOORD0):%s{return yes;}\n#endif\n", "yes"),
    ("the line of an error below it", "#define A 1 /*\n\n*/ +1\nfloat4 main(float4 yes:TEXCOORD0):%s{return nope;}\n",
     "s.cg:4:"),
    ("after an apostrophe", "#if 0\n#error don't\n#endif\nfloat4 main(float4 yes:TEXCOORD0):%s{return/* */yes;}\n",
     "yes"),
    ("before the ( of a macro", "#define F/**/(x) x\nfloat4 main(float4 yes:TEXCOORD0):%s{return F(yes);}\n", ""),
]


# A comment over a line break: a #define goes on after it, every other
# directive ends with its line (measured).
AFTER_COMMENT = [
    ("#if 0 /*\n*/ || 1\nNO#else\nYES#endif\n", "yes"),
    ("#if 0\n#elif 0 /*\n*/ || 1\nNO#else\nYES#endif\n", "yes"),
    ("#ifdef F /*\n*/\nNO#else\nYES#endif\n", "yes"),
    ("#ifndef F /*\n*/\nYES#else\nNO#endif\n", "yes"),
    ("#if 1\n#endif /*\n*/ #define F 1\n#ifdef F\nYES#else\nNO#endif\n", "yes"),
    ("#define F 1\n#undef F /*\n*/ #define F 2\n#ifdef F\nYES#else\nNO#endif\n", "yes"),
    ("#if 1\n#endif /*\n*/ YES", "yes"),
    ("#if 0\n#else /*\n*/ YES#endif\n", "yes"),
    ("#if 1 /*\n*/ YES#endif\n", "yes"),
    ("#undef F /*\n*/ YES", "yes"),
    ("#pragma foo /*\n*/ YES", "yes"),
    ("#line 7 \"foo.cg\" /*\n*/\n#if __LINE__ == 8\nYES#endif\n", "yes"),
    ("# define N 1 /*\n*/ +1\n#if N == 2\nYES#endif\n", "yes"),
    ("#\tdefine N 1 /*\n*/ +1\n#if N == 2\nYES#endif\n", "yes"),
    ("#/*x*/define N 1 /*\n*/ +1\n#if N == 2\nYES#endif\n", "yes"),
    ("#define N(a) a /*\n*/ +1\n#if N(1) == 2\nYES#endif\n", "yes"),
    ("#if 0\n#define N 1 /*\n*/ #endif\n#endif\nYES", "yes"),
]


def expressions(text):
    text = text.replace("\\|", "\0").replace("\n", "|")
    return [part.replace("\0", "|") for part in text.split("|")]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    arms = "#if %s\nYES#else\nNO#endif\n"
    rows = [(e, DEFINES + arms % e, "yes") for e in expressions(TRUE)]
    rows += [(e, DEFINES + arms % e, "no") for e in expressions(FALSE)]
    rows += [(e, DEFINES + arms % e, message) for e, message in ERRORS]
    rows += BLOCKS + [("comment in " + repr(t), t, e) for t, e in AFTER_COMMENT]
    failures, programs = [], 0
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.bin"
        for stage, semantic in (("fp", "COLOR"), ("vp", "POSITION")):
            for name, text, expected in rows + [(n, t % semantic, e) for n, t, e in COMMENTS]:
                programs += 1
                src.write_bytes(text.replace("YES", YES % semantic).replace("NO", NO % semantic).encode())
                output.unlink(missing_ok=True)
                run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output),
                                      str(src)], capture_output=True, text=True, timeout=30)
                message = run.stdout + run.stderr
                if expected in ("yes", "no"):
                    # The input's name in the container tells which arm was taken.
                    taken = output.read_bytes() if run.returncode == 0 and output.exists() else b""
                    if expected.encode() + b"\0" not in taken:
                        failures.append("%s %s: not '%s': exit code %d: %s"
                                        % (stage, name, expected, run.returncode, message.strip()[-200:]))
                elif run.returncode != 1 or output.exists() or expected not in message:
                    failures.append("%s %s: exit code %d, expected %s: %s"
                                    % (stage, name, run.returncode, expected, message.strip()[-200:]))
    for failure in failures:
        print("FAIL " + failure)
    print("preprocessor-integer: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())

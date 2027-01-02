#!/usr/bin/env python3
"""The line and file that an error names after #line N, # N and other lines with #.

The next line is N if a file name or anything else follows the number and N - 1 if
nothing does; `#` alone and `# !!` say nothing.  That is how the established
compiler counts.  Every row has a wrong line after the directive, and the same
program without it has to compile.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

# directive, file and line that the error in the next line has to name
ROWS = [
    ("", "s.cg", 4), ("#line 30", "s.cg", 29), ("# 30", "s.cg", 29), ("#30", "s.cg", 29),
    ("#line 4", "s.cg", 3), ("# 4", "s.cg", 3), ("#line 3", "s.cg", 2), ("#line 5", "s.cg", 4),
    ('#line 4 "s.cg"', "s.cg", 4), ("#line 4 frob", "s.cg", 4),
    ("  #  line   30", "s.cg", 29), ("#line 30 // c", "s.cg", 29),
    ('#line 30 "x.cg"', "x.cg", 30), ('# 30 "x.cg"', "x.cg", 30),
    ("# 30 frob", "s.cg", 30), ("#line 30 frob", "s.cg", 30),
    ("#", "s.cg", 4), ("# ", "s.cg", 4), ("# !!", "s.cg", 4), ("#(x)", "s.cg", 4), ('#"x.cg"', "s.cg", 4),
    # Measured on the established compiler: a u suffix is a number suffix,
    # 0x1e is hexadecimal, 030 is octal; a dot, x, h, f or e0 after the
    # digits is not a number and the line is ignored.
    ("# 30u", "s.cg", 29), ("# 30U", "s.cg", 29), ("# 30uu", "s.cg", 29),
    ("# 0x1e", "s.cg", 29), ("#line 030", "s.cg", 23),
    ("# 30.5", "s.cg", 4), ("# 30x", "s.cg", 4), ("# 30h", "s.cg", 4),
    ("# 30f", "s.cg", 4), ("# 30e0", "s.cg", 4),
    # Blanks behind the number: the number is bare, so the next line is N-1.
    ("#line 30   ", "s.cg", 29), ("# 30\t", "s.cg", 29),
    # Spellings the established compiler accepts as markers.
    ("#line 30u", "s.cg", 29), ("#line 0x1e", "s.cg", 29),
    ("#line 30.5", "s.cg", 4), ("#line 30x", "s.cg", 4),
    ("#line 30f", "s.cg", 4), ("# 030", "s.cg", 23),
    ('# 30u "x.cg"', "x.cg", 30),
    # What else can follow the number.
    ("# 30_", "s.cg", 30), ("# 30+", "s.cg", 30), ("# 30,", "s.cg", 30),
    # The line after a bare zero is 65535 in a message.
    ("# 0", "s.cg", 65535), ("# 0x0", "s.cg", 65535), ("# 00U", "s.cg", 65535),
    ("#line 0", "s.cg", 65535), ('# 0 "x.cg"', "x.cg", 0),
    # The established compiler keeps 16 bits (here 1); we name the real line.
    ("# 65538", "s.cg", 65537),
    # Above 100000000 we ignore the line; the established compiler keeps 16 bits.
    ("# 100000001", "s.cg", 4), ("# 4294967295", "s.cg", 4),
    ("# 30u.5", "s.cg", 30), ("# 0x1.5", "s.cg", 1),
    ("# 030x", "s.cg", 4), ("# 030f", "s.cg", 4), ("# 030.5", "s.cg", 4),
    ("# 09.5", "s.cg", 4),
]

# Directives the established compiler REFUSES with an error, not ignores.
# The program without the wrong line must give exit 1, no output file, and
# an error that contains the text and names s.cg line 3.
REFUSED = [
    ("#line 30L", "invalid char 'L' in integer constant suffix"),
    ("# 30L", "invalid char 'L' in integer constant suffix"),
    ("# 30l", "invalid char 'l' in integer constant suffix"),
    ("# 30ufrob", "invalid char 'f' in integer constant suffix"),
    ("# 08", "invalid digit '8' in octal constant"),
    ("#line 08", "invalid digit '8' in octal constant"),
    ("# 038", "invalid digit '8' in octal constant"),
    ("# 0x", "error in hex constant"),
    ("#line 0x", "error in hex constant"),
    ("# 99999999999", "integer constant overflow"),
    # Letters after the number or after u are errors; e without
    # digits is a floating point exponent error.
    ("# 30a", "invalid char 'a' in integer constant suffix"),
    ("# 30z", "invalid char 'z' in integer constant suffix"),
    ("# 30LL", "invalid char 'L' in integer constant suffix"),
    ("# 30i", "invalid char 'i' in integer constant suffix"),
    ("# 30uL", "invalid char 'L' in integer constant suffix"),
    ("# 30ux", "invalid char 'x' in integer constant suffix"),
    ("# 30ue", "invalid char 'e' in integer constant suffix"),
    ("# 30uh", "invalid char 'h' in integer constant suffix"),
    ("# 0x1eL", "invalid char 'L' in integer constant suffix"),
    ("# 0x1g", "invalid char 'g' in integer constant suffix"),
    ("# 0x1h", "invalid char 'h' in integer constant suffix"),
    ("# 30e", "error in floating point exponent"),
]


def compile_program(compiler, directory, directive, wrong):
    source, out = Path(directory, "s.cg"), Path(directory, "out")
    source.write_text("float4 main():POSITION{\nfloat r=0;\n%s\n%s\nreturn r;}\n" % (directive, "r=nope;" if wrong else ""))
    out.unlink(missing_ok=True)
    run = subprocess.run([compiler, "-p", "sce_vp_rsx", "--emit-container", str(out), str(source)],
                         capture_output=True, text=True, timeout=60)
    return run.returncode, run.stderr, out.exists()


def main():
    compiler, failures = sys.argv[1], 0
    with tempfile.TemporaryDirectory() as directory:
        for directive, name, line in ROWS:
            code, text, written = compile_program(compiler, directory, directive, False)
            if code != 0 or not written:
                failures += 1
                print("FAIL %r: refused: %s" % (directive, text.strip()[:150]))
            code, text, written = compile_program(compiler, directory, directive, True)
            first = next((l for l in text.splitlines() if "error:" in l), "")
            place = first.split(": error:")[0].replace("\\", "/").split("/")[-1]
            if code != 1 or written or "'nope'" not in first or not place.startswith("%s:%d:" % (name, line)):
                failures += 1
                print("FAIL %r: exit %d, %r, want %s:%d" % (directive, code, first[-90:], name, line))
        # In an included file, and with CRLF: the line after `#line 2` is 1.
        for end in ("\n", "\r\n"):
            Path(directory, "h.cg").write_bytes(("#line 2" + end + "float f(){return nope;}" + end).encode())
            source, out = Path(directory, "s.cg"), Path(directory, "out")
            source.write_bytes(('#include "h.cg"' + end + "float4 main():POSITION{return f();}" + end).encode())
            out.unlink(missing_ok=True)
            run = subprocess.run([compiler, "-p", "sce_vp_rsx", "--emit-container", str(out), str(source)],
                                 capture_output=True, text=True, timeout=60)
            first = next((l for l in run.stderr.splitlines() if "error:" in l), "").replace("\\", "/")
            if run.returncode != 1 or out.exists() or "'nope'" not in first or "/h.cg:1:" not in "/" + first:
                failures += 1
                print("FAIL include, %r: exit %d, %r" % (end, run.returncode, first[-90:]))
        # The name in a marker is for messages: an #include is still searched next
        # to the file that is read, also after another include.
        root = Path(directory, "inc")
        for folder, value in ((root, 11), (root / "real", 33), (root / "v", 77)):
            folder.mkdir()
            (folder / "child.cg").write_text("r=%d;\n" % value)
        (root / "real" / "prev.cg").write_text("r=5;\n")
        for marker in ("", "# 30", '# 30 "x.cg"', '# 30 "v/x.cg"', '#line 30 "v/x.cg"'):
            (root / "real" / "h.cg").write_text(marker + '\n#include "child.cg"\n')
            for lines, want in ((marker + '\n#include "child.cg"', 11), ('#include "real/h.cg"', 33),
                                ('#include "real/prev.cg"\n' + marker + '\n#include "child.cg"', 11),
                                ('#include "real/h.cg"\n#include "child.cg"', 11)):
                source, out = root / "s.cg", root / "out"
                source.write_text("float4 main():POSITION{\nfloat r=0;\n" + lines + "\nreturn r;}\n")
                plain = root / "plain.cg"
                plain.write_text("float4 main():POSITION{\nreturn %d;}\n" % want)
                blobs = []
                for name in (source, plain):
                    out.unlink(missing_ok=True)
                    run = subprocess.run([compiler, "-p", "sce_vp_rsx", "--emit-container", str(out), str(name)],
                                         capture_output=True, text=True, timeout=60)
                    blobs.append(out.read_bytes() if run.returncode == 0 and out.exists() else None)
                if blobs[0] is None or blobs[0] != blobs[1]:
                    failures += 1
                    print("FAIL %r: not the file with r=%d" % (lines, want))
        # Not a directive at all.
        code, text, written = compile_program(compiler, directory, "#frob", False)
        if code != 1 or written or "frob" not in text:
            failures += 1
            print("FAIL #frob: exit %d, %s" % (code, text.strip()[:150]))
        # Directives the established compiler refuses.
        for directive, want_text in REFUSED:
            code, text, written = compile_program(compiler, directory, directive, False)
            if code != 1 or written or want_text not in text or "s.cg:3: " not in text:
                failures += 1
                print("FAIL %r: exit %d, written=%s, want text %r in %r" % (directive, code, written, want_text, text.strip()[:150]))
        # Behind a bare zero the lines are 65535, 0, 1 in messages and -1, 0, 1 in __LINE__.
        for rest, place in (("\nr=nope;", 0), ("\n\nr=nope;", 1), ("#error frob", 65535), ("\n#error frob", 0),
                            ('#include "none.cg"', 65535), ("# 08", 65535), ("r=@;", 65535),
                            ("# 0\nr=nope;", 65535),
                            ("#if __LINE__ == (0-1)\nr=nope;\n#endif", 0),
                            ("\n#if __LINE__ == 0\nr=nope;\n#endif", 1)):
            code, text, written = compile_program(compiler, directory, "# 0\n" + rest, False)
            if code != 1 or written or not re.search(r"s\.cg:%d\b" % place, text):
                failures += 1
                print("FAIL # 0, %r: exit %d, %r, want line %d" % (rest, code, text.strip()[:150], place))
        # A marker after #line 20 names line 19.
        source, out = Path(directory, "s.cg"), Path(directory, "out")
        source.write_text("float4 main():POSITION{\nfloat r=0;\n#line 20\n# 08\nreturn r;}\n")
        out.unlink(missing_ok=True)
        run = subprocess.run([compiler, "-p", "sce_vp_rsx", "--emit-container", str(out), str(source)],
                             capture_output=True, text=True, timeout=60)
        if run.returncode != 1 or out.exists() or "s.cg:19: " not in run.stderr:
            failures += 1
            print("FAIL #line 20 then # 08: exit %d, %r" % (run.returncode, run.stderr.strip()[:150]))
    print("line-directive: %d cases, %d failures" % (len(ROWS) + len(REFUSED) + 34, failures))
    return failures != 0


if __name__ == "__main__":
    sys.exit(main())

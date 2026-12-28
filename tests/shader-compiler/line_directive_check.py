#!/usr/bin/env python3
"""The line and file that an error names after #line N, # N and other lines with #.

The next line is N if a file name or anything else follows the number and N - 1 if
nothing does; `#` alone and `# !!` say nothing.  That is how the established
compiler counts.  Every row has a wrong line after the directive, and the same
program without it has to compile.
"""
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
    print("line-directive: %d cases, %d failures" % (len(ROWS) + 23, failures))
    return failures != 0


if __name__ == "__main__":
    sys.exit(main())

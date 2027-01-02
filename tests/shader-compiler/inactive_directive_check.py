#!/usr/bin/env python3
"""An unknown preprocessor directive inside an inactive block is ignored.

The established compiler ignores `#frob` inside `#if 0 ... #endif`; ours
stopped with "Unknown Preprocessor Directive".  Every case is checked in
both a vertex and a fragment program, and the output of a program with
the ignored directive must be byte-identical to the same program without
it.  An unknown directive in an ACTIVE block, or outside any block, is
still refused.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

# (name, directive lines that must be ignored in an inactive block,
#  must_be_refused: True if the directive is in an active block or no block)
CASES = [
    # (a) #if 0 / #frob / #endif
    ("a-if0", ["#if 0", "#frob", "#endif"], False),
    # (b) the same with arguments
    ("b-if0-args", ["#if 0", "#frob 1 2 \"x\"", "#endif"], False),
    # (c) in the #else of #if 1
    ("c-else", ["#if 1", "#else", "#frob", "#endif"], False),
    # (d) in an #elif that is not taken
    ("d-elif", ["#if 0", "#elif 0", "#frob", "#endif"], False),
    # (e) nested: #if 0 / #if 1 / #frob / #endif / #endif
    ("e-nested", ["#if 0", "#if 1", "#frob", "#endif", "#endif"], False),
    # (f) under #ifdef NOT_DEFINED
    ("f-ifdef", ["#ifdef NOT_DEFINED", "#frob", "#endif"], False),
    # (g) #frob in an ACTIVE block is still refused
    ("g-active", ["#if 1", "#frob", "#endif"], True),
    # (h) #frob outside any block is still refused
    ("h-outside", ["#frob"], True),
    # (i) after #if 0 / #frob / #endif a following #frob is still refused
    ("i-after", ["#if 0", "#frob", "#endif", "#frob"], True),
    # (z) control: an ACTIVE block with a statement compiles, and its bytes
    # differ from the plain program — the byte comparison can see a difference
    ("z-control", ["#if 1", "r=1;", "#endif"], False),
    # Malformed line markers in an inactive block must stay silent.
    ("if0-08", ["#if 0", "# 08", "#endif"], False),
    ("if0-30L", ["#if 0", "#line 30L", "#endif"], False),
]

PROFILES = [("vp", "sce_vp_rsx", "POSITION"), ("fp", "sce_fp_rsx", "COLOR")]


def compile_program(compiler, directory, profile, semantic, directives):
    """Compile and return (exit code, stderr, output bytes or None)."""
    source = Path(directory, "s.cg")
    out = Path(directory, "out")
    body = "\n".join(directives)
    source.write_text(
        "float4 main():%s{\nfloat r=0;\n%s\nreturn r;}\n"
        % (semantic, body))
    out.unlink(missing_ok=True)
    run = subprocess.run(
        [compiler, "-p", profile, "--emit-container", str(out), str(source)],
        capture_output=True, text=True, timeout=60)
    data = out.read_bytes() if out.exists() else None
    return run.returncode, run.stderr, data


def main():
    compiler, failures = sys.argv[1], 0
    with tempfile.TemporaryDirectory() as directory:
        directory = Path(directory)
        for name, directives, must_refuse in CASES:
            for prof_name, profile, semantic in PROFILES:
                code, text, data = compile_program(compiler, directory,
                                                   profile, semantic, directives)
                if must_refuse:
                    if code != 1 or data is not None:
                        failures += 1
                        print("FAIL %s/%s: exit %d, must be refused with 1" % (name, prof_name, code))
                    elif "frob" not in text:
                        failures += 1
                        print("FAIL %s/%s: refused but message does not name frob: %s"
                              % (name, prof_name, text.strip()[:150]))
                else:
                    if code != 0:
                        failures += 1
                        print("FAIL %s/%s: refused: %s" % (name, prof_name, text.strip()[:150]))
                        continue
                    if not data:
                        failures += 1
                        print("FAIL %s/%s: no output bytes" % (name, prof_name))
                        continue
                    # The output must be byte-identical to the same program
                    # without the directive lines
                    plain_code, plain_text, plain_data = compile_program(
                        compiler, directory, profile, semantic, [])
                    if plain_code != 0:
                        failures += 1
                        print("FAIL %s/%s: plain program refused: %s"
                              % (name, prof_name, plain_text.strip()[:150]))
                        continue
                    if not plain_data:
                        failures += 1
                        print("FAIL %s/%s: plain program has no output bytes"
                              % (name, prof_name))
                        continue
                    differs = data != plain_data
                    if name == "z-control":
                        # the control MUST differ from the plain program
                        if not differs:
                            failures += 1
                            print("FAIL %s/%s: control bytes identical to the plain program"
                                  % (name, prof_name))
                    else:
                        if differs:
                            failures += 1
                            print("FAIL %s/%s: output differs from the plain program"
                                  % (name, prof_name))
        print("%d cases, %d failed" % (len(CASES) * len(PROFILES), failures))
        sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()

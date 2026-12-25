"""The qualifiers of a parameter are a set (parameter-qualifiers).

`const in float x`, `in uniform float x`, `float const x` and `in out float x`
were refused as syntax errors.  Measured on the established compiler, in both
stages: order, repetition and the place before or after the type have no
meaning, `in` is the default and `in out` is `inout`; writing to a parameter
with `const` is C1036, `const` with `out` or `inout` is C1039, and all
declarations of a function must have the same set (C1106).

Deliberately refused here: `inout` with `in` or `out`, where the established
compiler takes the last word, and `uniform` with `out` or `inout`, which it
accepts for helpers.

`const` on an input of the entry, `const float4 a : TEXCOORD0`, compiled to
nothing and was refused; it is an ordinary input.

An accepted program must produce the same container as its twin with the
usual spelling.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RESULT = {"fp": "COLOR", "vp": "POSITION"}
SPELLINGS = {
    "": ("in", "in in", "inline in", "in inline"),
    "const": ("const in", "in const", "const const", "const in const", "inline const in", "const inline in"),
    "uniform": ("uniform in", "in uniform", "uniform uniform", "inline uniform in"),
    "uniform const": ("const uniform", "uniform const in", "const in uniform", "in const uniform"),
    "inout": ("in out", "out in", "inout inout", "in inline out"),
    "out": ("out out",),
}
MAIN = "float4 main(float4 a:TEXCOORD0):%s"
HELPER = "void h(@ float x,inout float r){r=r+1;r*=x;}\n" + MAIN + "{float r=2;float t=3;h(t,r);return float4(r,t,a.x,1);}"
WRITER = "void h(@ float x){x=5;}\n" + MAIN + "{float t=3;h(t);return float4(t,2,a.x,1);}"
ENTRY = "float4 main(@ float4 a:TEXCOORD0,@ float4 u:TEXCOORD1):%s{return a+u;}"
AFTER = "float h(float @ x){return x*2;}\n" + MAIN + "{return h(a.x);}"
BEFORE = "float h(@ float x){return x*2;}\n" + MAIN + "{return h(a.x);}"
SAMPLER = "float4 h(@ sampler2D s,float2 t){return tex2D(s,t);}\nfloat4 main(float4 a:TEXCOORD0,@ sampler2D s):%s{return h(s,a.xy);}"
DEFAULT = "float4 main(float4 a:TEXCOORD0,@ float4 u=float4(1,2,3,4)):%s{return a+u;}"
WRITTEN = "float4 main(float4 a:TEXCOORD0,@ float4 u):%s{u=a;return u;}"
DECLARED = "void h(@ float x);\nvoid h(# float x){}\n" + MAIN + "{return a;}"


def rows():
    """(name, source, twin or None, message or None)"""
    for usual, others in SPELLINGS.items():
        for spelling in others:
            def pair(kind, text, other=None):
                return ("%s '%s'" % (kind, spelling), text.replace("@", spelling), (other or text).replace("@", usual), None)
            reads, writes = usual != "out", "const" not in usual
            if reads:
                yield pair("helper", HELPER)
            if writes:
                yield pair("writer", WRITER)
            else:
                yield ("writer '%s'" % spelling, WRITER.replace("@", spelling), None, "not assignable")
                yield ("entry writer '%s'" % spelling, WRITTEN.replace("@", spelling), None, "not assignable")
            if "out" not in usual:
                yield pair("entry", ENTRY)
                yield pair("sampler", SAMPLER)
                yield pair("after the type", AFTER, BEFORE)
            if "uniform" in usual:
                yield pair("default", DEFAULT)
            yield pair("declaration", DECLARED.replace("#", usual))
            for other in SPELLINGS:
                if other != usual:
                    yield ("declaration '%s' and '%s'" % (spelling, other),
                           DECLARED.replace("@", spelling).replace("#", other), None, "C1106")
    yield ("const input", ENTRY.replace("@", "const"), ENTRY.replace("@", "in"), None)
    yield ("const input without semantic", MAIN.replace(")", ",const float4 u)") + "{return a+u;}",
           MAIN.replace(")", ",float4 u)") + "{return a+u;}", None)
    for spelling in ("const out", "out const", "const inout", "inout const", "const in out"):
        yield ("'%s'" % spelling, WRITER.replace("@", spelling), None, "C1039")
    for spelling in ("uniform out", "inout uniform"):
        yield ("'%s'" % spelling, WRITER.replace("@", spelling), None, "a uniform parameter cannot be")
    for spelling in ("inout in", "out inout"):
        yield ("'%s'" % spelling, WRITER.replace("@", spelling), None, "'inout' cannot be combined")


def compile_one(compiler, work, stage, source):
    src, output = work / "s.cg", work / "s.bin"
    src.write_text(source.replace("%s", RESULT[stage]) + "\n", encoding="utf-8")
    output.unlink(missing_ok=True)
    run = subprocess.run([compiler, "-p", "sce_" + stage + "_rsx", "--emit-container", str(output), str(src)],
                         capture_output=True, text=True, timeout=30)
    return run.returncode, output.read_bytes() if output.exists() else b"", run.stdout + run.stderr


def run_checks(compiler, work):
    total, failures, twins = 0, [], {}
    for stage in RESULT:
        for name, source, twin, message in rows():
            total += 1
            rc, blob, log = compile_one(compiler, work, stage, source)
            if message:
                if rc != 1 or blob or message not in log:
                    failures.append("%s %s: expected %r, rc=%d: %s" % (stage, name, message, rc, log.strip()[-300:]))
                continue
            if (stage, twin) not in twins:
                twins[stage, twin] = compile_one(compiler, work, stage, twin)[:2]
            if twins[stage, twin][0] != 0 or not twins[stage, twin][1]:
                failures.append("%s %s: the twin does not compile" % (stage, name))
            elif rc != 0 or not blob:
                failures.append("%s %s: refused: %s" % (stage, name, log.strip()[-300:]))
            elif blob != twins[stage, twin][1]:
                failures.append("%s %s: differs from the usual spelling" % (stage, name))
    for failure in failures:
        print("FAIL " + failure)
    print("parameter-qualifier: %d/%d passed" % (total - len(failures), total))
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        return run_checks(args.compiler, Path(directory))


if __name__ == "__main__":
    raise SystemExit(main())

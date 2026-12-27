#!/usr/bin/env python3
"""Qualifiers in any order and on either side of the type, and `struct S` as a type.

An accepted form has to give the same container, byte for byte, as its plain
form.  A refused one has to exit with 1, write nothing and give its message
once.  Which forms are refused is what the established compiler does (measured
with both stages).
"""
import subprocess
import sys
import tempfile
from pathlib import Path

MAIN = " float4 main(float4 a:@):%{"
TWICE = "storage class specified twice"
BOTH = "static and extern cannot be combined"
TYPEDEF = "a typedef cannot have a storage class"
LOCAL = "a local variable cannot be uniform"
EXTERN = "an extern variable cannot have an initializer"
CONST = "expression is not assignable"
S = "struct S{float x;};"

# plain form, the forms that have to give the same container
SAME = [
    ("uniform float k=2;" + MAIN + "return a*k;}", [q + " k=2;" + MAIN + "return a*k;}" for q in (
        "const float", "float const", "float uniform", "uniform const float", "const uniform float",
        "float const uniform", "uniform float const", "const const float", "float const const",
        "const float const", "uniform uniform float")]),
    ("uniform float k;" + MAIN + "return a*k;}", [q + " k;" + MAIN + "return a*k;}" for q in (
        "const float", "extern float", "float extern", "extern uniform float", "extern const float", "uniform const float")]),
    ("static const float k=2;" + MAIN + "return a*k;}", [q + " k=2;" + MAIN + "return a*k;}" for q in (
        "const static float", "float const static", "float static const", "static float const",
        "const float static", "static const uniform float")]),
    ("static float k=2;" + MAIN + "return a*k;}", [q + " k=2;" + MAIN + "return a*k;}" for q in (
        "float static", "static uniform float", "uniform static float", "float uniform static")]),
    (MAIN + "float k=2;return a*k;}", [MAIN + q + " k=2;return a*k;}" for q in (
        "const float", "float const", "static const float", "float static const", "const float static",
        "static float const", "const const float")]),
    (MAIN + "float k=2;return a*k;}", ["typedef " + q + ";" + MAIN + "T k=2;return a*k;}" for q in (
        "const float T", "float const T", "uniform float T", "float uniform T", "inline float T",
        "float inline T", "const inline float T")]),
    # an alias does not keep the const
    (MAIN + "float k=2;k=3;return a*k;}", ["typedef const float T;" + MAIN + "T k=2;k=3;return a*k;}"]),
    ("struct T{float x;};" + MAIN + "T k={2};return a*k.x;}", [
        "typedef const struct{float x;} T;" + MAIN + "T k={2};return a*k.x;}",
        "typedef struct{float x;} const T;" + MAIN + "T k={2};return a*k.x;}",
        "typedef struct Q{float x;} const T;" + MAIN + "T k={2};return a*k.x;}",
        "struct Q{float x;};typedef const struct Q T;" + MAIN + "T k={2};return a*k.x;}",
        "struct Q{float x;};typedef struct Q const T;" + MAIN + "T k={2};return a*k.x;}"]),
    ("struct S{float x;};float h(float s){return s+1;}" + MAIN + "return a*h(a.x);}",
     [S + q + " h(float s){return s+1;}" + MAIN + "return a*h(a.x);}" for q in (
         "float const", "float uniform", "float static const", "static const float")]),
    (S + "S h(S s){S r;r.x=s.x+1;return r;}" + MAIN + "S s;s.x=a.x;S t=h(s);return a*t.x;}",
     [S + q + " h(S s){S r;r.x=s.x+1;return r;}" + MAIN + "S s;s.x=a.x;S t=h(s);return a*t.x;}" for q in (
         "struct S", "struct S inline", "struct S static", "inline struct S", "static struct S", "const struct S", "S const")]
     + [S + "struct S h(in struct S s){struct S r;r.x=s.x+1;return r;}" + MAIN + "struct S s;s.x=a.x;struct S t=h(s);return a*t.x;}"]),
    (S + "uniform S g;" + MAIN + "return a*g.x;}", [
        S + "struct S g;" + MAIN + "return a*g.x;}", S + "uniform struct S g;" + MAIN + "return a*g.x;}",
        S + "const S g;" + MAIN + "return a*g.x;}", S + "S const g;" + MAIN + "return a*g.x;}",
        S + "extern S g;" + MAIN + "return a*g.x;}", "struct S{float x;} g;" + MAIN + "return a*g.x;}",
        "struct S;" + S + "S g;" + MAIN + "return a*g.x;}"]),
    (S + "uniform S g,h;" + MAIN + "return a*g.x*h.x;}", ["struct S{float x;} g,h;" + MAIN + "return a*g.x*h.x;}"]),
    (S + "uniform S g[2];" + MAIN + "return a*g[1].x;}", [
        "struct S{float x;} g[2];" + MAIN + "return a*g[1].x;}", S + "const S g[2];" + MAIN + "return a*g[1].x;}"]),
    (S + MAIN + "S s=(S)a.x;return a*s.x;}", [S + MAIN + "struct S s=(struct S)a.x;return a*s.x;}"]),
    (S + "struct T{S s;float y;};" + MAIN + "T t;t.s.x=a.x;t.y=2;return a*t.s.x*t.y;}",
     [S + "struct T{struct S s;float const y;};" + MAIN + "T t;t.s.x=a.x;t.y=2;return a*t.s.x*t.y;}"]),
    # members of an entry parameter: uniform decides, the input after it keeps its place
    ("struct S{uniform float k;float4 b;};float4 main(float4 a:@,S s,float4 c):%{return a*s.k+s.b+c;}",
     ["struct S{" + q + " k;float4 b;};float4 main(float4 a:@,S s,float4 c):%{return a*s.k+s.b+c;}" for q in (
         "float uniform", "uniform const float", "const uniform float", "float const uniform", "float uniform const",
         "uniform float const", "const float uniform", "static uniform float", "uniform static float",
         "static const uniform float", "extern uniform float", "uniform extern float")]),
    ("struct S{float4 k,b;};float4 main(float4 a:@,S s,float4 c):%{return a*s.k+s.b+c;}",
     ["struct S{" + q + " k,b;};float4 main(float4 a:@,S s,float4 c):%{return a*s.k+s.b+c;}" for q in (
         "const float4", "float4 const", "static float4", "static const float4", "extern float4")]),
    # a variable named like a type hides it, so (T) is no cast
    ("float4 main(float4 a:@):%{float const k=2;return a*((k)-1);}",
     [d + "float4 main(float4 a:@):%{" + v + "=2;return a*((" + v.split()[-1] + ")-1);}" for d, v in (
         ("typedef float T;", "float const T"), ("typedef float T;", "float static const T"), ("typedef float T;", "const float T"),
         (S, "float const S"), ("", "float const half"), ("", "float const float2"))]),
    ("float4 main(float4 a:@):%{float const k=3,l=2;return a*((l)-k);}",
     [d + "float4 main(float4 a:@):%{" + v + "=2;return a*((" + v.split("=3,")[-1] + ")-k);}" for d, v in (
         ("typedef float T;", "float const k=3,T"), ("typedef float T;", "float const static k=3,T"), ("", "float const k=3,half"))]),
    ("float4 main(float4 a:@):%{float4 r=a;int i=0;for(float k=0,l=2;i<1;i++)r*=((l)-1)+k;return r;}",
     [d + "float4 main(float4 a:@):%{float4 r=a;int i=0;for(" + v + "=2;i<1;i++)r*=((" + v.split(",")[-1] + ")-1)+k;return r;}"
      for d, v in (("typedef float T;", "float k=0,T"), ("typedef float T;", "float const k=0,T"), (S, "float const k=0,S"),
                   ("", "float const k=0,half"), ("typedef float T;", "float k=min(0,1),T"))]),
    ("float4 main(float4 a:@):%{float k[2]={3,4},l=2;return a*((l)-k[1]);}",
     [d + "float4 main(float4 a:@):%{" + v + "=2;return a*((" + v.split(",")[-1] + ")-k[1]);}" for d, v in (
         ("typedef float T;", "float k[2]={3,4},T"), ("typedef float T;", "float const k[2]={3,4},T"),
         ("typedef float T;", "float const k[2]={3,4},j=1,T"), (S, "float const k[2]={3,4},S"), ("", "float k[2]={3,4},half"))]),
    ("float4 main(float4 a:@):%{float4 r=a;if(a.x>0){r=a+1;}float k[2][2]={{3,4},{5,6}},l=2;return r*((l)-k[1][0]);}",
     ["typedef float T;float4 main(float4 a:@):%{float4 r=a;if(a.x>0){r=a+1;}float k[2][2]={{3,4},{5,6}},T=2;return r*((T)-k[1][0]);}"]),
    # behind the first ; and in an argument list T stays the type
    ("typedef float T;float4 main(float4 a:@):%{float4 r=a;float k=0;for(int i=0;i<1;i++,k=(float)-1)r+=max(a,(float)-1);return r+k;}",
     ["typedef float T;float4 main(float4 a:@):%{float4 r=a;float k=0;for(int i=0;i<1;i++,k=(T)-1)r+=max(a,(T)-1);return r+k;}"]),
    # one struct twice in another is no recursion
    ("struct B{float x;};struct A{B p,q;};struct C{A a;B b;};uniform C g;float4 main(float4 a:@):%{return a*g.a.q.x*g.b.x;}",
     ["struct B;struct A{struct B p,q;};struct C{A a;struct B b;};struct B{float x;};uniform C g;"
      "float4 main(float4 a:@):%{return a*g.a.q.x*g.b.x;}"]),
]

REFUSED = [(q + " k=2;" + MAIN + "return a*k;}", text) for q, text in (
    ("static static float", TWICE), ("float static static", TWICE), ("extern float", EXTERN), ("float extern", EXTERN),
    ("extern const float", EXTERN), ("extern static float", BOTH), ("static extern float", BOTH))]
REFUSED += [("extern extern float k;" + MAIN + "return a*k;}", TWICE)]
REFUSED += [(MAIN + q + " k=2;return a*k;}", text) for q, text in (
    ("uniform float", LOCAL), ("float uniform", LOCAL), ("uniform const float", LOCAL), ("const uniform float", LOCAL),
    ("float const uniform", LOCAL), ("static uniform float", LOCAL), ("uniform half", LOCAL), ("uniform float4", LOCAL),
    ("extern float", EXTERN), ("static static float", TWICE), ("float static static", TWICE))]
REFUSED += [
    (MAIN + "uniform float k;return a*k;}", LOCAL), (MAIN + "uniform float k=2;return a;}", LOCAL),
    (S + MAIN + "uniform S k;k.x=2;return a*k.x;}", LOCAL), (MAIN + "{uniform float k=2;a*=k;}return a;}", LOCAL),
    (MAIN + "for(uniform float k=0;k<1;k+=1)a+=a;return a;}", LOCAL)]
REFUSED += [("typedef " + q + ";" + MAIN + "return a;}", TYPEDEF) for q in (
    "static float T", "float static T", "extern float T", "float extern T", "static float const T", "const float static T",
    "struct Q{float x;} static T", "static struct Q{float x;} T", "static struct{float x;} T", "struct{float x;} static T")]
REFUSED += [(q + " k=2;" + MAIN + "k=3;return a*k;}", CONST) for q in (
    "float const", "uniform const float", "const uniform float", "static float const")]
REFUSED += [("const float k;" + MAIN + "k=3;return a*k;}", CONST), (S + "const S k;" + MAIN + "k.x=3;return a*k.x;}", CONST)]
REFUSED += [(MAIN + "float const k=2;k=3;return a*k;}", CONST),
            ("struct Z g;" + MAIN + "return a;}", "unknown type for variable 'g'"), ("typedef float Z;struct Z g;" + MAIN + "return a*g;}", "'Z' is not a struct")]
REFUSED += [(t + MAIN + "return a;}", "contains itself") for t in (
    "struct S{struct S s;};S g;", "struct S;struct S{S s;};S g;", "struct A{struct S s;};struct S{A a;};S g;",
    "struct S{struct S s[2];};S g;", "typedef struct S T;struct S{T s;};S g;", "typedef struct S T;struct S{float x;T s[2];};")]
REFUSED += [("struct matrix g;" + MAIN + "return a*g[0].x;}", "unknown struct 'matrix'")]


def compile_program(compiler, directory, text, vertex):
    source, out = Path(directory, "s.cg"), Path(directory, "out")
    source.write_text(text.replace("@", "POSITION" if vertex else "TEXCOORD0").replace("%", "POSITION" if vertex else "COLOR"))
    out.unlink(missing_ok=True)
    run = subprocess.run([compiler, "-p", "sce_vp_rsx" if vertex else "sce_fp_rsx", "--emit-container", str(out), str(source)],
                         capture_output=True, text=True, timeout=60)
    return run.returncode, run.stderr, out.read_bytes() if out.exists() else None


def main():
    compiler, programs, failures = sys.argv[1], 0, 0

    def fail(text, vertex, why):
        nonlocal failures
        failures += 1
        print("FAIL %s %s: %s" % ("vertex" if vertex else "fragment", text, why))

    with tempfile.TemporaryDirectory() as directory:
        for vertex in (False, True):
            for plain, forms in SAME:
                code, text, want = compile_program(compiler, directory, plain, vertex)
                if code or not want:
                    fail(plain, vertex, "the plain form is refused: " + text[:150])
                    continue
                for form in forms:
                    programs += 1
                    code, text, got = compile_program(compiler, directory, form, vertex)
                    if code or got != want:
                        fail(form, vertex, "exit %d %s" % (code, text[:150] or "another container than the plain form"))
            for form, message in REFUSED:
                programs += 1
                code, text, got = compile_program(compiler, directory, form, vertex)
                errors = [l for l in text.splitlines() if "error:" in l]
                if code != 1 or got is not None or sum(message in l for l in errors) != 1:
                    fail(form, vertex, "exit %d, want one %r: %s" % (code, message, text[:200]))
    print("declaration-qualifier: %d programs, %d failures" % (programs, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

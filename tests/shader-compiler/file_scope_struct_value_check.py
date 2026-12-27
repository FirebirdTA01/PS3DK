#!/usr/bin/env python3
"""Structs that have a value at file scope.

A `static` one is a variable that starts with the value.  Any other one is a
uniform: its members are parameters with defaults in the container.  Programs
are run and their results compared; the defaults are read from the container.
"""
import random
import struct
import sys

import struct_out_parameter_check as base
import struct_result_check as result

TYPES = ("struct Q{float x;float4 y;};struct T{Q i;float2 z;};struct A{float4 k[2];float n;};struct F{float n;};"
         "struct M{float2x2 m;};struct B{int n;bool b;};struct H{int n;half2 h;};\n")
G = "{3,{1,2,3,4}}"
N = "{{3,{1,2,3,4}},{5,6}}"
K = "{{{1,2,3,4},{5,6,7,8}},2}"
READ = "return a*g.x+g.y;"
# File scope, body of main, result for a = 1..4; None: refused.
ROWS = [
    ("static const Q g=%s;" % G, READ, [4, 8, 12, 16]),
    ("static const Q g=Q(3,float4(1,2,3,4));", READ, [4, 8, 12, 16]),
    ("static Q g=%s;" % G, "g.x+=1;" + READ, [5, 10, 15, 20]),
    ("static T g=%s;" % N, "return a*g.i.x+g.z.xyxy;", [8, 12, 14, 18]),
    ("static A g=%s;" % K, "return g.k[1]*g.n+g.k[0]+a;", [12, 16, 20, 24]),
    ("static A g=%s;void P(){g.k[0]=5;}" % K, "P();return g.k[0]*a+g.k[1];", [10, 16, 22, 28]),
    ("static M g={{1,2,3,4}};", "return float4(mul(g.m,a.xy),0,0);", [5, 11, 0, 0]),
    ("static const B g={2,true};", "float4 q[2]={a,a*2};return g.b?q[g.n-1]:a;", [2, 4, 6, 8]),
    ("static Q g=(Q)2;", READ, [4, 6, 8, 10]),
    ("static const T g=(T)0;", "return a+g.i.y+g.z.xyxy;", [1, 2, 3, 4]),
    ("struct R{int x;};static R g={1.7};", "return g.x;", [1] * 4),
    ("struct R{int x[2];};static R g={{1,-1.7}};", "return g.x[1];", [-1] * 4),
    ("static B g={2.5,2};", "return float4(g.n,g.b,a.xy);", [2, 1, 1, 2]),
    ("struct R{bool2 b;};static R g={bool2(0,3)};", "return float4(g.b,a.xy);", [0, 1, 1, 2]),
    # A run-time number that fills the result.
    ("struct R{int x;};", "R g={a.y*1.3};return g.x;", [2] * 4),
    ("", "return (int)(a.y*1.3);", [2] * 4),
    ("", "return (int)(a.y*-1.3);", [-2] * 4),
    ("", "return (unsigned int)(a.z*1.2);", [3] * 4),
    ("", "bool b=a.x>0;return b;", [1] * 4),
    # From another struct, a call, a uniform; one after the other.
    ("static const Q g=%s;static const Q h=g;" % G, "return a*h.x+h.y;", [4, 8, 12, 16]),
    ("static T t=%s;static Q g=t.i;" % N, READ, [4, 8, 12, 16]),
    ("Q P(float x){Q t;t.x=x;t.y=x+1;return t;}static Q g=P(2);", READ, [5, 7, 9, 11]),
    ("float k=2;static Q g={k,{1,2,3,4}};", READ, [3, 6, 9, 12]),
    ("static const Q g=%s;static float m=g.x;" % G, "return a*m;", [3, 6, 9, 12]),
    ("static float n=1;float P(){n+=1;return n;}static Q g={P(),{1,2,3,4}};static float m=n;", "return a*g.x+m;", [4, 6, 8, 10]),
    # Functions, and variables of the same name.
    ("static const Q g=%s;float4 P(float4 a){return a*g.x+g.y;}" % G, "return P(a);", [4, 8, 12, 16]),
    ("static Q g=%s;void P(){g.y.x=9;g.x=1;}" % G, "P();" + READ, [10, 4, 6, 8]),
    ("static Q g=%s;float4 P(){return g.y;}" % G, "Q g;g.x=2;g.y=a;return P()+g.y*g.x;", [3, 6, 9, 12]),
    ("static Q g=%s;float4 P(Q g){return g.y;}" % G, "Q w;w.x=2;w.y=a*2;return P(w)+P(g);", [3, 6, 9, 12]),
    ("static float4 a=7;static Q g={3,a};", READ, [10, 13, 16, 19]),
    ("static const F g={3};", "float4 r=a;for(int i=0;i<g.n;i++)r+=r.yzwx;return r;", [20, 24, 20, 16]),
    ("static const Q g=%s;" % G, "Q w=g;w.x+=1;return a*w.x+g.y;", [5, 10, 15, 20]),
    ("static Q g=%s;" % G, "if(a.x>0)g.y=5;return g.y+a;", [6, 7, 8, 9]),
    ("static Q g=%s;" % G, "return a;", [1, 2, 3, 4]),
    # A static struct with an array and no value.
    ("static A g;", "g.k[0]=a;g.n=2;return g.k[0]*g.n;", [2, 4, 6, 8]),
    ("static A g;void P(float4 a){g.k[0]=a;g.k[1]=a*3;g.n=2;}", "P(a);return g.k[1]*g.n;", [6, 12, 18, 24]),
    # The call for one start value writes another struct.
    ("static Q g;float P(){g.y=7;return 2;}static F n={P()};", "g.y.y=3;return a*n.n+g.y;", [9, 7, 13, 15]),
    ("static A g;float P(){g.k[0]=7;return 2;}static F n={P()};", "return g.k[0]+a*n.n;", [9, 11, 13, 15]),
    ("static Q g;float P(){g.y=7;return 2;}static float n=P();", "g.y.y=3;return a*n+g.y;", [9, 7, 13, 15]),
    ("static T g;void O(){g.i.y.x=5;g.z=1;}float P(){O();g.i.y.yzw=7;return 2;}static F n={P()};",
     "g.z.y=3;return a*n.n+g.i.y+g.z.xyxy;", [8, 14, 14, 18]),
    ("static Q g=%s;float P(){g.y.x=7;return g.y.y;}static F n={P()};" % G, "return a*n.n+g.y;", [9, 6, 9, 12]),
    # A parameter of main hides the struct.
    ("static Q g;float P(){g.y=7;return 2;}static F n={P()};float4 R(){g.y.y=3;return g.y;}",
     "return R()+g.x*n.n;", [9, 5, 9, 9], "float4 g:TEXCOORD0"),
    ("static A g;float P(){g.k[1]=7;return 2;}static F n={P()};float4 R(){return g.k[1];}",
     "return R()+g.x*n.n;", [9, 9, 9, 9], "float4 g:TEXCOORD0"),
    ("static Q g=%s;float4 R(){return g.y;}" % G, "return R()+g.x;", [2, 3, 4, 5], "float4 g:TEXCOORD0"),
    # Written two and three calls deep.
    ("static Q g=%s;void W(){g.y=7;}float P(){W();return 2;}static F n={P()};float4 R(){return g.y;}" % G,
     "return R()+n.n+g;", [10, 11, 12, 13], "float4 g:TEXCOORD0"),
    ("static A g;void W(){g.k[0]=7;}void V(){W();g.k[0].y=1;}float P(){V();return 2;}static F n={P()};"
     "float4 R(){return g.k[0];}", "return R()+n.n+g;", [10, 5, 12, 13], "float4 g:TEXCOORD0"),
    ("static Q g;void W(float4 g){g=1;}void V(){g.y=7;W(g.y);}float P(){V();return 2;}static F n={P()};"
     "float4 R(){return g.y;}", "return R()+n.n+g;", [10, 11, 12, 13], "float4 g:TEXCOORD0"),
    ("static float4 g=1;void W(){g=7;}float P(){W();return 2;}static float n=P();float4 R(){return g;}",
     "return R()+n+g;", [10, 11, 12, 13], "float4 g:TEXCOORD0"),
    ("static float4 g[2]={{1,1,1,1},{2,2,2,2}};void W(){g[1]=7;}float P(){W();return 2;}static float n=P();float4 R(){return g[1];}",
     "return R()+n+g;", [10, 11, 12, 13], "float4 g:TEXCOORD0"),
    ("struct V{float4 y:TEXCOORD0;};static Q g;float P(){g.y=7;return 2;}static F n={P()};float4 R(){g.y.y=3;return g.y;}",
     "g.y.x=2;return R()+g.y*n.n;", [11, 7, 13, 15], "V g"),
    # Uniforms.
    ("uniform Q g=%s;" % G, READ, [4, 8, 12, 16]),
    ("const Q g=%s;" % G, READ, [4, 8, 12, 16]),
    ("Q g=%s;" % G, READ, [4, 8, 12, 16]),
    ("struct V{float x;float4 y;} g=%s;" % G, READ, [4, 8, 12, 16]),
    ("T g=%s;" % N, "return a*g.i.x+g.z.xyxy;", [8, 12, 14, 18]),
    ("A g=%s;" % K, "return g.k[1]*g.n+g.k[0]+a;", [12, 16, 20, 24]),
    ("M g={{1,2,3,4}};", "return float4(mul(g.m,a.xy),0,0);", [5, 11, 0, 0]),
    ("H g={2,{.5,3}};", "return a*g.n+g.h.xyxy;", [2.5, 7, 6.5, 11]),
    ("uniform Q g=(Q)2;", READ, [4, 6, 8, 10]),
    ("static const float c=2;Q g={c*2,{1,2,3,c}};", READ, [5, 10, 15, 18]),
    ("uniform Q g=%s;" % G, "g.x+=1;" + READ, [5, 10, 15, 20]),
    # A parameter of main, of the same struct or of another one, hides it.
    ("struct V{float4 y:TEXCOORD0;};uniform V g={{3,4,5,6}};", "return g.y;", [1, 2, 3, 4], "V g"),
    ("struct V{float4 y:TEXCOORD0;};const V g={{3,4,5,6}};float4 R(){return g.y;}", "return R()*10+g.y;", [31, 42, 53, 64], "V g"),
    ("struct V{float4 y:TEXCOORD0;};uniform V g={{3,4,5,6}};static V h=g;", "return h.y*10+g.y;", [31, 42, 53, 64], "V g"),
    ("struct V{float4 y:TEXCOORD0;};uniform V g={{3,4,5,6}};float4 R(){return g.y;}", "g.y.x=2;return R()*10+g.y;",
     [32, 42, 53, 64], "V g"),
    ("struct V{float4 y:TEXCOORD0;};uniform T g=%s;float4 R(){return g.i.y;}" % N, "return R()*10+g.y;", [11, 22, 33, 44], "V g"),
    ("struct V{float4 y:TEXCOORD0;};static V g={{3,4,5,6}};float4 R(){return g.y;}", "return R()*10+g.y;", [31, 42, 53, 64], "V g"),
    ("uniform Q g=%s;float4 R(){return g.y;}" % G, "return R()*10+g;", [11, 22, 33, 44], "float4 g:TEXCOORD0"),
    ("static const Q g=%s;" % G, "g.x=1;return a*g.x;", None),
    ("const Q g=%s;" % G, "g.x=1;return a*g.x;", None),
    ("static Q g={3};", "return a*g.x;", None),
    ("static Q g={3,{1,2,3,4},5};", "return a*g.x;", None),
    ("uniform float4 u;Q g={3,u};", READ, None),
]
# What the established compiler records.
DEFAULTS = [
    ("Q g=%s;" % G, READ, {"g.x": [3], "g.y": [1, 2, 3, 4]}),
    ("const Q g=%s;" % G, READ, {"g.x": [3], "g.y": [1, 2, 3, 4]}),
    ("uniform Q g=(Q)2;", READ, {"g.x": [2], "g.y": [2, 2, 2, 2]}),
    ("T g=%s;" % N, "return a*g.i.x+g.i.y+g.z.xyxy;", {"g.i.x": [3], "g.i.y": [1, 2, 3, 4], "g.z": [5, 6]}),
]


def defaults(blob):
    count, offset = struct.unpack(">II", blob[12:20])
    found = {}
    for i in range(count):
        entry = struct.unpack(">12I", blob[offset + 48 * i:offset + 48 * i + 48])
        name = blob[entry[4]:blob.index(0, entry[4])].decode()
        if entry[5]:
            found[name] = list(struct.unpack(">4f", blob[entry[5]:entry[5] + 16]))
    return found


def program(stage, scope, body, parameter="float4 a:TEXCOORD0"):
    return "%s%s\nfloat4 main(%s):%s{%s}\n" % (TYPES, scope, parameter, "COLOR" if stage == "fp" else "POSITION", body)


def main():
    jobs = [(sys.argv[1], stage, program(stage, scope, body, *more), want if want is None else [want])
            for stage in ("vp", "fp") for scope, body, want, *more in ROWS]
    # The variables of random programs at file scope; functions use the same
    # names for their parameters.
    rng = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 20261228)
    for _ in range(int(sys.argv[3]) if len(sys.argv) > 3 else 60):
        for kind in (base.Random, result.Random):
            made = kind(rng)
            scope = made.helpers.replace("q[2];};", "q[2];};static N0 s;static N0 t;", 1)
            body = made.body.replace("N0 s;N0 t;", "", 1)
            jobs += [(sys.argv[1], stage, base.program(stage, scope, body), [made.want], "random") for stage in ("vp", "fp")]
    failures = base.report("file-scope-struct-value", jobs)
    for stage in ("vp", "fp"):
        for scope, body, want in DEFAULTS:
            status, blob, message = base.compile_program(sys.argv[1], stage, program(stage, scope, body))
            got = defaults(blob) if status == 0 and blob else message
            if got != {name: value + [0] * (4 - len(value)) for name, value in want.items()}:
                print("FAIL %s defaults of %s: %s, want %s" % (stage, scope, got, want))
                failures = 1
    return failures


if __name__ == "__main__":
    raise SystemExit(main())

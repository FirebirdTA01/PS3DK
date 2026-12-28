"""Structs as `out` and `inout` parameters of a function.

The function works on its own copy of the members, and the members go back to
the caller's variable when it ends, the arguments from left to right.  The
random programs nest such functions and follow every member here; the values
that a program computes are compared with the result.
"""
import math
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

LANES = "xyzw"
INPUTS = {name: [1.0 + 4 * i + k for k in range(4)] for i, name in enumerate("abuv")}
TYPES = ("struct P{float4 p;float2 r;};struct S{float4 q[2];float k;};struct N{P i;float4 q[2];};\n"
         "struct I{float4 a:TEXCOORD0;float4 b:TEXCOORD1;};struct U{float4 k;float4 l;};\n")
VERTEX = "struct O{float4 p:POSITION;float4 c:COLOR;float2 t:TEXCOORD0;};\n"
FRAGMENT = "struct O{float4 p:COLOR0;float4 c:COLOR1;};\n"
W = "P w;w.p=a;w.r=b.xy;"
Z = "S z;z.q[0]=a;z.q[1]=b;z.k=1;"
# a=1..4, b=5..8, u=9..12, v=13..16
VALUES = [
    ("void G(out P t,float4 a){t.p=a*2;t.r=a.xy;}", "P w;G(w,a);return w.p+w.r.xyxy;", [3, 6, 7, 10]),
    ("void G(inout P t){t.p+=1;}", W + "G(w);return w.p+w.r.xyxy;", [7, 9, 9, 11]),
    ("void J(inout P t){t.p*=2;}void G(inout P t){J(t);t.r=t.p.zw;}", W + "G(w);return w.p+w.r.xyxy;", [8, 12, 12, 16]),
    ("void G(inout P t){t.p+=1;}", "N n;n.i.p=a;n.i.r=b.xy;n.q[0]=u;n.q[1]=v;G(n.i);return n.i.p+n.q[1];", [15, 17, 19, 21]),
    ("void G(inout N t){t.i.p+=1;t.q[1]=t.i.p;}",
     "N n;n.i.p=a;n.i.r=b.xy;n.q[0]=u;n.q[1]=v;G(n);return n.q[1]+n.q[0]+n.i.p;", [13, 16, 19, 22]),
    ("void G(out S t,float4 a){for(int i=0;i<2;i++)t.q[i]=a*(i+1);t.k=0;}", "S t;G(t,a);return t.q[1]+t.q[0];", [3, 6, 9, 12]),
    ("void G(inout S t){t.q[1].y=9;}", Z + "G(z);return z.q[1]+z.q[0];", [6, 11, 10, 12]),
    ("void J(inout float4 q[2]){q[0]=q[1]*2;}void G(inout S t){J(t.q);t.q[1]=1;}", Z + "G(z);return z.q[1]+z.q[0];",
     [11, 13, 15, 17]),
    ("void G(inout S t,float c){if(c>0)t.q[0]=9;else t.q[1]=8;}", Z + "G(z,a.x);G(z,-a.x);return z.q[1]*10+z.q[0];", [89] * 4),
    ("void G(inout S t,float c){if(c>0){t.q[0]=1;return;}t.q[1]=8;}", Z + "G(z,-a.x);return z.q[1]*10+z.q[0];",
     [81, 82, 83, 84]),
    # Copies go back from left to right.
    ("void G(inout P x,inout P y){x.p+=1;y.p+=2;}", W + "G(w,w);return w.p;", [3, 4, 5, 6]),
    ("void G(inout float4 x,inout P t){x+=1;t.p+=2;}", W + "G(w.p,w);return w.p;", [3, 4, 5, 6]),
    ("void G(inout P t,inout float4 x){x+=1;t.p+=2;}", W + "G(w,w.p);return w.p;", [2, 3, 4, 5]),
    ("void G(P s,out P t){t.p=1;t.r=s.p.xy;t.p+=s.p;}", W + "G(w,w);return w.p+w.r.xyxy;", [3, 5, 5, 7]),
    ("void G(inout P x,inout P y){P t=x;x=y;y=t;}", W + "P t;t.p=b;t.r=a.xy;G(w,t);return w.p*10+t.p;", [51, 62, 73, 84]),
    # The caller's names are not the function's.
    ("void G(out P w,inout P t){w.p=t.p+1;w.r=2;t.p=7;}", "P t;t.p=a;t.r=b.xy;P w;w.p=b;w.r=0;G(t,w);return t.p*10+w.p;",
     [67, 77, 87, 97]),
    ("static P g;void G(inout P t){t.p+=1;g.p=3;}", "g.p=a;g.r=b.xy;G(g);return g.p;", [2, 3, 4, 5]),
    ("P G(inout P t){P x=t;t.p=1;return x;}", W + "P t=G(w);return t.p*10+w.p;", [11, 21, 31, 41]),
    ("struct T{float4x4 m;float4 v;};void G(inout T t){t.v=mul(t.m,t.v);t.m[1]=t.v;}",
     "T t;t.m=float4x4(a,b,u,v);t.v=a;G(t);return t.v+t.m[1]+t.m[0];", [61, 142, 223, 304]),
    # A new value for all members at once.
    ("void G(inout P t){t=P(t.p.wzyx,t.p.xy);}", W + "G(w);return w.p+w.r.xyxy;", [5, 5, 3, 3]),
    ("", W + "for(int i=0;i<3;i++)w=P(w.p+1,w.p.xy);return w.p+w.r.xyxy;", [7, 9, 9, 11]),
    ("", W + "if(a.x>0)w=P(b,w.p.zw);return w.p+w.r.xyxy;", [8, 10, 10, 12]),
    ("P G(float4 a){P t;t=P(a,a.xy);return t;}", "P w=G(b);return w.p+w.r.xyxy;", [10, 12, 12, 14]),
    ("static P g;void G(float4 a){g=P(a,a.xy);}", "G(b);return g.p+g.r.xyxy;", [10, 12, 12, 14]),
    # The caller's array has the name of a uniform one.
    ("uniform float4 q[2];void G(out float4 x[2]){x[0]=1;x[1]=2;}", "float4 q[2];G(q);return q[1]*10+q[0];", [21] * 4),
    ("struct O{float4 q[2];};uniform O s;void G(out float4 x[2]){x[0]=1;x[1]=2;}",
     "S s;s.k=1;G(s.q);return s.q[1]*10+s.q[0];", [21] * 4),
    # Arrays as such.
    ("void G(out float4 q[2],float4 a){q[0]=a;q[1]=a*3;}", "float4 y[2];G(y,a);return y[1]+y[0];", [4, 8, 12, 16]),
    ("void G(inout float4 q[2]){q[1]+=1;}", "S z;z.q[0]=a;z.q[1]=b;z.k=2;G(z.q);return z.q[1]*z.k;", [12, 14, 16, 18]),
]
A = "float4 a:TEXCOORD0,float4 b:TEXCOORD1"
FILL = "void G(out O o,float4 a){o.p=a;o.c=a*2;REST}\n"
# Whole programs: the first two outputs.
ENTRY = [
    (FILL + "O main(%s){O o;G(o,a);o.c+=b;return o;}" % A, [1, 2, 3, 4], [7, 10, 13, 16]),
    (FILL + "void main(%s,out O o){G(o,a);o.c.y=9;}" % A, [1, 2, 3, 4], [2, 9, 6, 8]),
    (FILL + "void main(%s,out O o){if(a.x>5)G(o,a);else G(o,b);}" % A, [5, 6, 7, 8], [10, 12, 14, 16]),
    ("void G(out O o,float4 a){o=O(a,a*2TAIL);}void main(%s,out O o){G(o,a);}" % A, [1, 2, 3, 4], [2, 4, 6, 8]),
    ("O main(%s){O o;o=O(a,b*2TAIL);return o;}" % A, [1, 2, 3, 4], [10, 12, 14, 16]),
    # An input struct that the function changes.
    ("void J(inout I i){i.a+=i.b;}void main(I i,out O o){J(i);o.p=i.a;o.c=i.b;REST}", [6, 8, 10, 12], [5, 6, 7, 8]),
    ("void J(inout I i){i.a.x=i.b.y;}void main(I i,out O o){J(i);J(i);o.p=i.a;o.c=i.b;REST}", [6, 2, 3, 4], [5, 6, 7, 8]),
    ("uniform U g;float4 R(){return g.k;}void J(inout U i){i.k=1;}"
     "void main(%s,out O o){J(g);o.p=R();o.c=a;REST}" % A, [1] * 4, [1, 2, 3, 4]),
]
TOO_LARGE = "needs more than the 32 vertex registers"
REFUSED = [
    ("void G(inout P t){t.p=1;}", "const P w={a,b.xy};G(w);return w.p;"),
    ("void G(inout P t){t.p=1;}", "S z;G(z);return a;"),
    ("P K(){P t;t.p=1;t.r=1;return t;}void G(inout P t){t.p=1;}", "G(K());return a;"),
]


class Random:
    """A program with functions that call each other, and what it computes."""
    FIELDS = {"p": 4, "r": 2, "q[0]": 4, "q[1]": 4}

    def __init__(self, rng):
        self.rng, self.functions, text = rng, [], []
        for number in range(rng.randint(1, 3)):
            storage = [rng.choice(["inout", "inout", "out"]) for _ in range(rng.randint(1, 2))]
            # The names are the caller's too, in another order.
            names = rng.sample("stw", len(storage))
            body = [("fill", name) for name, kind in zip(names, storage) if kind == "out"]
            body += [self.statement(names) for _ in range(rng.randint(1, 4))]
            text.append("void F%d(%s,float4 x){%s}" % (number, ",".join(
                "%s N0 %s" % pair for pair in zip(storage, names)), "".join(map(self.show, body))))
            self.functions.append((names, body))
        body = [("fill", name) for name in "st"] + [self.statement("st") for _ in range(rng.randint(2, 5))]
        state = {"x": {"": INPUTS["a"]}}
        self.execute(body, state)
        reads = [self.place("st", 1) for _ in range(4)]
        self.helpers = "struct N0{float4 p;float2 r;float4 q[2];};" + "".join(text)
        self.body = "float4 x=a;N0 s;N0 t;" + "".join(map(self.show, body)) + "return float4(%s);" % ",".join(
            map(self.name, reads))
        self.want = [self.read(state, place)[0] for place in reads]

    def place(self, names, width=None):
        field = self.rng.choice([f for f in self.FIELDS if width is None or self.FIELDS[f] >= width])
        width = width or self.rng.randint(1, self.FIELDS[field])
        return self.rng.choice(names), field, tuple(self.rng.sample(range(self.FIELDS[field]), width))

    @staticmethod
    def name(place):
        return "%s.%s.%s" % (place[0], place[1], "".join(LANES[k] for k in place[2]))

    @staticmethod
    def read(state, place):
        return [state[place[0]][place[1]][k] for k in place[2]]

    def statement(self, names, depth=0):
        kind = self.rng.random()
        if self.functions and kind < 0.4:
            number = self.rng.randrange(len(self.functions))
            return "call", number, [self.rng.choice(names) for _ in self.functions[number][0]]
        if depth < 2 and kind < 0.55:
            return ("if", self.place(names, 1), self.rng.randint(1, 12), self.statement(names, depth + 1),
                    self.statement(names, depth + 1) if self.rng.random() < 0.5 else None)
        if kind < 0.65:
            return "copy", self.rng.choice(names), self.rng.choice(names)
        target = self.place(names)
        width = len(target[2])
        return "set", target, self.place(names, width), self.rng.choice([None, self.place(names, width)])

    def show(self, s):
        if s is None:
            return ""
        if s[0] == "fill":
            return "{0}.p=x;{0}.r=x.zw;{0}.q[0]=x+1;{0}.q[1]=x.wzyx;".format(s[1])
        if s[0] == "call":
            return "F%d(%s,x);" % (s[1], ",".join(s[2]))
        if s[0] == "if":
            return "if(%s>%d){%s}else{%s}" % (self.name(s[1]), s[2], self.show(s[3]), self.show(s[4]))
        if s[0] == "copy":
            return "%s=%s;" % s[1:]
        return "%s=%s%s;" % (self.name(s[1]), self.name(s[2]), "+" + self.name(s[3]) if s[3] else "")

    def execute(self, body, state):
        for s in body:
            if s is None:
                continue
            if s[0] == "fill":
                x = state["x"][""]
                state[s[1]] = {"p": x[:], "r": x[2:], "q[0]": [k + 1 for k in x], "q[1]": x[::-1]}
            elif s[0] == "call":
                names, inner = self.functions[s[1]]
                own = {name: {f: v[:] for f, v in state[arg].items()} for name, arg in zip(names, s[2])}
                own["x"] = state["x"]
                self.execute(inner, own)
                for name, arg in zip(names, s[2]):
                    state[arg] = {f: v[:] for f, v in own[name].items()}
            elif s[0] == "if":
                self.execute([s[3] if self.read(state, s[1])[0] > s[2] else s[4]], state)
            elif s[0] == "copy":
                state[s[1]] = {f: v[:] for f, v in state[s[2]].items()}
            else:
                values = self.read(state, s[2])
                if s[3]:
                    values = [p + q for p, q in zip(values, self.read(state, s[3]))]
                for k, value in zip(s[1][2], values):
                    state[s[1][0]][s[1][1]][k] = value


def program(stage, helpers, body):
    return "%s%s\nfloat4 main(%s):%s{%s}\n" % (
        TYPES, helpers, ",".join("float4 %s:TEXCOORD%d" % (n, i) for i, n in enumerate(INPUTS)),
        "COLOR" if stage == "fp" else "POSITION", body)


def compile_program(compiler, stage, text):
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text(text, encoding="utf-8")
        done = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                              capture_output=True, text=True, timeout=30)
        return done.returncode, output.read_bytes() if output.exists() else None, done.stderr


def same(got, want):
    """A number within 1e-5.  The texts "-0" and "+0" want a zero of that sign."""
    if isinstance(want, str):
        return got == 0 and math.copysign(1, got) == float(want[0] + "1")
    return abs(got - want) <= 1e-5


def job(item):
    compiler, stage, text, want, *made = item
    status, blob, message = compile_program(compiler, stage, text)
    if want is None:
        refused = status == 1 and blob is None and ("error:" in message or "refusing" in message)
        return None if refused else "want a refusal, exit %d: %s" % (status, message[-100:])
    if made and stage == "vp" and status == 1 and blob is None and "(vp-register-budget)" in message:
        return TOO_LARGE
    if status or blob is None:
        return "exit %d: %s" % (status, message.strip()[-160:])
    try:
        if stage == "fp":
            inputs = {"TEX%d" % i: value for i, value in enumerate(INPUTS.values())}
            # A register that was never written reads 0 on the hardware, and
            # the compiler leaves out loads of 0 for that reason.
            got = [list(fp_eval.evaluate(blob, inputs, color=k, zero_temps=True)) for k in range(len(want))]
        else:
            outputs = vp.evaluate(blob, {}, inputs={8 + i: value for i, value in enumerate(INPUTS.values())},
                                  binary32=True, predication=True, indexed_constants=True, branches=True)
            got = [list(outputs[k]) for k in range(len(want))]
    except Exception as problem:
        return "not evaluated: %r" % problem
    right = all(len(g) == 4 and all(map(same, g, w)) for g, w in zip(got, want))
    return None if right else "%s, want %s" % (got, want)


def report(name, jobs):
    with ThreadPoolExecutor(2) as pool:
        problems = list(pool.map(job, jobs))
    large = problems.count(TOO_LARGE)
    failures = ["%s %s: %s" % (*item[1:3], problem) for item, problem in zip(jobs, problems)
                if problem and problem != TOO_LARGE]
    # A random vertex program can be too large; more than a few would be a fault.
    if large > len(jobs) // 50:
        failures.append("%d programs: %s" % (large, TOO_LARGE))
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("%s: %d programs, %d too large, %d failures" % (name, len(jobs), large, len(failures)))
    return 1 if failures else 0


def main():
    rng = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 20261226)
    jobs = []
    for stage in ("vp", "fp"):
        jobs += [(stage, program(stage, helpers, body), [want]) for helpers, body, want in VALUES]
        jobs += [(stage, program(stage, *row), None) for row in REFUSED]
        # The third output exists only in the vertex struct.
        jobs += [(stage, TYPES + (VERTEX if stage == "vp" else FRAGMENT) +
                  text.replace("REST", "o.t=0;" if stage == "vp" else "").replace(
                      "TAIL", ",a.xy" if stage == "vp" else ""), list(want)) for text, *want in ENTRY]
    for _ in range(int(sys.argv[3]) if len(sys.argv) > 3 else 150):
        made = Random(rng)
        jobs += [(stage, program(stage, made.helpers, made.body), [made.want], "random") for stage in ("vp", "fp")]
    jobs = [(sys.argv[1], *item) for item in jobs]
    return report("struct-out-parameter", jobs)


if __name__ == "__main__":
    raise SystemExit(main())

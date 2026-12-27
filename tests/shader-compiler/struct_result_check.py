#!/usr/bin/env python3
"""Functions that return a struct: their own parameter, or the result of another call.

`P h(P t){t.p+=1;return t;}` changes its own copy, and `g(h(w))` passes the
struct on without a variable.  The random programs nest such calls, with the
caller's names as parameter names, and follow every member; the values that a
program computes are compared with the result.
"""
import random
import sys

import struct_out_parameter_check as base

W = "P w;w.p=a;w.r=b.xy;"
S = "w.p+w.r.xyxy"
ONE = "P G(P t){t.p+=1;return t;}"
READ = "float4 V(P t){return t.p+t.r.xyxy;}"
# a=1..4, b=5..8, u=9..12, v=13..16
VALUES = [
    ("P G(P t){return t;}", W + "P t=G(w);return t.p+t.r.xyxy;", [6, 8, 8, 10]),
    (ONE, W + "P t=G(w);return t.p*10+w.p;", [21, 32, 43, 54]),
    (ONE, W + "w=G(w);return %s;" % S, [7, 9, 9, 11]),
    (ONE, W + "w=G(G(G(w)));return %s;" % S, [9, 11, 11, 13]),
    (ONE, W + "return G(w).p;", [2, 3, 4, 5]),
    (ONE + READ, W + "return V(G(w))+V(w);", [13, 17, 17, 21]),
    # The parameter has the name of the caller's variable, or of the other one.
    ("P G(P w){w.p+=1;return w;}", W + "P t=G(w);return t.p*10+w.p;", [21, 32, 43, 54]),
    ("P G(P t,P w){t.p+=w.p;return t;}", W + "P t;t.p=b;t.r=a.xy;P x=G(w,t);return x.p*10+x.r.xyxy;", [65, 86, 105, 126]),
    ("P G(P t,P w){t.p+=w.p;return w;}", W + "P t;t.p=b;t.r=a.xy;P x=G(w,t);return x.p*10+x.r.xyxy;", [51, 62, 71, 82]),
    # One returns what another one returns.
    (ONE + "P H(P t){t.p*=2;return G(t);}", W + "w=H(w);return w.p;", [3, 5, 7, 9]),
    (ONE + "P H(P t){return G(G(t));}" + READ, W + "return V(H(w));", [8, 10, 10, 12]),
    ("P K(float4 x){P t;t.p=x;t.r=x.zw;return t;}P H(float4 x){return K(x+1);}", "P w=H(a);return %s;" % S, [6, 8, 8, 10]),
    # Conditions, loops, and a local of the parameter's name.
    ("P G(P t){if(t.p.x>5)t.p=0;else t.r=0;return t;}", W + "w=G(w);return %s;" % S, [1, 2, 3, 4]),
    ("P G(P t){for(int i=0;i<3;i++)t.p+=t.r.xyxy;return t;}", W + "w=G(w);return w.p;", [16, 20, 18, 22]),
    ("P G(P t){{P t;t.p=9;t.r=9;}return t;}", W + "w=G(w);return w.p;", [1, 2, 3, 4]),
    (ONE, W + "if(a.x>0)w=G(w);if(a.x>5)w=G(w);return w.p;", [2, 3, 4, 5]),
    (ONE, W + "for(int i=0;i<3;i++)w=G(w);return w.p;", [4, 5, 6, 7]),
    # inout and const parameters, a prototype, an alias.
    ("P G(inout P t){t.p+=1;return t;}", W + "P t=G(w);t.p+=1;return t.p*10+w.p;", [32, 43, 54, 65]),
    ("P G(const P t){return t;}", W + "return G(w).p;", [1, 2, 3, 4]),
    ("P G(P t);P H(P t){return G(t);}" + ONE, W + "return H(w).p;", [2, 3, 4, 5]),
    ("typedef P Z;Z G(Z t){t.p+=1;return t;}", W + "return G(w).p;", [2, 3, 4, 5]),
    # Structs with an array and with a struct.
    ("S G(S t){t.q[1]+=t.q[0];return t;}float4 V(S t){return t.q[1]*t.k;}",
     "S z;z.q[0]=a;z.q[1]=b;z.k=2;return V(G(z))+V(z);", [22, 28, 34, 40]),
    ("N G(N t){t.i.p+=1;return t;}P H(N t){return t.i;}", "N n;n.i.p=a;n.i.r=b.xy;n.q[0]=u;n.q[1]=v;return H(G(n)).p;", [2, 3, 4, 5]),
    # The arguments from left to right, each once.
    ("static float n=0;P G(P t){n+=1;t.p+=n;return t;}float4 V(P s,P t){return s.p*10+t.p;}",
     W + "return V(G(w),G(w))+n;", [25, 36, 47, 58]),
]

# What follows a return never runs, but it is checked.
VALUES += [
    ("P G(P t){return t;t.p=9;}", W + "return G(w).p;", [1, 2, 3, 4]),
    ("P G(P t){return t;return t;}", W + "return G(w).p;", [1, 2, 3, 4]),
]
REFUSED = [
    ("P G(P t){return t;t.p=NO_SUCH_NAME;}", W + "return G(w).p;"),
    ("P G(P t){return t;return 1;}", W + "return G(w).p;"),
    (ONE + "P H(P t){return G(t);t.p=NO_SUCH_NAME;}", W + "return H(w).p;"),
]


class Random(base.Random):
    def __init__(self, rng):
        self.rng, self.functions, text = rng, [], []
        for number in range(rng.randint(1, 3)):
            # The names are the caller's too, in another order.
            names = rng.sample("stw", rng.randint(1, 2))
            body = [self.statement(names) for _ in range(rng.randint(0, 3))]
            result = self.value(names, 0)
            text.append("N0 F%d(%s,float4 x){%sreturn %s;}" % (number, ",".join("N0 " + n for n in names),
                                                             "".join(map(self.show, body)), self.write(result)))
            self.functions.append((names, body, result))
        body = [("fill", name) for name in "st"] + [self.statement("st") for _ in range(rng.randint(2, 4))]
        state = {"x": base.INPUTS["a"]}
        self.execute(body, state)
        reads = [self.place("st", 1) for _ in range(4)]
        self.helpers = "struct N0{float4 p;float2 r;float4 q[2];};" + "".join(text)
        self.body = "float4 x=a;N0 s;N0 t;" + "".join(map(self.show, body)) + "return float4(%s);" % ",".join(
            map(self.name, reads))
        self.want = [self.read(state, place)[0] for place in reads]

    def value(self, names, depth):
        """A struct: a variable, or a call with structs as arguments."""
        if self.functions and depth < 3 and self.rng.random() < (0.8 if depth == 0 else 0.45):
            number = self.rng.randrange(len(self.functions))
            return "call", number, [self.value(names, depth + 1) for _ in self.functions[number][0]]
        return "name", self.rng.choice(names)

    def write(self, v):
        return v[1] if v[0] == "name" else "F%d(%s,x)" % (v[1], ",".join(map(self.write, v[2])))

    def statement(self, names, depth=0):
        kind = self.rng.random()
        if kind < 0.45:
            return "copy", self.rng.choice(names), self.value(names, 0)
        if depth < 1 and kind < 0.6:
            return ("if", self.place(names, 1), self.rng.randint(1, 12), self.statement(names, 1),
                    self.statement(names, 1) if self.rng.random() < 0.5 else None)
        target = self.place(names)
        width = len(target[2])
        return "set", target, self.place(names, width), self.rng.choice([None, self.place(names, width)])

    def show(self, s):
        return "%s=%s;" % (s[1], self.write(s[2])) if s and s[0] == "copy" else super().show(s)

    def result(self, v, state):
        if v[0] == "name":
            return {f: x[:] for f, x in state[v[1]].items()}
        names, body, result = self.functions[v[1]]
        own = dict(zip(names, [self.result(arg, state) for arg in v[2]]), x=state["x"])
        self.execute(body, own)
        return self.result(result, own)

    def execute(self, body, state):
        for s in body:
            if s is None:
                continue
            if s[0] == "copy":
                state[s[1]] = self.result(s[2], state)
            elif s[0] == "if":
                self.execute([s[3] if self.read(state, s[1])[0] > s[2] else s[4]], state)
            elif s[0] == "fill":
                x = state["x"]
                state[s[1]] = {"p": x[:], "r": x[2:], "q[0]": [k + 1 for k in x], "q[1]": x[::-1]}
            else:
                super().execute([s], state)


def main():
    rng = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 20261227)
    jobs = [(stage, base.program(stage, helpers, body), [want]) for stage in ("vp", "fp") for helpers, body, want in VALUES]
    jobs += [(stage, base.program(stage, *row), None) for stage in ("vp", "fp") for row in REFUSED]
    for _ in range(int(sys.argv[3]) if len(sys.argv) > 3 else 150):
        made = Random(rng)
        jobs += [(stage, base.program(stage, made.helpers, made.body), [made.want], "random") for stage in ("vp", "fp")]
    return base.report("struct-result", [(sys.argv[1], *item) for item in jobs])


if __name__ == "__main__":
    raise SystemExit(main())

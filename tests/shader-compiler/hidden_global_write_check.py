#!/usr/bin/env python3
"""File-scope variables that functions write while a caller hides the name.

main and the functions have parameters and locals with the names of the
file-scope variables, in random combinations, and call each other several
levels deep.  A write to a file-scope variable must be seen by every later
read of it, and never by the variable that hides it.
"""
import random
import sys

import struct_out_parameter_check as base

NAMES = "gh"
KINDS = {
    "scalar": ("static float4 %s=V;", "%s"),
    "array": ("static float4 %s[2]={V,V};", "%s[0]"),
    "struct": ("static P %s={V,0};", "%s.p"),
    "struct array": ("static S %s={{V,V},0};", "%s.q[0]"),
    "array of structs": ("static P %s[2]={{V,0},{V,0}};", "%s[1].p"),
}


class Program:
    def __init__(self, rng):
        self.rng, self.functions, text = rng, [], []
        self.kinds = {n: rng.choice(list(KINDS)) for n in NAMES}
        start = {n: rng.randint(1, 9) for n in NAMES}
        for number in range(rng.randint(2, 4)):
            hidden = [n for n in NAMES if rng.random() < 0.35]
            body = [self.statement(hidden) for _ in range(rng.randint(1, 3))]
            result = rng.choice(NAMES)
            text.append("float4 F%d(%s){%sreturn %s;}" % (
                number, ",".join("float4 " + n for n in hidden + ["x"]), "".join(map(self.show, body)),
                self.name(result, hidden)))
            self.functions.append((hidden, body, result))
        hidden = [n for n in NAMES if rng.random() < 0.6]
        body = [self.statement(hidden) for _ in range(rng.randint(2, 5))]
        # One function per variable reads what is behind the hidden name.
        text += ["float4 R%s(){return %s;}" % (n, self.name(n, [])) for n in NAMES]
        self.scope = "".join((KINDS[self.kinds[n]][0] % n).replace("V", "{%s}" % ",".join([str(start[n])] * 4)) for n in NAMES) + "".join(text)
        self.body = "float4 x=a.x;%s%sreturn Rg()+Rh()*10%s;" % (
            "".join("float4 %s=b;" % n for n in hidden), "".join(map(self.show, body)),
            "".join("+%s*100" % n for n in hidden))
        self.state = dict(start)
        own = dict({n: 5 for n in hidden}, x=1)
        self.execute(body, own)
        self.want = [self.state["g"] + 10 * self.state["h"] + 100 * sum(own[n] for n in hidden)] * 4

    def name(self, n, hidden):
        return n if n in hidden or n == "x" else KINDS[self.kinds[n]][1] % n

    def statement(self, hidden, depth=0):
        kind = self.rng.random()
        if self.functions and kind < 0.5:
            number = self.rng.randrange(len(self.functions))
            count = len(self.functions[number][0]) + 1
            return "call", self.rng.choice(NAMES), number, [self.rng.choice("ghx") for _ in range(count)], hidden
        if depth == 0 and kind < 0.65:
            return "if", self.rng.random() < 0.5, self.statement(hidden, 1), hidden
        if depth == 0 and kind < 0.75:
            # A local of a block hides the name up to the end of the block.
            n = self.rng.choice(NAMES)
            return "block", n, self.rng.randint(1, 9), self.statement(hidden + [n], 1), hidden
        return "set", self.rng.choice(NAMES), self.rng.choice("ghx"), self.rng.randint(1, 9), hidden

    def show(self, s):
        hidden = s[-1]
        if s[0] == "set":
            return "%s=%s+%d;" % (self.name(s[1], hidden), self.name(s[2], hidden), s[3])
        if s[0] == "call":
            return "%s=F%d(%s);" % (self.name(s[1], hidden), s[2], ",".join(self.name(n, hidden) for n in s[3]))
        if s[0] == "if":
            return "if(x.x%s-99999){%s}" % (">" if s[1] else "<", self.show(s[2]))
        return "{float4 %s=%d;%s}" % (s[1], s[2], self.show(s[3]))

    def execute(self, body, own):
        read = lambda n: own[n] if n in own else self.state[n]

        def write(n, value):
            (own if n in own else self.state)[n] = value
        for s in body:
            if s[0] == "set":
                write(s[1], read(s[2]) + s[3])
            elif s[0] == "call":
                hidden, inner, result = self.functions[s[2]]
                frame = dict(zip(hidden + ["x"], [read(n) for n in s[3]]))
                self.execute(inner, frame)
                write(s[1], frame[result] if result in frame else self.state[result])
            elif s[0] == "if":
                if s[1]:
                    self.execute([s[2]], own)
            else:
                before = own.get(s[1])
                own[s[1]] = s[2]
                self.execute([s[3]], own)
                if before is None:
                    del own[s[1]]
                else:
                    own[s[1]] = before


def text(stage, made):
    return ("struct P{float4 p;float k;};struct S{float4 q[2];float k;};\n%s\nfloat4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1)"
            ":%s{%s}\n" % (made.scope, "COLOR" if stage == "fp" else "POSITION", made.body)).replace("=b;", "=b.x;")


def main():
    rng = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 20261229)
    jobs = []
    for _ in range(int(sys.argv[3]) if len(sys.argv) > 3 else 200):
        made = Program(rng)
        if max(made.want) < 1 << 20:
            jobs += [(sys.argv[1], stage, text(stage, made), [made.want], "random") for stage in ("vp", "fp")]
    return base.report("hidden-global-write", jobs)


if __name__ == "__main__":
    raise SystemExit(main())

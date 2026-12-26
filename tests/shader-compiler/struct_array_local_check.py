"""Local arrays of structs: `Light l[2]; l[1].color = ...`.

Each element is a struct variable of its own, chosen by an index that is known
while the program is compiled.  The random programs use such arrays in loops,
branches, copies and functions and follow every member here; the values that a
program computes are compared with the result.
"""
import random
import sys

import struct_out_parameter_check as common

Z = "P z[2];z[0].p=a;z[0].r=a.xy;z[1].p=b;z[1].r=b.xy;"
# a=1..4, b=5..8, u=9..12, v=13..16
VALUES = [
    ("", Z + "z[0]=z[1];return z[0].p+z[0].r.xyxy;", [10, 12, 12, 14]),
    ("", Z + "P w;w.p=u;w.r=v.xy;z[1]=w;return z[1].p+z[1].r.xyxy;", [22, 24, 24, 26]),
    ("", Z + "z[1].p.yx=a.zw;return z[1].p;", [4, 3, 7, 8]),
    ("", Z + "z[1].p*=2;z[1].r.x++;return z[1].p+z[1].r.xyxy;", [16, 18, 20, 22]),
    ("", Z + "if(a.x>0)z[1].p=9;else z[0].p=8;return z[1].p+z[0].p;", [10, 11, 12, 13]),
    ("", Z + "P y[2]=z;y[0].p=9;return y[1].p+z[0].p;", [6, 8, 10, 12]),
    ("", "P z[2]={{a,b.xy},{b,a.xy}};return z[1].p+z[0].r.xyxy;", [10, 12, 12, 14]),
    ("", "P w;w.p=a;w.r=b.xy;P z[]={w,{b,a.xy}};return z[0].p+z[1].r.xyxy;", [2, 4, 4, 6]),
    ("float4 G(P t){return t.p+t.r.xyxy;}", Z + "return G(z[1]);", [10, 12, 12, 14]),
    ("float4 G(P t[2]){t[1].p=9;return t[1].p;}", Z + "float4 k=G(z);return z[1].p+k;", [14, 15, 16, 17]),
    ("float4 G(P z[2]){z[1].p=z[0].p;return z[1].p;}", Z + "float4 k=G(z);return z[1].p*10+k;", [51, 62, 73, 84]),
    ("float4 G(P t[2],int i){if(t[i].p.x>3)return t[1-i].p;t[i].p=9;return t[i].p;}",
     Z + "return G(z,0)+G(z,1)*10;", [19, 29, 39, 49]),
    # Copies go back from left to right.
    ("void G(inout P y[2],inout P t[2]){y[0].p=7;t[1].p=5;}", Z + "G(z,z);return z[0].p*10+z[1].p;", [15, 25, 35, 45]),
    ("void G(inout P y,inout P t[2]){y.p=7;t[0].p=5;}", Z + "G(z[1],z);return z[0].p*10+z[1].p;", [55, 56, 57, 58]),
    ("void G(inout P t[2],inout P y){y.p=7;t[0].p=5;}", Z + "G(z,z[1]);return z[0].p*10+z[1].p;", [57] * 4),
    # Other variables of the same name.
    ("", Z + "{P z[2];z[0].p=u;z[1].p=v;z[0].p+=z[1].p;}return z[0].p+z[1].p;", [6, 8, 10, 12]),
    ("", Z + "{float4 z[2];z[0]=u;z[1]=v;z[0]+=z[1];}return z[0].p+z[1].p;", [6, 8, 10, 12]),
    ("", "float4 s=0;for(int i=0;i<3;i++){P z[2];z[0].p=a*i;z[1].p=b;s+=z[0].p+z[1].p;}return s;", [18, 24, 30, 36]),
    # Indices.
    ("static const int K=1;", Z + "const int k=1;return z[K].p+z[k-1].p;", [6, 8, 10, 12]),
    ("", Z + "return z[1.7].p;", [5, 6, 7, 8]),
    # A function built without its caller does not know the element, and takes no
    # other one for it: only the program itself may be out of range.
    ("float K(int i){P z[2];z[0].p=100000.;z[1].p=0;return sin(z[i].p.x);}", "return a+K(1);", [1, 2, 3, 4]),
    ("float K(int i){P z[2];z[0].p=100000.;z[1].p=0;z[i].p=0;return sin(z[0].p.x);}", "return a+K(0);", [1, 2, 3, 4]),
    ("float K(int i){P z[2];z[0].p=0;z[1].p=0;z[i].p=100000.;return sin(z[0].p.x);}", "return a+K(1);", [1, 2, 3, 4]),
    ("float K(int i){P z[2];z[0].k=100000.;z[1].k=0.;z[i].k=0.;return sin(z[0].k);}".replace("P z", "S z"),
     "return a+K(0);", [1, 2, 3, 4]),
    ("static int i;float F(){i=1;return 0;}", Z + "i=0;F();return z[i].p;", [5, 6, 7, 8]),
    # Stores to an element that only the caller knows.
    ("void J(inout P t){t.p+=2;}float4 H(int i,float4 a,float4 b){P z[2];z[0].p=a;z[1].p=b;J(z[i]);return z[0].p*10+z[1].p;}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("void K(inout P t){t.p+=2;}void J(inout P t){K(t);}float4 H(int i,float4 a,float4 b){P z[2];z[0].p=a;z[1].p=b;J(z[i]);return z[0].p*10+z[1].p;}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("float4 H(int i,float4 a,float4 b){P z[2];z[0].p=a;z[1].p=b;z[i].p+=2;return z[0].p*10+z[1].p;}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("float4 H(int i,float4 a,float4 b){P z[2];z[0].p=a;z[1].p=b;if(a.x>0)z[i].p+=2;return z[0].p*10+z[1].p;}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("void J(inout P t){t.p+=2;}float4 H(int i,float4 a,float4 b){P z[2];z[0].p=a;z[1].p=b;if(a.x>0)J(z[i]);return z[0].p*10+z[1].p;}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("float4 H(int i,float4 a,float4 b){P z[2];z[0].p=a;z[1].p=b;for(int k=0;k<2;k++)z[i].p+=1;return z[0].p*10+z[1].p;}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("float4 H(int i,float4 a,float4 b){P z[2];z[0].p=a;z[1].p=b;P t=z[i];t.p+=2;z[i]=t;return z[0].p*10+z[1].p;}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("float4 H(int i,float4 a,float4 b){S z[2];z[0].q[0]=a;z[1].q[0]=b;z[i].q[0]+=2;return z[0].q[0]*10+z[1].q[0];}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("void J(inout S t){t.q[0]+=2;}float4 H(int i,float4 a,float4 b){S z[2];z[0].q[0]=a;z[1].q[0]=b;J(z[i]);return z[0].q[0]*10+z[1].q[0];}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("void J(inout float4 t[2]){t[0]+=2;}float4 H(int i,float4 a,float4 b){S z[2];z[0].q[0]=a;z[1].q[0]=b;J(z[i].q);return z[0].q[0]*10+z[1].q[0];}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("float4 H(int i,float4 a,float4 b){S z[2];z[0].q[0]=a;z[1].q[0]=b;if(a.x>0)z[i].q[0]+=2;return z[0].q[0]*10+z[1].q[0];}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("float4 H(int i,float4 a,float4 b){S z[2];z[0].q[0]=a;z[1].q[0]=b;for(int k=0;k<2;k++)z[i].q[0]+=1;return z[0].q[0]*10+z[1].q[0];}",
     "return H(1,a,b);", [17, 28, 39, 50]),
    ("float4 J(P t){return t.p+t.r.xyxy;}float4 H(int i,float4 a,float4 b){" + Z + "return J(z[i]);}",
     "return H(1,a,b)*10+H(0,a,b);", [102, 124, 124, 146]),
    ("float4 J(P t){return t.p;}float4 H(int i,float4 a){P z[2];z[i].p=a;z[1-i].p=1;return J(z[0]);}",
     "return H(0,a)*10+H(1,a);", [11, 21, 31, 41]),
    ("float4 J(S t){return t.q[1]*t.k;}float4 H(int i,float4 a){S z[2];z[i].q[1]=a;z[i].k=2;z[1-i]=z[i];return J(z[0]);}",
     "return H(0,a)*10+H(1,a);", [22, 44, 66, 88]),
    # Only an omitted argument is evaluated.
    ("static int i;float F(int x=(i=1),int y=2){return x+y;}", Z + "i=0;return (F(0),z[i].p);", [1, 2, 3, 4]),
    ("static int i;float F(int x=(i=1),int y=2){return x+y;}", Z + "i=0;return (F(0,2),z[i].p);", [1, 2, 3, 4]),
    # A loop whose number of passes is not known.
    ("", Z + "for(int i=0;i<a.w;i++){P t=z[0];z[0]=z[1];z[1]=t;z[0].p+=1;}return z[1].p;", [7, 8, 9, 10]),
    ("struct T{float2x2 m;};", "T z[2];z[1].m=float2x2(a.x,a.y,a.z,a.w);z[0]=z[1];z[0].m[1].x=9;z[0].m._m00=8;"
     "return float4(z[0].m[0],z[0].m[1])+float4(z[1].m[0],z[1].m[1])*10;", [18, 22, 39, 44]),
]
REFUSED = [
    # A function changes the index in the same statement.
    ("static int i;float F(){i=1;return 0;}", Z + "i=0;return (F(),z[i].p);"),
    ("static int i;float F(){i=1;return 0;}", Z + "i=0;return (F(),z[i].p=a,z[1].p);"),
    ("static int i;float J(){i=1;return 0;}float F(){return J();}", Z + "i=0;return (F(),z[i].p);"),
    ("static int i;float F(int n=(i=1)){return n;}", Z + "i=0;return (F(),z[i].p);"),
    ("static int i;float F(int x=(i=1),int y=2){return x+y;}", Z + "i=0;return (F(0),F(),z[i].p);"),
    ("", Z + "return z[2].p;"),
    ("", Z + "return z[-1].p;"),
    ("uniform int k;", Z + "return z[k].p;"),
    ("", Z + "for(int i=0;i<a.y;i++)z[i].p=u;return z[1].p;"),
    # The index would have to be read before the statement changes it.
    ("", Z + "int i=0;return z[i++].p*10+z[i].p;"),
    ("", Z + "int i=0;z[i].p=(i=1);return z[0].p+z[1].p;"),
    ("", "P z[2]={{a,b.xy}};return z[0].p;"),
    ("", "P z[2]={a,b};return z[1].p;"),
]


class Random:
    FIELDS = {"p": 4, "r": 2, "q[0]": 4, "q[1]": 4}

    def __init__(self, rng):
        self.rng, self.size, self.functions, self.counter, text = rng, rng.randint(2, 3), [], None, []
        for number in range(rng.randint(0, 2)):
            single, storage, name = rng.random() < 0.33, rng.choice(["", "inout "]), rng.choice("zyt")
            body = [self.statement([name], 0, single) for _ in range(rng.randint(1, 3))]
            text.append("void F%d(%sN0 %s%s,float4 x){%s}" % (
                number, storage, name, "" if single else "[%d]" % self.size, "".join(map(self.show, body))))
            self.functions.append((single, storage, name, body))
        body = [("fill", "z"), ("fill", "y")]
        body += [self.statement("zy", 0, False) for _ in range(rng.randint(2, 6))]
        state = {"x": common.INPUTS["a"]}
        self.execute(body, state, {})
        reads = [self.place("zy", False, 1) for _ in range(4)]
        self.helpers = "struct N0{float4 p;float2 r;float4 q[2];};" + "".join(text)
        self.body = "float4 x=a;N0 z[%d];N0 y[%d];" % (self.size, self.size) + "".join(map(self.show, body))
        self.body += "return float4(%s);" % ",".join(map(self.name, reads))
        self.want = [self.read(state, place, {})[0] for place in reads]

    # An element is (array, index); the index is None for a single struct.
    def element(self, names, single):
        index = None if single else self.rng.randrange(self.size)
        if self.counter and not single:
            index = self.rng.choice([self.counter, self.counter, index, "%d-%s" % (self.size - 1, self.counter)])
        return self.rng.choice(names), index

    def place(self, names, single, width=None):
        field = self.rng.choice([f for f in self.FIELDS if width is None or self.FIELDS[f] >= width])
        width = width or self.rng.randint(1, self.FIELDS[field])
        return self.element(names, single), field, self.rng.sample(range(self.FIELDS[field]), width)

    def statement(self, names, depth, single):
        rng, kind = self.rng, self.rng.random()
        if self.functions and kind < 0.25:
            number = rng.randrange(len(self.functions))
            if self.functions[number][0]:
                return "call", number, self.element(names, single)
            if not single:
                return "call", number, (rng.choice(names), None)
        if depth < 2 and kind < 0.4:
            return ("if", self.place(names, single, 1), rng.randint(1, 12), self.statement(names, depth + 1, single),
                    self.statement(names, depth + 1, single) if rng.random() < 0.5 else None)
        if depth < 2 and kind < 0.55 and not self.counter:
            self.counter = "i"
            body = [self.statement(names, depth + 1, single) for _ in range(rng.randint(1, 2))]
            self.counter = None
            return "for", body
        if kind < 0.65:
            return "copy", self.element(names, single), self.element(names, single)
        if kind < 0.7 and not single:
            return "whole", rng.choice(names), rng.choice(names)
        target = self.place(names, single)
        width = len(target[2])
        return "set", target, self.place(names, single, width), rng.choice([None, self.place(names, single, width)])

    @staticmethod
    def element_name(element):
        return element[0] if element[1] is None else "%s[%s]" % element

    def name(self, place):
        return "%s.%s.%s" % (self.element_name(place[0]), place[1], "".join(common.LANES[k] for k in place[2]))

    def show(self, s):
        if s is None:
            return ""
        if s[0] == "fill":
            return ("for(int k=0;k<%d;k++){Z[k].p=x+k;Z[k].r=x.zw*k;Z[k].q[0]=x+1;Z[k].q[1]=x.wzyx+k;}"
                    % self.size).replace("Z", s[1])
        if s[0] == "call":
            return "F%d(%s,x);" % (s[1], self.element_name(s[2]))
        if s[0] == "if":
            return "if(%s>%d){%s}else{%s}" % (self.name(s[1]), s[2], self.show(s[3]), self.show(s[4]))
        if s[0] == "for":
            return "for(int i=0;i<%d;i++){%s}" % (self.size, "".join(map(self.show, s[1])))
        if s[0] == "copy":
            return "%s=%s;" % (self.element_name(s[1]), self.element_name(s[2]))
        if s[0] == "whole":
            return "%s=%s;" % s[1:]
        return "%s=%s%s;" % (self.name(s[1]), self.name(s[2]), "+" + self.name(s[3]) if s[3] else "")

    def find(self, state, element, counters):
        name, index = element
        if index is None:
            return state[name]
        if isinstance(index, str):
            index = counters["i"] if index == "i" else self.size - 1 - counters["i"]
        return state[name][index]

    def read(self, state, place, counters):
        return [self.find(state, place[0], counters)[place[1]][k] for k in place[2]]

    def execute(self, body, state, counters):
        def copy(value):
            return [copy(v) for v in value] if isinstance(value, list) else {f: v[:] for f, v in value.items()}

        for s in body:
            if s is None:
                continue
            if s[0] == "fill":
                x = state["x"]
                state[s[1]] = [{"p": [v + k for v in x], "r": [v * k for v in x[2:]], "q[0]": [v + 1 for v in x],
                                "q[1]": [v + k for v in x[::-1]]} for k in range(self.size)]
            elif s[0] == "call":
                single, storage, name, inner = self.functions[s[1]]
                argument = self.find(state, s[2], counters)
                own = {name: copy(argument), "x": state["x"]}
                self.execute(inner, own, {})
                if storage and single:
                    argument.update(own[name])
                elif storage:
                    state[s[2][0]] = own[name]
            elif s[0] == "if":
                taken = self.read(state, s[1], counters)[0] > s[2]
                self.execute([s[3] if taken else s[4]], state, counters)
            elif s[0] == "for":
                for k in range(self.size):
                    self.execute(s[1], state, {"i": k})
            elif s[0] == "copy":
                self.find(state, s[1], counters).update(copy(self.find(state, s[2], counters)))
            elif s[0] == "whole":
                state[s[1]] = copy(state[s[2]])
            else:
                values = self.read(state, s[2], counters)
                if s[3]:
                    values = [p + q for p, q in zip(values, self.read(state, s[3], counters))]
                for k, value in zip(s[1][2], values):
                    self.find(state, s[1][0], counters)[s[1][1]][k] = value


def main():
    rng = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 20261226)
    rows = [(helpers, body, [want]) for helpers, body, want in VALUES] + [(*row, None) for row in REFUSED]
    for _ in range(int(sys.argv[3]) if len(sys.argv) > 3 else 200):
        made = Random(rng)
        rows.append((made.helpers, made.body, [made.want], "random"))
    jobs = [(sys.argv[1], stage, common.program(stage, helpers, body), want, *made)
            for helpers, body, want, *made in rows for stage in ("vp", "fp")]
    return common.report("struct-array-local", jobs)


if __name__ == "__main__":
    raise SystemExit(main())

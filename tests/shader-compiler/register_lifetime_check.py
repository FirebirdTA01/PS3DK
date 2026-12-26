"""A register belongs to a value until its last write, not only its last read.

Single numbers share a register.  When the last of them was a value that nothing
reads, its write came after the last read of the register, which already held
another value: `float4 r = c ? float4(v.w, ...) : ...; float p = d ? v.x : a.y;`
returned a.y for r.x.  A value that is never read keeps its register until its last
write as well.  Random programs of selects and of sums around a loop, most with values
that are never read, are followed here and compared by value.
"""
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

NAMES, LANES = "abuv", "xyzw"
INPUTS = {name: [1.0 + 4 * i + k for k in range(4)] for i, name in enumerate(NAMES)}
SOURCES = {"%s.%s" % (name, LANES[k]): INPUTS[name][k] for name in NAMES for k in range(4)}
FOUND = """float x,y,z;if(a.x>2){float4 t=float4(a.w,b.z,u.z,a.x);y=t.z;x=t.x;z=t.w;}
else{float4 t=float4(b.w,u.w,u.w,u.w);y=t.z;x=t.x;z=t.w;}
float4 s=float4(u.x,a.x,a.x,a.x);float4 q;if(a.x>0)q=float4(b.z,s.w,s.y,s.z);else q=float4(b.x,s.w,s.y,s.z);
float4 r;if(a.x>0)r=float4(v.w,y,u.z,x);else r=float4(v.w,y,u.y,x);
float p;if(a.x>2)p=v.x;else p=a.y;float4 n=float4(p,s.x,z,u.x);return float4(n.z,q.w,r.x,1);"""

# A value that nothing reads and that two paths write, next to a loop that runs:
# its second write destroyed t.
UNREAD = """float4 y=a;for(int i=0;i<40;i++){y=y+b;float pp;if(v.w>2)pp=a.x;else pp=u.y;}
float p;if(a.x>0)p=b.x;else p=a.x;float4 t=b*u;float4 x=y+u;
float q;if(a.y>1)q=a.x;else q=b.y;return x+t+v;"""


def loop_program(rng):
    """Sums and products around a loop that runs, with values that nothing reads."""
    known, code = {name: list(INPUTS[name]) for name in NAMES}, []

    def unread(number):
        code.append("float n%d;if(%s.%s>%d)n%d=%s.%s;else n%d=%s.%s;" % (
            number, rng.choice(NAMES), rng.choice(LANES), rng.choice([0, 3, 9, 99]), number, rng.choice(NAMES),
            rng.choice(LANES), number, rng.choice(NAMES), rng.choice(LANES)))

    def value(number):
        left, right, op = rng.choice(list(known)), rng.choice(list(known)), rng.choice("+-")
        code.append("float4 t%d=%s%s%s;" % (number, left, op, right))
        known["t%d" % number] = [x + y if op == "+" else x - y for x, y in zip(known[left], known[right])]

    start, step = rng.choice(NAMES), rng.choice(NAMES)
    code.append("float4 y=%s;for(int i=0;i<40;i++){y=y+%s;float m;if(v.w>2)m=a.x;else m=u.y;}" % (start, step))
    known["y"] = [x + 40 * d for x, d in zip(INPUTS[start], INPUTS[step])]
    for number in range(rng.randint(3, 9)):
        (unread if rng.random() < 0.5 else value)(number)
    read = [rng.choice(list(known)) for _ in range(4)]
    return "".join(code) + "return %s;" % "+".join(read), [sum(known[r][k] for r in read) for k in range(4)]


def random_program(rng):
    known, code = dict(SOURCES), []

    def pick():
        # later values more often: longer chains keep more registers busy
        names = list(known)
        return rng.choice(names[16:] if len(names) > 16 and rng.random() < 0.5 else names)

    for number in range(rng.randint(5, 12)):
        width, name = rng.choice([1, 1, 1, 2, 4]), "t%d" % number
        taken, limit = rng.choice([(True, 0), (False, 2)])
        arms = [[pick() for _ in range(width)] for _ in range(2)]
        kind = "float" if width == 1 else "float%d" % width
        text = [arm[0] if width == 1 else "%s(%s)" % (kind, ",".join(arm)) for arm in arms]
        if rng.random() < 0.2:
            code.append("%s %s=%s;" % (kind, name, text[0]))
            taken = True
        elif rng.random() < 0.5:
            code.append("%s %s;if(a.x>%d)%s=%s;else %s=%s;" % (kind, name, limit, name, text[0], name, text[1]))
        else:
            code.append("%s %s=a.x>%d?%s:%s;" % (kind, name, limit, text[0], text[1]))
        for lane, value in enumerate(arms[0 if taken else 1]):
            known[name if width == 1 else "%s.%s" % (name, LANES[lane])] = known[value]
    read = [pick() for _ in range(4)]
    return "".join(code) + "return float4(%s);" % ",".join(read), [known[r] for r in read]


def job(item):
    compiler, stage, body, want = item
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text("float4 main(%s):%s{%s}\n" % (
            ",".join("float4 %s:TEXCOORD%d" % (n, i) for i, n in enumerate(NAMES)),
            "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
        done = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                              capture_output=True, text=True, timeout=30)
        if done.returncode or not output.exists():
            return "exit %d: %s" % (done.returncode, done.stderr.strip()[-120:])
        blob = output.read_bytes()
    try:
        if stage == "fp":
            got = list(fp_eval.evaluate(blob, {"TEX%d" % i: INPUTS[n] for i, n in enumerate(NAMES)}))
        else:
            got = list(vp.evaluate(blob, {}, inputs={8 + i: INPUTS[n] for i, n in enumerate(NAMES)}, binary32=True,
                                   predication=True, indexed_constants=True, branches=True)[0])
    except (AssertionError, fp_eval.Unmodelled, fp_eval.UndefinedValue) as problem:
        return "not evaluated: %r" % problem
    return None if len(got) == 4 and all(abs(g - w) <= 1e-5 for g, w in zip(got, want)) else "%s, want %s" % (got, want)


def main():
    seed, count = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (20261226, 200)
    rng = random.Random(seed)
    programs = [(FOUND, [12, 1, 16, 1]), (UNREAD, [268, 326, 386, 448])]
    programs += [random_program(rng) for _ in range(count)] + [loop_program(rng) for _ in range(count // 2)]
    jobs = [(sys.argv[1], stage, *program) for program in programs for stage in ("fp", "vp")]
    with ThreadPoolExecutor(2) as pool:
        failures = ["%s %s: %s" % (*item[1:3], problem) for item, problem in zip(jobs, pool.map(job, jobs)) if problem]
    for failure in failures[:10]:
        print("FAIL " + failure)
    print("register-lifetime: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
